// SPDX-License-Identifier: GPL-2.0-or-later
#include "output.hpp"
#include "delay_queue.hpp"
#include "holding.hpp"
#include "transport.h"

#include <obs-avc.h>
#include <util/bmem.h>
#include <util/dstr.h>
#include <util/platform.h>

#include <algorithm>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <optional>
#include <span>
#include <stdexcept>
#include <thread>
#include <unordered_map>

namespace delay {
namespace {
using namespace std::chrono_literals;
constexpr auto keyframeTimeout = 12s;
constexpr auto packetTimeout = 5s;
constexpr auto lateTolerance = 750ms;
constexpr auto largestPacket = 0xFFFF00u;
thread_local std::array<int, MAX_OUTPUT_AUDIO_ENCODERS> requestedMixes{};

struct PacketRef {
    explicit PacketRef(encoder_packet &source) { obs_encoder_packet_ref(&packet, &source); }
    PacketRef(PacketRef &&other) noexcept : packet(std::exchange(other.packet, {})) {}
    PacketRef(const PacketRef &) = delete;
    ~PacketRef() { obs_encoder_packet_release(&packet); }
    encoder_packet packet{};
};

constexpr std::size_t packetStorageOverhead = sizeof(PacketRef) + 64;

double configuredKbps(obs_encoder_t *encoder)
{
    auto *settings = obs_encoder_get_settings(encoder);
    const auto *mode = obs_data_get_string(settings, "rate_control");
    const bool bitrateBased = !*mode || astrcmpi(mode, "CBR") == 0 || astrcmpi(mode, "VBR") == 0 ||
        astrcmpi(mode, "ABR") == 0 || astrcmpi(mode, "CBR_HQ") == 0 || astrcmpi(mode, "VBR_HQ") == 0;
    const auto bitrate = bitrateBased ? obs_data_get_int(settings, "bitrate") : 0;
    obs_data_release(settings);
    return static_cast<double>(std::max(bitrate, 0LL));
}

bool isIdr(const encoder_packet &packet)
{
    return packet.type == OBS_ENCODER_VIDEO && packet.keyframe && obs_avc_keyframe(packet.data, packet.size);
}

bool validPacket(const encoder_packet &packet)
{
    return packet.data && packet.size && packet.size <= largestPacket &&
           packet.timebase_den && packet.dts > -9'000'000'000'000LL && packet.dts < 9'000'000'000'000LL &&
           packet.pts > -9'000'000'000'000LL && packet.pts < 9'000'000'000'000LL &&
           (packet.type == OBS_ENCODER_AUDIO ? packet.track_idx < MAX_OUTPUT_AUDIO_ENCODERS :
            packet.type == OBS_ENCODER_VIDEO && packet.track_idx == 0);
}

Timestamp timing(const encoder_packet &packet)
{
    return {packet.dts * 1'000'000 / packet.timebase_den, packet.pts * 1'000'000 / packet.timebase_den};
}

encoder_packet remap(encoder_packet packet, Timestamp timestamp)
{
    packet.dts = timestamp.dts;
    packet.pts = timestamp.pts;
    packet.dts_usec = timestamp.dts;
    packet.timebase_num = 1;
    packet.timebase_den = 1'000'000;
    return packet;
}

std::vector<uint8_t> annexBParameterSets(std::span<const uint8_t> avcc)
{
    if (avcc.size() < 7 || avcc[0] != 1)
        throw std::runtime_error("Invalid AVCDecoderConfigurationRecord");
    std::vector<uint8_t> annexB;
    size_t position = 6;
    auto append = [&](size_t count) {
        if (!count)
            throw std::runtime_error("Missing H.264 parameter sets");
        for (size_t i = 0; i < count; ++i) {
            if (avcc.size() - position < 2)
                throw std::runtime_error("Truncated H.264 parameter set length");
            size_t length = (size_t{avcc[position]} << 8) | avcc[position + 1];
            position += 2;
            if (!length || length > avcc.size() - position)
                throw std::runtime_error("Truncated H.264 parameter set");
            constexpr uint8_t startCode[] = {0, 0, 0, 1};
            annexB.insert(annexB.end(), std::begin(startCode), std::end(startCode));
            auto begin = avcc.data() + position;
            annexB.insert(annexB.end(), begin, begin + length);
            position += length;
        }
    };
    append(avcc[5] & 31);
    if (position >= avcc.size())
        throw std::runtime_error("Missing H.264 picture parameter sets");
    append(avcc[position++]);
    return annexB;
}

HoldingSpec holdingSpec(obs_output_t *output)
{
    auto *encoder = obs_output_get_video_encoder(output);
    auto *video = obs_encoder_video(encoder);
    const auto *videoInfo = video ? video_output_get_info(video) : nullptr;
    if (!videoInfo || videoInfo->colorspace == VIDEO_CS_2100_PQ || videoInfo->colorspace == VIDEO_CS_2100_HLG)
        throw std::runtime_error("Holding media requires an SDR H.264 output.");
    HoldingSpec spec;
    spec.width = static_cast<int>(obs_encoder_get_width(encoder));
    spec.height = static_cast<int>(obs_encoder_get_height(encoder));
    spec.fpsNum = static_cast<int>(videoInfo->fps_num);
    spec.fpsDen = static_cast<int>(videoInfo->fps_den);
    spec.colorSpace = videoInfo->colorspace;
    spec.fullRange = videoInfo->range == VIDEO_RANGE_FULL;
    obs_data_t *settings = obs_encoder_get_settings(encoder);
    spec.bitrate = static_cast<int>(obs_data_get_int(settings, "bitrate"));
    obs_data_release(settings);
    if (spec.bitrate <= 0)
        spec.bitrate = 6000;
    for (std::size_t i = 0; i < spec.audio.size(); ++i) {
        if (auto *audio = obs_output_get_audio_encoder(output, i)) {
            uint8_t *extra = nullptr;
            size_t size = 0;
            if (!obs_encoder_get_extra_data(audio, &extra, &size) || !extra || size < 2 || size > 256)
                throw std::runtime_error("An active AAC track has no usable codec header.");
            spec.audio[i].assign(extra, extra + size);
        }
    }
    return spec;
}

class Controller;
std::mutex registryMutex;
std::unordered_map<obs_output_t *, Controller *> registry;

class Controller {
public:
    Controller(obs_output_t *output, void *transport)
        : output_(output), transport_(transport), worker_([this] { run(); })
    {
        signal_handler_connect(obs_output_get_signal_handler(output_), "reconnect", reconnect, this);
        signal_handler_connect(obs_output_get_signal_handler(output_), "stop", streamStopped, this);
    }

