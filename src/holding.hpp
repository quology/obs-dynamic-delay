// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "output.hpp"
#include <array>
#include <cstdint>
#include <memory>
#include <vector>

namespace delay {
struct HoldingSpec {
    int width = 0;
    int height = 0;
    int fpsNum = 0;
    int fpsDen = 0;
    int bitrate = 0;
    int colorSpace = 0;
    bool fullRange = false;
    std::array<std::vector<uint8_t>, MAX_OUTPUT_AUDIO_ENCODERS> audio;
};
struct HoldingPacket {
    const std::vector<uint8_t> *bytes = nullptr;
    int64_t dts = 0;
    std::size_t track = 0;
    bool video = false;
    bool keyframe = false;
};

class Holding {
public:
    Holding(const Options &, const HoldingSpec &);
    ~Holding();
    Holding(const Holding &) = delete;
    Holding &operator=(const Holding &) = delete;
    int64_t nextDts() const;
    const std::vector<uint8_t> &header() const;
    HoldingPacket next(int secondsRemaining);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
