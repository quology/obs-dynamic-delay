// SPDX-License-Identifier: GPL-2.0-or-later
#include "holding.hpp"

#include <QFileInfo>
#include <QFont>
#include <QImageReader>
#include <QPainter>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/imgutils.h>
#include <libavutil/opt.h>
#include <libswscale/swscale.h>
}
#include <obs-avc.h>
#include <util/bmem.h>

#include <algorithm>
#include <limits>
#include <stdexcept>

namespace delay {
namespace {
template<class T, void (*Free)(T **)> struct FreeAv {
    void operator()(T *value) const { Free(&value); }
};
using Codec = std::unique_ptr<AVCodecContext, FreeAv<AVCodecContext, avcodec_free_context>>;
using Frame = std::unique_ptr<AVFrame, FreeAv<AVFrame, av_frame_free>>;
using Packet = std::unique_ptr<AVPacket, FreeAv<AVPacket, av_packet_free>>;
using Format = std::unique_ptr<AVFormatContext, FreeAv<AVFormatContext, avformat_close_input>>;

[[noreturn]] void fail(const char *message) { throw std::runtime_error(message); }
void check(int result, const char *message)
{
    if (result < 0)
        fail(message);
}

class Scale {
public:
    ~Scale() { sws_freeContext(context_); }
    SwsContext *get(int width, int height, AVPixelFormat format, int outWidth, int outHeight, AVPixelFormat outFormat)
    {
        context_ = sws_getCachedContext(context_, width, height, format, outWidth, outHeight, outFormat,
                                        SWS_FAST_BILINEAR, nullptr, nullptr, nullptr);
        if (!context_)
            fail("Could not create a holding-screen scaler.");
        return context_;
    }
private:
    SwsContext *context_ = nullptr;
};

class Video {
public:
    explicit Video(const QString &path)
    {
        AVDictionary *options = nullptr;
        av_dict_set(&options, "protocol_whitelist", "file", 0);
        av_dict_set(&options, "format_whitelist", "mov,mp4,m4a,3gp,3g2,mj2,matroska,webm", 0);
        av_dict_set(&options, "probesize", "2097152", 0);
        av_dict_set(&options, "analyzeduration", "1500000", 0);
        AVFormatContext *format = nullptr;
        int result = avformat_open_input(&format, path.toUtf8().constData(), nullptr, &options);
        av_dict_free(&options);
        check(result, "Could not open the holding video. Use a local MP4, MOV, MKV or WebM file.");
        format_.reset(format);
        check(avformat_find_stream_info(format, nullptr), "Could not read the holding video.");
        const AVCodec *decoder = nullptr;
        track_ = av_find_best_stream(format, AVMEDIA_TYPE_VIDEO, -1, -1, &decoder, 0);
        check(track_, "The holding video contains no supported video track.");
        AVStream *stream = format_->streams[track_];
        timebase_ = stream->time_base;
        start_ = stream->start_time == AV_NOPTS_VALUE ? 0 : stream->start_time;
        if (stream->duration > 0)
            duration_ = av_rescale_q(stream->duration, timebase_, AV_TIME_BASE_Q);
        else if (format_->duration > 0)
            duration_ = format_->duration;
        codec_.reset(avcodec_alloc_context3(decoder));
        if (!codec_ || !frame_ || !packet_)
            fail("Could not allocate the holding-video decoder.");
        check(avcodec_parameters_to_context(codec_.get(), stream->codecpar), "Invalid video codec parameters.");
        if (codec_->width <= 0 || codec_->height <= 0 || codec_->width > 4096 || codec_->height > 4096)
            fail("Holding video dimensions must be at most 4096 pixels on each axis.");
        codec_->max_pixels = 4096LL * 4096;
        codec_->thread_count = 1;
        check(avcodec_open2(codec_.get(), decoder, nullptr), "Could not start the holding-video decoder.");
        auto rate = av_guess_frame_rate(format, stream, nullptr);
        if (rate.num > 0 && rate.den > 0)
            fallbackStep_ = av_rescale_q(1, av_inv_q(rate), AV_TIME_BASE_Q);
    }