    ~Controller()
    {
        signal_handler_disconnect(obs_output_get_signal_handler(output_), "reconnect", reconnect, this);
        signal_handler_disconnect(obs_output_get_signal_handler(output_), "stop", streamStopped, this);
        {
            std::lock_guard lock(mutex_);
            exiting_ = true;
            cv_.notify_one();
        }
        worker_.join();
        rtmp_output_info.destroy(transport_);
        for (auto *encoder : additional_)
            obs_encoder_release(encoder);
    }

    void *transport() const { return transport_; }

    bool start()
    {
        const bool retry = obs_output_reconnecting(output_);
        auto *video = obs_output_get_video_encoder(output_);
        if (!video || std::strcmp(obs_encoder_get_codec(video), "h264") != 0 ||
            obs_output_get_video_encoder2(output_, 1)) {
            obs_output_set_last_error(output_, "Dynamic Delay requires one H.264 video encoder.");
            return false;
        }
        for (std::size_t i = 0; i < MAX_OUTPUT_AUDIO_ENCODERS; ++i) {
            auto *audio = obs_output_get_audio_encoder(output_, i);
            if (audio && std::strcmp(obs_encoder_get_codec(audio), "aac") != 0) {
                obs_output_set_last_error(output_, "Dynamic Delay requires AAC audio on each active track.");
                return false;
            }
        }
        if (obs_output_get_delay(output_)) {
            obs_output_set_last_error(output_, "Disable OBS's built-in Stream Delay before using Dynamic Delay.");
            return false;
        }
        if (!retry && !attachAdditionalAudio()) {
            obs_output_set_last_error(output_, "Could not attach the selected AAC mixes.");
            return false;
        }
        {
            std::lock_guard lock(mutex_);
            if (!retry) {
                state_ = State::Live;
                error_.clear();
            }
            connected_ = false;
            holdingSent_ = false;
            const auto *videoOutput = obs_encoder_video(video);
            const auto *videoInfo = videoOutput ? video_output_get_info(videoOutput) : nullptr;
            const auto divisor = obs_encoder_get_frame_rate_divisor(video);
            double packetsPerSecond = videoInfo && videoInfo->fps_den && divisor
                ? static_cast<double>(videoInfo->fps_num) / videoInfo->fps_den / divisor : 0;
            double kbps = configuredKbps(video);
            for (std::size_t i = 0; i < activeAudio_.size(); ++i) {
                auto *audio = obs_output_get_audio_encoder(output_, i);
                activeAudio_[i] = audio != nullptr;
                if (audio) {
                    kbps += configuredKbps(audio);
                    packetsPerSecond += obs_encoder_get_sample_rate(audio) / 1024.0;
                }
            }
            configuredBufferRate_ = kbps * 125 + packetsPerSecond * packetStorageOverhead;
            timeline_ = {};
            resetDelay();
            cv_.notify_one();
        }
        return rtmp_output_info.start(transport_);
    }

