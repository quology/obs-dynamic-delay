// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <limits>
#include <utility>

namespace delay {
using Clock = std::chrono::steady_clock;
using Micros = std::chrono::microseconds;

class PacketRate {
public:
    void observe(Clock::time_point now, std::size_t bytes)
    {
        if (!windowBytes_)
            windowStart_ = now;
        auto elapsed = now - windowStart_;
        if (elapsed >= std::chrono::seconds(3)) {
            bytesPerSecond_ = static_cast<double>(windowBytes_) / std::chrono::duration<double>(elapsed).count();
            windowStart_ = now;
            windowBytes_ = 0;
        }
        windowBytes_ += bytes;
    }
    double bytesPerSecond() const { return bytesPerSecond_; }

private:
    Clock::time_point windowStart_{};
    std::size_t windowBytes_ = 0;
    double bytesPerSecond_ = 0;
};

struct BufferEstimate {
    double bytes;
    bool warn;
    int suggestedSeconds;
};

inline BufferEstimate estimateBuffer(double bytesPerSecond, int seconds, std::size_t capacity)
{
    const double bytes = bytesPerSecond * seconds;
    const double limit = static_cast<double>(capacity);
    const bool warn = capacity > 0 && bytes >= 0.8 * limit;
    const int suggestedSeconds = warn ? static_cast<int>(0.7 * limit / bytesPerSecond) : 0;
    return {bytes, warn, suggestedSeconds};
}

template<class Packet> class PacketQueue {
public:
    explicit PacketQueue(std::size_t limit) : limit_(limit) {}
    bool push(Packet packet, std::size_t size)
    {
        if (size > limit_ - bytes_)
            return false;
        packets_.emplace_back(std::move(packet), size);
        bytes_ += size;
        return true;
    }
    const Packet &front() const { return packets_.front().first; }
    Packet pop()
    {
        auto entry = std::move(packets_.front());
        packets_.pop_front();
        bytes_ -= entry.second;
        return std::move(entry.first);
    }
    bool empty() const { return packets_.empty(); }
    std::size_t bytes() const { return bytes_; }

private:
    std::size_t limit_;
    std::size_t bytes_ = 0;
    std::deque<std::pair<Packet, std::size_t>> packets_;
};

class Playout {
public:
    void anchor(Clock::time_point captured, int64_t inputDts, Micros target)
    {
        release_ = captured + target;
        inputDts_ = inputDts;
    }
    Clock::time_point due(int64_t inputDts) const
    {
        return release_ + Micros(inputDts - inputDts_);
    }

private:
    Clock::time_point release_{};
    int64_t inputDts_ = 0;
};

struct Timestamp {
    int64_t dts;
    int64_t pts;
};

class Timeline {
public:
    void rebase(int64_t input)
    {
        offset_ = next() - input;
    }
    Timestamp map(Timestamp input) const
    {
        return {input.dts + offset_, input.pts + offset_};
    }
    void observe(Timestamp output)
    {
        if (output.pts > end_)
            end_ = output.pts;
        if (output.dts > end_)
            end_ = output.dts;
    }
    int64_t next() const { return end_ < 0 ? 0 : end_ + 1'000; }
    int64_t offset() const { return offset_; }

private:
    int64_t end_ = -1;
    int64_t offset_ = 0;
};
}