    const QImage &imageAt(int64_t timestamp, int maxWidth, int maxHeight)
    {
        int64_t target = duration_ > 0 ? timestamp % duration_ : timestamp;
        if (target < previousTarget_) {
            check(av_seek_frame(format_.get(), track_, start_, AVSEEK_FLAG_BACKWARD), "Could not loop the holding video.");
            avcodec_flush_buffers(codec_.get());
            next_ = {};
            eof_ = false;
            draining_ = false;
            fallbackDts_ = 0;
        }
        previousTarget_ = target;
        for (int i = 0; i < 180; ++i) {
            if (!next_.isNull() && nextDts_ > target && !current_.isNull())
                break;
            if (!next_.isNull())
                current_.swap(next_);
            next_ = {};
            if (eof_ || !decode())
                break;
            auto pts = frame_->best_effort_timestamp;
            nextDts_ = pts == AV_NOPTS_VALUE ? fallbackDts_ :
                std::max<int64_t>(0, av_rescale_q(pts - start_, timebase_, AV_TIME_BASE_Q));
            fallbackDts_ = nextDts_ + fallbackStep_;
            QSize size = QSize(frame_->width, frame_->height).scaled(maxWidth, maxHeight, Qt::KeepAspectRatio);
            next_ = QImage(size, QImage::Format_RGBA8888);
            if (next_.isNull())
                fail("Could not allocate a holding-video frame.");
            auto *scaler = scale_.get(frame_->width, frame_->height, static_cast<AVPixelFormat>(frame_->format),
                                      size.width(), size.height(), AV_PIX_FMT_RGBA);
            uint8_t *output[] = {next_.bits(), nullptr, nullptr, nullptr};
            int stride[] = {static_cast<int>(next_.bytesPerLine()), 0, 0, 0};
            check(sws_scale(scaler, frame_->data, frame_->linesize, 0, frame_->height, output, stride),
                  "Could not convert a holding-video frame.");
        }
        if (current_.isNull())
            fail("The holding video did not decode a frame.");
        return current_;
    }

private:
    bool decode()
    {
        for (int i = 0; i < 1024; ++i) {
            int result = avcodec_receive_frame(codec_.get(), frame_.get());
            if (result == 0)
                return true;
            if (result == AVERROR_EOF) {
                eof_ = true;
                return false;
            }
            if (result != AVERROR(EAGAIN))
                fail("The holding video encountered a decoding error.");
            if (draining_) {
                eof_ = true;
                return false;
            }
            result = av_read_frame(format_.get(), packet_.get());
            if (result == AVERROR_EOF) {
                draining_ = true;
                check(avcodec_send_packet(codec_.get(), nullptr), "Could not finish decoding the holding video.");
                continue;
            }
            check(result, "Could not read a holding-video packet.");
            if (packet_->stream_index == track_)
                result = avcodec_send_packet(codec_.get(), packet_.get());
            av_packet_unref(packet_.get());
            check(result, "Could not decode a holding-video packet.");
        }
        fail("The holding video did not produce a frame in time.");
    }

    Format format_;
    Codec codec_;
    Frame frame_{av_frame_alloc()};
    Packet packet_{av_packet_alloc()};
    Scale scale_;
    AVRational timebase_{};
    int track_ = -1;
    int64_t start_ = 0;
    int64_t duration_ = 0;
    int64_t previousTarget_ = 0;
    int64_t nextDts_ = 0;
    int64_t fallbackDts_ = 0;
    int64_t fallbackStep_ = 33'333;
    bool eof_ = false;
    bool draining_ = false;
    QImage current_;
    QImage next_;
};

struct SilentAudio {
    std::vector<uint8_t> bytes;
    int rate = 0;
    int samples = 0;
    int64_t frames = 0;