    void stop()
    {
        std::lock_guard lock(mutex_);
        connected_ = false;
        resetDelay();
        if (state_ != State::Fault)
            state_ = State::Live;
        stopRequested_ = true;
        cv_.notify_one();
    }

    bool enable(const Options &options)
    {
        std::lock_guard lock(mutex_);
        if (!connected_ || !dd_rtmp_ready(transport_) || state_ != State::Live)
            return false;
        try {
            options_ = options;
            options_.seconds = std::clamp(options.seconds, 1, 600);
            options_.capacity = std::clamp(options.capacity, std::size_t{64} << 20, std::size_t{4096} << 20);
            if (!options_.liveWhileBuffering)
                spec_ = holdingSpec(output_);
            queue_.emplace(options_.capacity);
        } catch (const std::exception &error) {
            error_ = QString::fromUtf8(error.what());
            return false;
        }
        liveBuffering_ = options_.liveWhileBuffering;
        if (!liveBuffering_)
            dd_rtmp_discard(transport_);
        state_ = State::Buffering;
        blog(LOG_INFO, "[Dynamic Delay] Buffering toward %d seconds with %s", options_.seconds,
             liveBuffering_ ? "live gameplay" : "holding media");
        error_.clear();
        waitSince_ = Clock::now();
        lastInput_ = waitSince_;
        lastVideo_ = waitSince_;
        holdingBase_ = timeline_.next();
        // Don't let packets that were already captured in the encoder pipeline enter the delay.
        acceptAfterNs_ = os_gettime_ns();
        cv_.notify_one();
        return true;
    }

    bool returnLive()
    {
        std::lock_guard lock(mutex_);
        if (state_ != State::Buffering && state_ != State::Delayed)
            return false;
        queue_.reset();
        haveAnchor_ = false;
        const bool cancelLiveBuffering = state_ == State::Buffering && liveBuffering_ &&
            connected_ && dd_rtmp_ready(transport_);
        liveBuffering_ = false;
        if (cancelLiveBuffering) {
            state_ = State::Live;
            error_.clear();
            cv_.notify_one();
            return true;
        }
        state_ = State::Returning;
        waitSince_ = Clock::now();
        acceptAfterNs_ = os_gettime_ns();
        dd_rtmp_discard(transport_);
        cv_.notify_one();
        return true;
    }

    Status status()
    {
        std::lock_guard lock(mutex_);
        auto now = Clock::now();
        Status result;
        result.state = state_;
        result.connected = connected_ && dd_rtmp_ready(transport_);
        result.sendingLiveDuringFill = result.connected && state_ == State::Buffering && liveBuffering_;
        result.sendingHoldingScreen = result.connected && state_ == State::Buffering && holdingSent_;
        result.waitingForKeyframe = (state_ == State::Buffering && !haveAnchor_) || state_ == State::Returning;
        result.secondsRemaining = remaining(now);
        if (state_ == State::Delayed)
            result.effectiveSeconds = options_.seconds + schedulingLag_.count() / 1'000'000.0;
        result.bufferBytesPerSecond = std::max(configuredBufferRate_, packetRate_.bytesPerSecond());
        result.bytes = queue_ ? queue_->bytes() : 0;
        result.capacity = options_.capacity;
        result.error = error_;
        return result;
    }

