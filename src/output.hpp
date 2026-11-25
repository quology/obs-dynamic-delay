// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <obs.h>
#include <QString>
#include <array>
#include <cstddef>

namespace delay {
inline constexpr char outputId[] = "dynamic_delay_rtmp";
inline constexpr char serviceId[] = "dynamic_delay_route";

enum class Screen { Black, Image, Video };
enum class State { Live, Buffering, Delayed, Returning, Fault };
struct Options {
    int seconds = 30;
    std::size_t capacity = 512ull * 1024 * 1024;
    Screen screen = Screen::Black;
    QString path;
    bool countdown = false;
    bool liveWhileBuffering = true;
};
struct Status {
    State state = State::Live;
    bool connected = false;
    bool sendingLiveDuringFill = false;
    bool sendingHoldingScreen = false;
    bool waitingForKeyframe = false;
    int secondsRemaining = 0;
    double effectiveSeconds = 0;
    double bufferBytesPerSecond = 0;
    std::size_t bytes = 0;
    std::size_t capacity = 0;
    QString error;
};

void registerOutput();
void registerService();
obs_service_t *createRoute(obs_service_t *original);
bool isDelayOutput(obs_output_t *);
bool outputStatus(obs_output_t *, Status &);
bool enableDelay(obs_output_t *, const Options &);
bool returnToLive(obs_output_t *);
void configureNextStart(const std::array<int, MAX_OUTPUT_AUDIO_ENCODERS> &mixBitrates);
}