    int64_t dts() const
    {
        return rate ? av_rescale_q(frames * samples, {1, rate}, AV_TIME_BASE_Q) : INT64_MAX;
    }
};

SilentAudio makeSilence(const std::vector<uint8_t> &config)
{
    if (config.empty())
        return {};
    if (config.size() < 2)
        fail("An AAC track did not provide a valid AudioSpecificConfig.");
    int objectType = config[0] >> 3;
    int rateIndex = ((config[0] & 7) << 1) | (config[1] >> 7);
    int channels = (config[1] >> 3) & 15;
    if (objectType != 2 || (rateIndex != 3 && rateIndex != 4) || (channels != 1 && channels != 2) ||
        (config[1] & 7) != 0)
        fail("Holding audio requires AAC-LC mono or stereo at 44.1 or 48 kHz on each active track.");

    const AVCodec *encoder = avcodec_find_encoder(AV_CODEC_ID_AAC);
    if (!encoder)
        fail("The OBS FFmpeg AAC encoder is unavailable.");
    Codec codec(avcodec_alloc_context3(encoder));
    Frame frame(av_frame_alloc());
    Packet packet(av_packet_alloc());
    if (!codec || !frame || !packet)
        fail("Could not allocate holding audio.");
    codec->sample_rate = rateIndex == 3 ? 48'000 : 44'100;
    codec->sample_fmt = AV_SAMPLE_FMT_FLTP;
    codec->bit_rate = 64'000;
    codec->time_base = {1, codec->sample_rate};
    av_channel_layout_default(&codec->ch_layout, channels);
    check(avcodec_open2(codec.get(), encoder, nullptr), "Could not start the holding-audio encoder.");
    frame->format = codec->sample_fmt;
    frame->sample_rate = codec->sample_rate;
    frame->nb_samples = codec->frame_size;
    check(av_channel_layout_copy(&frame->ch_layout, &codec->ch_layout), "Could not configure holding audio.");
    check(av_frame_get_buffer(frame.get(), 0), "Could not allocate the holding-audio frame.");
    check(av_samples_set_silence(frame->extended_data, 0, frame->nb_samples, channels, codec->sample_fmt),
          "Could not generate silence.");
    SilentAudio audio;
    audio.rate = codec->sample_rate;
    audio.samples = codec->frame_size;
    for (int i = 0; i < 4; ++i) {
        frame->pts = static_cast<int64_t>(i) * frame->nb_samples;
        check(avcodec_send_frame(codec.get(), frame.get()), "Could not encode holding audio.");
        int result = 0;
        while ((result = avcodec_receive_packet(codec.get(), packet.get())) == 0) {
            if (packet->pts >= 0)
                audio.bytes.assign(packet->data, packet->data + packet->size);
            av_packet_unref(packet.get());
        }
        if (result != AVERROR(EAGAIN))
            check(result, "Could not read the holding-audio packet.");
    }
    if (audio.bytes.empty())
        fail("Could not generate a silent AAC packet.");
    avcodec_send_frame(codec.get(), nullptr);
    while (avcodec_receive_packet(codec.get(), packet.get()) == 0)
        av_packet_unref(packet.get());
    return audio;
}

QImage readImage(const QString &path, int width, int height)
{
    QImageReader reader(path);
    reader.setAutoTransform(true);
    QSize original = reader.size();
    if (!original.isValid() || original.width() > 8192 || original.height() > 8192)
        fail("The holding image must be readable and at most 8192 pixels on each axis.");
    reader.setScaledSize(original.scaled(width, height, Qt::KeepAspectRatio));
    auto image = reader.read();
    if (image.isNull())
        fail("Could not read the holding image.");
    return image;
}
}

struct Holding::Impl {
    Impl(const Options &options, const HoldingSpec &spec)
        : countdown(options.countdown), fullRange(spec.fullRange),
          color(spec.colorSpace == VIDEO_CS_601 ? SWS_CS_ITU601 : SWS_CS_ITU709)
    {
        if (spec.width < 16 || spec.height < 16 || spec.width > 4096 || spec.height > 4096 ||
            spec.width % 2 || spec.height % 2 || spec.fpsNum <= 0 || spec.fpsDen <= 0)
            fail("Holding video requires even H.264 dimensions between 16 and 4096 pixels.");
        AVRational rate{spec.fpsNum, spec.fpsDen};
        int maxFps = options.screen == Screen::Video ? 30 : 10;
        if (av_cmp_q(rate, {maxFps, 1}) > 0)
            rate = {maxFps, 1};

        if (options.screen != Screen::Black) {
            QFileInfo file(options.path);
            if (!file.isAbsolute() || !file.isFile() || file.absoluteFilePath().startsWith("//"))
                fail("Choose a local holding image or video.");
            if (options.screen == Screen::Image)
                image = readImage(file.absoluteFilePath(), spec.width, spec.height);
            else
                clip = std::make_unique<Video>(file.absoluteFilePath());
        }
        const AVCodec *encoder = avcodec_find_encoder_by_name("libx264");
        if (!encoder)
            fail("The OBS FFmpeg x264 encoder is unavailable.");
        codec.reset(avcodec_alloc_context3(encoder));
        if (!codec || !frame || !packet)
            fail("Could not allocate holding video.");
        codec->width = spec.width;
        codec->height = spec.height;
        codec->time_base = av_inv_q(rate);
        codec->framerate = rate;
        codec->pix_fmt = AV_PIX_FMT_YUV420P;
        codec->color_range = fullRange ? AVCOL_RANGE_JPEG : AVCOL_RANGE_MPEG;
        codec->colorspace = color == SWS_CS_ITU601 ? AVCOL_SPC_SMPTE170M : AVCOL_SPC_BT709;
        codec->color_primaries = color == SWS_CS_ITU601 ? AVCOL_PRI_SMPTE170M : AVCOL_PRI_BT709;
        codec->color_trc = color == SWS_CS_ITU601 ? AVCOL_TRC_SMPTE170M : AVCOL_TRC_BT709;
        codec->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
        codec->thread_count = 1;
        codec->max_b_frames = 0;
        codec->gop_size = std::max(1, static_cast<int>(2 * av_q2d(rate)));
        codec->bit_rate = static_cast<int64_t>(std::clamp(spec.bitrate, 250, 20'000)) * 1'000;
        codec->rc_max_rate = codec->bit_rate;
        codec->rc_buffer_size = static_cast<int>(codec->bit_rate);
        check(av_opt_set(codec->priv_data, "preset", "ultrafast", 0), "Could not configure holding video.");
        check(av_opt_set(codec->priv_data, "tune", "zerolatency", 0), "Could not configure holding video.");
        check(av_opt_set(codec->priv_data, "forced-idr", "1", 0), "Could not configure holding keyframes.");
        check(av_opt_set(codec->priv_data, "x264-params", "repeat-headers=1", 0),
              "Could not configure in-band holding codec headers.");
        check(avcodec_open2(codec.get(), encoder, nullptr), "Could not start the holding-video encoder.");

        uint8_t *extra = nullptr;
        auto size = obs_parse_avc_header(&extra, codec->extradata, codec->extradata_size);
        std::unique_ptr<uint8_t, decltype(&bfree)> owner(extra, bfree);
        if (size < 7)
            fail("Holding video did not provide a valid AVC configuration.");
        header.assign(extra, extra + size);
        frame->format = codec->pix_fmt;
        frame->width = codec->width;
        frame->height = codec->height;
        frame->color_range = codec->color_range;
        frame->colorspace = codec->colorspace;
        check(av_frame_get_buffer(frame.get(), 32), "Could not allocate a holding-video frame.");
        canvas = QImage(spec.width, spec.height, QImage::Format_RGBA8888);
        if (canvas.isNull())
            fail("Could not allocate the holding-screen image.");
        for (std::size_t i = 0; i < audio.size(); ++i) {
            auto &config = spec.audio[i];
            auto match = std::find(spec.audio.begin(), spec.audio.begin() + i, config);
            audio[i] = match == spec.audio.begin() + i ? makeSilence(config) : audio[match - spec.audio.begin()];
        }
    }

    int64_t videoDts() const { return av_rescale_q(videoFrames, codec->time_base, AV_TIME_BASE_Q); }

    void render(int remaining)
    {
        auto dts = videoDts();
        if (!clip && !video.empty() && (!countdown || remaining == renderedCountdown))
            return;
        canvas.fill(Qt::black);
        {
            QPainter painter(&canvas);
            const auto &picture = clip ? clip->imageAt(dts, canvas.width(), canvas.height()) : image;
            if (!picture.isNull()) {
                const auto size = picture.size().scaled(canvas.size(), Qt::KeepAspectRatio);
                const QRect rect(QPoint((canvas.width() - size.width()) / 2, (canvas.height() - size.height()) / 2), size);
                painter.setRenderHint(QPainter::SmoothPixmapTransform);
                painter.drawImage(rect, picture);
            }
            if (countdown) {
                QFont font;
                font.setPixelSize(std::max(12, canvas.height() / 11));
                font.setBold(true);
                painter.setFont(font);
                const int bandHeight = std::max(20, canvas.height() / 6);
                QRect label(0, canvas.height() - bandHeight, canvas.width(), bandHeight);
                painter.fillRect(label, QColor(0, 0, 0, 185));
                painter.setPen(Qt::white);
                painter.drawText(label, Qt::AlignCenter, QString::number(remaining));
            }
        }

        check(av_frame_make_writable(frame.get()), "Could not update the holding video.");
        auto *scaler = scale.get(canvas.width(), canvas.height(), AV_PIX_FMT_RGBA,
                                 codec->width, codec->height, codec->pix_fmt);
        const int *coefficients = sws_getCoefficients(color);
        check(sws_setColorspaceDetails(scaler, coefficients, 1, coefficients, fullRange, 0, 1 << 16, 1 << 16),
              "Could not apply the holding video's color space.");
        const uint8_t *input[] = {canvas.constBits(), nullptr, nullptr, nullptr};
        int stride[] = {static_cast<int>(canvas.bytesPerLine()), 0, 0, 0};
        check(sws_scale(scaler, input, stride, 0, canvas.height(), frame->data, frame->linesize),
              "Could not convert the holding-screen image.");
        frame->pts = videoFrames;
        frame->pict_type = clip ? AV_PICTURE_TYPE_NONE : AV_PICTURE_TYPE_I;
        check(avcodec_send_frame(codec.get(), frame.get()), "Could not encode holding video.");
        check(avcodec_receive_packet(codec.get(), packet.get()), "The holding encoder did not emit a frame.");

        encoder_packet inputPacket{};
        inputPacket.data = packet->data;
        inputPacket.size = packet->size;
        encoder_packet parsed{};
        obs_parse_avc_packet(&parsed, &inputPacket);
        video.assign(parsed.data, parsed.data + parsed.size);
        keyframe = (packet->flags & AV_PKT_FLAG_KEY) != 0;
        obs_encoder_packet_release(&parsed);
        av_packet_unref(packet.get());
        if (video.empty() || (!clip && !keyframe))
            fail("The holding encoder did not produce a usable H.264 frame.");
        renderedCountdown = remaining;
    }

    std::size_t nextAudio() const
    {
        return std::min_element(audio.begin(), audio.end(), [](const auto &left, const auto &right) {
            return left.dts() < right.dts();
        }) - audio.begin();
    }

    bool countdown;
    bool fullRange;
    int color;
    int renderedCountdown = -1;
    int64_t videoFrames = 0;
    bool keyframe = false;
    std::unique_ptr<Video> clip;
    QImage image;
    QImage canvas;
    Codec codec;
    Frame frame{av_frame_alloc()};
    Packet packet{av_packet_alloc()};
    Scale scale;
    std::array<SilentAudio, MAX_OUTPUT_AUDIO_ENCODERS> audio;
    std::vector<uint8_t> header;
    std::vector<uint8_t> video;
};

Holding::Holding(const Options &options, const HoldingSpec &spec) : impl_(std::make_unique<Impl>(options, spec)) {}
Holding::~Holding() = default;

int64_t Holding::nextDts() const
{
    return std::min(impl_->videoDts(), impl_->audio[impl_->nextAudio()].dts());
}

const std::vector<uint8_t> &Holding::header() const
{
    return impl_->header;
}

HoldingPacket Holding::next(int secondsRemaining)
{
    auto index = impl_->nextAudio();
    auto &audio = impl_->audio[index];
    int64_t videoDts = impl_->videoDts();
    if (audio.dts() < videoDts) {
        int64_t dts = audio.dts();
        ++audio.frames;
        return {&audio.bytes, dts, index, false, true};
    }
    impl_->render(secondsRemaining);
    ++impl_->videoFrames;
    return {&impl_->video, videoDts, 0, true, impl_->keyframe};
}
}