    void packet(encoder_packet *packet)
    {
        std::lock_guard lock(mutex_);
        if (!dd_rtmp_ready(transport_) || state_ == State::Fault)
            return;
        if (!packet) {
            fault("The OBS stream encoder stopped. The stream was stopped.");
            return;
        }
        if (!validPacket(*packet)) {
            fault("The stream produced an unsupported packet or timestamp. The stream was stopped.");
            return;
        }
        auto now = Clock::now();
        const auto stamp = timing(*packet);
        if (!connected_) {
            connected_ = true;
            packetRate_ = {};
            lastAudio_.fill(now);
            if (state_ == State::Returning) {
                waitSince_ = now;
                lastVideo_ = now;
            }
            if (state_ == State::Buffering) {
                liveBuffering_ = false;
                error_ = QStringLiteral("Connection restored. Refilling the configured delay.");
                spec_ = holdingSpec(output_);
                queue_.emplace(options_.capacity);
                waitSince_ = now;
                lastVideo_ = now;
                holdingBase_ = timeline_.next();
                acceptAfterNs_ = 0;
            }
            cv_.notify_one();
        }
        auto previousInput = lastInput_;
        lastInput_ = now;
        const auto storageBytes = packet->size + packetStorageOverhead;
        packetRate_.observe(now, storageBytes);
        if (packet->type == OBS_ENCODER_VIDEO)
            lastVideo_ = now;
        else
            lastAudio_[packet->track_idx] = now;
        if (state_ == State::Live) {
            const bool jump = discontinuity(*packet, stamp.dts) ||
                (haveInputDts_ && now - previousInput > packetTimeout);
            if (jump) {
                state_ = State::Returning;
                waitSince_ = now;
                dd_rtmp_discard(transport_);
                cv_.notify_one();
            } else {
                submitGame(*packet, stamp, false);
                recordInput(*packet, stamp.dts);
                return;
            }
        }
        if (state_ == State::Returning) {
            if (!isIdr(*packet) || (packet->sys_dts_usec > 0 &&
                static_cast<uint64_t>(packet->sys_dts_usec) < acceptAfterNs_ / 1000))
                return;
            timeline_.rebase(stamp.dts);
            const auto outputTime = timeline_.map(stamp);
            if (holdingSent_ && !submitGameplayHeader(outputTime.dts))
                return;
            submitGame(*packet, stamp, true);
            if (state_ != State::Fault) {
                holdingSent_ = false;
                error_.clear();
                state_ = State::Live;
                blog(LOG_INFO, "[Dynamic Delay] Resumed live at an H.264 IDR");
                ++generation_;
                inputByTrack_ = {};
                recordInput(*packet, stamp.dts);
                cv_.notify_one();
            }
            return;
        }

        const bool forwardLive = state_ == State::Buffering && liveBuffering_;
        if (!haveAnchor_ && isIdr(*packet) && (packet->sys_dts_usec <= 0 ||
            static_cast<uint64_t>(packet->sys_dts_usec) >= acceptAfterNs_ / 1000)) {
            // Wall-clock pacing uses the keyframe's arrival and the subsequent encoder DTS deltas.
            haveAnchor_ = true;
            firstDts_ = stamp.dts;
            playout_.anchor(now, firstDts_, std::chrono::seconds(options_.seconds));
            if (!forwardLive) {
                haveInputDts_ = false;
                inputByTrack_ = {};
            }
            error_.clear();
        }
        const bool retain = haveAnchor_ && stamp.dts >= firstDts_;
        if (!retain && !forwardLive)
            return;
        if (discontinuity(*packet, stamp.dts) ||
            stamp.pts - stamp.dts > 2'000'000 || stamp.dts - stamp.pts > 2'000'000) {
            fault("The encoder timeline changed during delay. The stream was stopped.");
            return;
        }
        recordInput(*packet, stamp.dts);
        try {
            if (retain && !queue_->push(PacketRef(*packet), storageBytes)) {
                fault("The delay buffer reached its RAM limit. The stream was stopped.");
                return;
            }
        } catch (const std::bad_alloc &) {
            fault("The delay buffer could not allocate RAM. The stream was stopped.");
            return;
        }
        if (forwardLive)
            submitGame(*packet, stamp, false);
        cv_.notify_one();
    }

    void unexpectedFailure()
    {
        std::lock_guard lock(mutex_);
        fault("Could not process the encoder configuration. The stream was stopped.");
    }

private:
    bool attachAdditionalAudio()
    {
        std::array<bool, MAX_OUTPUT_AUDIO_ENCODERS> assigned{};
        std::size_t position = 0;
        for (std::size_t i = 0; i < additional_.size(); ++i) {
            auto *encoder = obs_output_get_audio_encoder(output_, i);
            if (additional_[i]) {
                if (encoder == additional_[i]) {
                    obs_output_set_audio_encoder(output_, nullptr, i);
                    encoder = nullptr;
                }
                obs_encoder_release(std::exchange(additional_[i], nullptr));
            }
            if (encoder) {
                auto mix = obs_encoder_get_mixer_index(encoder);
                if (mix < assigned.size())
                    assigned[mix] = true;
                position = i + 1;
            }
        }
        auto *primary = obs_output_get_audio_encoder(output_, 0);
        if (!primary)
            return false;
        auto *base = obs_encoder_get_settings(primary);
        for (std::size_t mix = 0; mix < requestedMixes.size(); ++mix) {
            if (!requestedMixes[mix] || assigned[mix] || position >= additional_.size())
                continue;
            auto *settings = obs_data_create();
            obs_data_apply(settings, base);
            obs_data_set_int(settings, "bitrate", requestedMixes[mix]);
            auto name = "Dynamic Delay AAC mix " + std::to_string(mix + 1);
            auto *audio = obs_audio_encoder_create(obs_encoder_get_id(primary), name.c_str(), settings, mix, nullptr);
            obs_data_release(settings);
            if (!audio) {
                obs_data_release(base);
                return false;
            }
            obs_encoder_set_audio(audio, obs_encoder_audio(primary));
            obs_output_set_audio_encoder(output_, audio, position);
            additional_[position++] = audio;
        }
        obs_data_release(base);
        return true;
    }

    static void reconnect(void *data, calldata_t *)
    {
        auto &self = *static_cast<Controller *>(data);
        std::lock_guard lock(self.mutex_);
        self.connected_ = false;
        self.resetDelay();
        if (self.state_ == State::Delayed || self.state_ == State::Buffering) {
            self.state_ = State::Buffering;
            self.error_ = QStringLiteral("Reconnecting. The configured delay will refill after reconnection.");
            blog(LOG_INFO, "[Dynamic Delay] Reconnecting with the configured delay protected");
        }
        self.cv_.notify_one();
    }

    static void streamStopped(void *data, calldata_t *)
    {
        auto &self = *static_cast<Controller *>(data);
        std::lock_guard lock(self.mutex_);
        self.connected_ = false;
        self.resetDelay();
        if (self.state_ != State::Fault)
            self.state_ = State::Live;
        self.cv_.notify_one();
    }

    static std::size_t timestampSlot(const encoder_packet &packet)
    {
        return packet.type == OBS_ENCODER_VIDEO ? 0 : packet.track_idx + 1;
    }

    bool discontinuity(const encoder_packet &packet, int64_t dts) const
    {
        auto trackDts = inputByTrack_[timestampSlot(packet)];
        return (trackDts && dts < *trackDts) ||
               (haveInputDts_ && (dts + 2'000 < lastInputDts_ || dts - lastInputDts_ > 2'000'000));
    }

    void recordInput(const encoder_packet &packet, int64_t dts)
    {
        inputByTrack_[timestampSlot(packet)] = dts;
        lastInputDts_ = dts;
        haveInputDts_ = true;
    }

    void resetDelay()
    {
        queue_.reset();
        haveAnchor_ = false;
        liveBuffering_ = false;
        haveInputDts_ = false;
        inputByTrack_ = {};
        pendingParameterSets_ = {};
        acceptAfterNs_ = 0;
        schedulingLag_ = 0us;
        ++generation_;
    }

    void fault(const char *message)
    {
        if (state_ == State::Fault)
            return;
        error_ = QString::fromUtf8(message);
        blog(LOG_WARNING, "[Dynamic Delay] %s", message);
        obs_output_set_last_error(output_, message);
        state_ = State::Fault;
        connected_ = false;
        resetDelay();
        dd_rtmp_discard(transport_);
        stopRequested_ = true;
        cv_.notify_one();
    }

    int remaining(Clock::time_point now) const
    {
        if (state_ != State::Buffering)
            return 0;
        if (!haveAnchor_)
            return options_.seconds;
        return std::max(0, static_cast<int>(std::chrono::ceil<std::chrono::seconds>(
            playout_.due(firstDts_) - now).count()));
    }

    bool submitted(dd_submit_result result)
    {
        if (result == DD_TRANSPORT_FULL) {
            fault("The RTMP send queue reached its limit. The stream was stopped.");
            return false;
        }
        if (result == DD_TRANSPORT_INACTIVE) {
            connected_ = false;
            return false;
        }
        return true;
    }

    bool submitGame(encoder_packet &packet, Timestamp stamp, bool protect)
    {
        auto mapped = timeline_.map(stamp);
        auto adjusted = timeline_.offset() == 0 ? packet : remap(packet, mapped);
        std::vector<uint8_t> accessUnit;
        if (!pendingParameterSets_.empty() && packet.type == OBS_ENCODER_VIDEO && packet.keyframe) {
            try {
                accessUnit = std::move(pendingParameterSets_);
                accessUnit.insert(accessUnit.end(), packet.data, packet.data + packet.size);
            } catch (const std::bad_alloc &) {
                fault("Could not allocate the splice's H.264 access unit. The stream was stopped.");
                return false;
            }
            adjusted.data = accessUnit.data();
            adjusted.size = accessUnit.size();
        }
        if (!submitted(dd_rtmp_submit(transport_, &adjusted, DD_GAMEPLAY, protect)))
            return false;
        timeline_.observe(mapped);
        return true;
    }

    bool submitSynthetic(std::span<const uint8_t> bytes, int64_t dts, size_t track, bool video, bool key,
                         dd_packet_kind kind)
    {
        encoder_packet packet{};
        packet.data = const_cast<uint8_t *>(bytes.data());
        packet.size = bytes.size();
        packet.type = video ? OBS_ENCODER_VIDEO : OBS_ENCODER_AUDIO;
        packet.track_idx = track;
        packet.keyframe = key;
        packet.sys_dts_usec = static_cast<int64_t>(os_gettime_ns() / 1000);
        packet = remap(packet, {dts, dts});
        if (!submitted(dd_rtmp_submit(transport_, &packet, kind, true)))
            return false;
        if (kind != DD_VIDEO_HEADER)
            timeline_.observe({dts, dts});
        return true;
    }

    bool submitGameplayHeader(int64_t dts)
    {
        auto *encoder = obs_output_get_video_encoder(output_);
        uint8_t *extra = nullptr;
        size_t count = 0;
        if (!obs_encoder_get_extra_data(encoder, &extra, &count) || !extra || count < 7 || count > 65536) {
            fault("The H.264 encoder did not provide a codec header for the switch. The stream was stopped.");
            return false;
        }
        uint8_t *data = nullptr;
        size_t size = obs_parse_avc_header(&data, extra, count);
        std::unique_ptr<uint8_t, decltype(&bfree)> owned(data, bfree);
        try {
            pendingParameterSets_ = annexBParameterSets({data, size});
        } catch (const std::exception &) {
            fault("The H.264 codec header was incompatible with the switch. The stream was stopped.");
            return false;
        }
        return submitSynthetic({data, data + size}, dts, 0, true, true, DD_VIDEO_HEADER);
    }

    void run()
    {
        std::unique_lock lock(mutex_);
        std::unique_ptr<Holding> holding;
        std::size_t prepared = 0;
        Clock::time_point holdingEpoch{};
        while (!exiting_) {
            if (generation_ != prepared || state_ == State::Delayed || state_ == State::Live || state_ == State::Fault)
                holding.reset();
            if (stopRequested_) {
                stopRequested_ = false;
                lock.unlock();
                rtmp_output_info.stop(transport_, 0);
                lock.lock();
                continue;
            }
            if (!connected_ || state_ == State::Live || state_ == State::Fault) {
                cv_.wait(lock);
                continue;
            }

            auto now = Clock::now();
            auto lastTrack = std::min(lastInput_, lastVideo_);
            if (state_ == State::Buffering || state_ == State::Delayed) {
                for (std::size_t i = 0; i < activeAudio_.size(); ++i) {
                    if (activeAudio_[i])
                        lastTrack = std::min(lastTrack, lastAudio_[i]);
                }
            }
            const auto stalled = lastTrack + packetTimeout;
            if (now >= stalled || ((state_ == State::Returning || (state_ == State::Buffering && !haveAnchor_)) &&
                                   now >= waitSince_ + keyframeTimeout)) {
                fault("The encoder did not deliver a compatible keyframe or stopped producing packets. The stream was stopped.");
                continue;
            }
            auto deadline = stalled;
            if (state_ == State::Returning || (state_ == State::Buffering && !haveAnchor_))
                deadline = std::min(deadline, waitSince_ + keyframeTimeout);

            if (state_ == State::Buffering && haveAnchor_ && now >= playout_.due(firstDts_)) {
                if (!liveBuffering_ && !holdingSent_) {
                    fault("The holding media did not start before its deadline. The stream was stopped.");
                    continue;
                }
                timeline_.rebase(firstDts_);
                // After live buffering the same codec configuration is already active.
                if (liveBuffering_ || submitGameplayHeader(timeline_.map({firstDts_, firstDts_}).dts)) {
                    state_ = State::Delayed;
                    liveBuffering_ = false;
                    holdingSent_ = false;
                    blog(LOG_INFO, "[Dynamic Delay] Delayed playback started with %zu bytes retained", queue_->bytes());
                }
                continue;
            }
            if (state_ == State::Delayed) {
                if (queue_ && !queue_->empty()) {
                    auto stamp = timing(queue_->front().packet);
                    auto due = playout_.due(stamp.dts);
                    if (now >= due) {
                        schedulingLag_ = std::chrono::duration_cast<Micros>(now - due);
                        if (schedulingLag_ > lateTolerance) {
                            fault("The delay buffer could not keep its playback schedule. The stream was stopped.");
                        } else {
                            auto entry = queue_->pop();
                            submitGame(entry.packet, stamp, true);
                        }
                        continue;
                    }
                    deadline = std::min(deadline, due);
                } else {
                    deadline = std::min(deadline, playout_.due(lastInputDts_) + lateTolerance);
                    if (now >= deadline) {
                        fault("The delay buffer ran out of encoded data. The stream was stopped.");
                        continue;
                    }
                }
                cv_.wait_until(lock, deadline);
                continue;
            }
            if (state_ == State::Buffering && !liveBuffering_ && !holding) {
                const auto version = generation_;
                try {
                    const auto options = options_;
                    const auto spec = spec_;
                    lock.unlock();
                    auto media = std::make_unique<Holding>(options, spec);
                    lock.lock();
                    if (generation_ == version && state_ == State::Buffering) {
                        holding = std::move(media);
                        holdingEpoch = Clock::now();
                        prepared = version;
                    }
                } catch (const std::exception &error) {
                    if (!lock.owns_lock())
                        lock.lock();
                    if (generation_ == version && state_ == State::Buffering && connected_)
                        fault(error.what());
                }
                continue;
            }
            if (state_ == State::Buffering && haveAnchor_)
                deadline = std::min(deadline, playout_.due(firstDts_));
            if (holding) {
                auto due = holdingEpoch + Micros(holding->nextDts());
                if (now >= due) {
                    auto version = generation_;
                    int countdown = remaining(now);
                    try {
                        lock.unlock();
                        auto media = holding->next(countdown);
                        lock.lock();
                        if (generation_ != version || !connected_ ||
                            (state_ != State::Buffering && state_ != State::Returning))
                            continue;
                        if (Clock::now() - due > lateTolerance) {
                            fault("The holding encoder could not keep up. The stream was stopped.");
                            continue;
                        }
                        int64_t dts = holdingBase_ + media.dts;
                        if (!holdingSent_ && !submitSynthetic(holding->header(), dts, 0, true, true, DD_VIDEO_HEADER))
                            continue;
                        if (submitSynthetic(*media.bytes, dts, media.track, media.video, media.keyframe, DD_GENERATED))
                            holdingSent_ = true;
                    } catch (const std::exception &error) {
                        if (!lock.owns_lock())
                            lock.lock();
                        if (generation_ == version && state_ != State::Live)
                            fault(error.what());
                    }
                    continue;
                }
                deadline = std::min(deadline, due);
            }
            cv_.wait_until(lock, deadline);
        }
        if (stopRequested_) {
            lock.unlock();
            rtmp_output_info.stop(transport_, 0);
        }
    }

    obs_output_t *output_;
    void *transport_;
    std::mutex mutex_;
    std::condition_variable cv_;
    State state_ = State::Live;
    bool connected_ = false;
    bool exiting_ = false;
    bool stopRequested_ = false;
    bool haveAnchor_ = false;
    bool haveInputDts_ = false;
    bool holdingSent_ = false;
    bool liveBuffering_ = false;
    std::size_t generation_ = 1;
    int64_t firstDts_ = 0;
    int64_t lastInputDts_ = 0;
    int64_t holdingBase_ = 0;
    uint64_t acceptAfterNs_ = 0;
    Clock::time_point waitSince_{};
    Clock::time_point lastInput_{};
    Clock::time_point lastVideo_{};
    std::array<Clock::time_point, MAX_OUTPUT_AUDIO_ENCODERS> lastAudio_{};
    std::array<bool, MAX_OUTPUT_AUDIO_ENCODERS> activeAudio_{};
    std::array<std::optional<int64_t>, MAX_OUTPUT_AUDIO_ENCODERS + 1> inputByTrack_{};
    std::array<obs_encoder_t *, MAX_OUTPUT_AUDIO_ENCODERS> additional_{};
    std::vector<uint8_t> pendingParameterSets_;
    Micros schedulingLag_{};
    Options options_;
    double configuredBufferRate_ = 0;
    PacketRate packetRate_;
    HoldingSpec spec_;
    QString error_;
    Timeline timeline_;
    Playout playout_;
    std::optional<PacketQueue<PacketRef>> queue_;
    std::thread worker_;
};

Controller *find(obs_output_t *output)
{
    std::lock_guard lock(registryMutex);
    const auto found = registry.find(output);
    return found == registry.end() ? nullptr : found->second;
}

thread_local obs_service_t *routeSource = nullptr;
obs_service_t *original(void *data) { return static_cast<obs_service_t *>(data); }
}

void registerService()
{
    obs_service_info info{};
    info.id = serviceId;
    info.get_name = [](void *) { return "Dynamic Delay RTMP route"; };
    info.create = [](obs_data_t *, obs_service_t *) -> void * { return obs_service_get_ref(routeSource); };
    info.destroy = [](void *data) { obs_service_release(original(data)); };
    info.get_protocol = [](void *data) { return obs_service_get_protocol(original(data)); };
    info.get_output_type = [](void *) -> const char * { return outputId; };
    info.get_connect_info = [](void *data, uint32_t type) {
        return obs_service_get_connect_info(original(data), type);
    };
    info.can_try_to_connect = [](void *data) { return obs_service_can_try_to_connect(original(data)); };
    info.apply_encoder_settings = [](void *data, obs_data_t *video, obs_data_t *audio) {
        obs_service_apply_encoder_settings(original(data), video, audio);
    };
    info.get_supported_resolutions = [](void *data, obs_service_resolution **resolutions, size_t *count) {
        obs_service_get_supported_resolutions(original(data), resolutions, count);
    };
    info.get_max_fps = [](void *data, int *fps) { obs_service_get_max_fps(original(data), fps); };
    info.get_max_bitrate = [](void *data, int *video, int *audio) {
        obs_service_get_max_bitrate(original(data), video, audio);
    };
    info.get_supported_video_codecs = [](void *data) { return obs_service_get_supported_video_codecs(original(data)); };
    info.get_supported_audio_codecs = [](void *data) { return obs_service_get_supported_audio_codecs(original(data)); };
    obs_register_service(&info);
}

obs_service_t *createRoute(obs_service_t *source)
{
    if (!source)
        return nullptr;
    obs_data_t *originalSettings = obs_service_get_settings(source);
    obs_data_t *settings = obs_data_create();
    obs_data_set_string(settings, "service", obs_data_get_string(originalSettings, "service"));
    obs_data_release(originalSettings);
    routeSource = source;
    auto *route = obs_service_create_private(serviceId, "Dynamic Delay route", settings);
    routeSource = nullptr;
    obs_data_release(settings);
    return route;
}

void registerOutput()
{
    obs_output_info info = rtmp_output_info;
    info.id = outputId;
    info.flags = OBS_OUTPUT_AV | OBS_OUTPUT_ENCODED | OBS_OUTPUT_SERVICE | OBS_OUTPUT_MULTI_TRACK_AUDIO;
    info.encoded_video_codecs = "h264";
    info.get_name = [](void *) { return "Dynamic Delay (RTMP/RTMPS)"; };
    info.create = [](obs_data_t *settings, obs_output_t *output) -> void * {
        auto *native = rtmp_output_info.create(settings, output);
        if (!native)
            return nullptr;
        std::unique_ptr<Controller> controller;
        try {
            controller = std::make_unique<Controller>(output, native);
            std::lock_guard lock(registryMutex);
            registry.emplace(output, controller.get());
            return controller.release();
        } catch (const std::exception &) {
            if (!controller)
                rtmp_output_info.destroy(native);
            return nullptr;
        }
    };
    info.destroy = [](void *data) {
        auto *controller = static_cast<Controller *>(data);
        {
            std::lock_guard lock(registryMutex);
            std::erase_if(registry, [controller](const auto &entry) { return entry.second == controller; });
        }
        delete controller;
    };
    info.start = [](void *data) {
        try {
            return static_cast<Controller *>(data)->start();
        } catch (const std::exception &) {
            blog(LOG_ERROR, "[Dynamic Delay] Could not initialize the configured output");
            return false;
        }
    };
    info.stop = [](void *data, uint64_t) { static_cast<Controller *>(data)->stop(); };
    info.encoded_packet = [](void *data, encoder_packet *packet) {
        auto *controller = static_cast<Controller *>(data);
        try {
            controller->packet(packet);
        } catch (const std::exception &) {
            controller->unexpectedFailure();
        }
    };
    info.get_total_bytes = [](void *data) { return rtmp_output_info.get_total_bytes(static_cast<Controller *>(data)->transport()); };
    info.get_congestion = [](void *data) { return rtmp_output_info.get_congestion(static_cast<Controller *>(data)->transport()); };
    info.get_connect_time_ms = [](void *data) {
        return rtmp_output_info.get_connect_time_ms(static_cast<Controller *>(data)->transport());
    };
    info.get_dropped_frames = [](void *data) {
        return rtmp_output_info.get_dropped_frames(static_cast<Controller *>(data)->transport());
    };
    obs_register_output(&info);
}

bool isDelayOutput(obs_output_t *output)
{
    return output && std::strcmp(obs_output_get_id(output), outputId) == 0;
}

bool outputStatus(obs_output_t *output, Status &status)
{
    if (auto *controller = find(output)) {
        status = controller->status();
        return true;
    }
    return false;
}

bool enableDelay(obs_output_t *output, const Options &options)
{
    auto *controller = find(output);
    return controller && controller->enable(options);
}

bool returnToLive(obs_output_t *output)
{
    auto *controller = find(output);
    return controller && controller->returnLive();
}

void configureNextStart(const std::array<int, MAX_OUTPUT_AUDIO_ENCODERS> &mixBitrates)
{
    requestedMixes = mixBitrates;
}
}
