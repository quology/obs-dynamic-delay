// SPDX-License-Identifier: GPL-2.0-or-later
#include "delay_queue.hpp"
#include <cstdlib>
#include <iostream>
#include <memory>

using namespace std::chrono_literals;
using namespace delay;

void require(bool condition, const char *message)
{
    if (!condition) {
        std::cerr << message << '\n';
        std::exit(1);
    }
}

int main()
{
    auto first = std::make_shared<int>(11);
    PacketQueue<std::shared_ptr<int>> queue(100);
    require(queue.push(first, 60), "The queue must accept a variable-sized packet.");
    require(queue.push(std::make_shared<int>(22), 40), "A packet may fill the exact remaining capacity.");
    require(!queue.push(std::make_shared<int>(33), 1), "Overflow must be rejected.");
    require(queue.bytes() == 100 && *queue.front() == 11, "An overflow must leave the FIFO intact.");
    require(*queue.pop() == 11, "Popping must return the front packet.");
    require(first.use_count() == 1, "Popping must release the retained payload reference after sending.");
    require(queue.bytes() == 40 && *queue.pop() == 22 && queue.empty(), "The queue must stay in packet order.");
    {
        PacketQueue<std::shared_ptr<int>> active(100);
        active.push(first, 64);
        require(first.use_count() == 2, "The delay queue must own a retained packet.");
    }
    require(first.use_count() == 1, "Discarding a delay must release all retained references.");

    PacketRate rate;
    const auto epoch = Clock::time_point{};
    rate.observe(epoch, 420);
    rate.observe(epoch + 1s, 600);
    require(rate.bytesPerSecond() == 0, "A partial live sample must not set the measured rate.");
    rate.observe(epoch + 2s, 480);
    rate.observe(epoch + 3s, 180);
    require(rate.bytesPerSecond() == 500, "The measured rate includes every packet in the complete interval.");
    rate.observe(epoch + 6s, 90);
    require(rate.bytesPerSecond() == 60, "A later sample replaces the previous rate.");
    require(!estimateBuffer(0, 300, 1000).warn, "An unknown rate must not trigger a warning.");
    require(!estimateBuffer(10, 79, 1000).warn, "A low estimate must not trigger a warning.");
    require(estimateBuffer(10, 80, 1000).warn, "The warning begins at 80 percent of the memory limit.");
    auto estimate = estimateBuffer(10, 120, 1000);
    require(estimate.warn && estimate.bytes == 1200, "An over-limit estimate must warn and retain its full size.");
    require(estimate.suggestedSeconds == 70 && !estimateBuffer(10, estimate.suggestedSeconds, 1000).warn,
            "The suggested delay must leave room below the warning threshold.");
    require(estimateBuffer(13, 120, 1000).suggestedSeconds == 53, "Round the suggested delay down to a whole second.");
    require(estimateBuffer(800, 1, 1000).suggestedSeconds == 0,
            "When one second cannot meet the headroom target, suggest reducing the rate.");

    Playout playout;
    auto start = Clock::time_point(15s);
    playout.anchor(start, 900'000, 600s);
    require(playout.due(900'000) == start + 600s, "The maximum delay must be scheduled without truncation.");
    require(playout.due(923'219) == start + 600s + 23'219us, "The playout must retain the source cadence.");
    playout.anchor(start, 650'000, 1s);
    require(playout.due(650'000) == start + 1s, "A fresh delay must replace the old scheduling epoch.");

    Timeline timeline;
    timeline.observe({900'000, 966'666});
    timeline.rebase(240'000);
    auto decoded = timeline.map({240'000, 306'666});
    require(decoded.dts == 967'666 && decoded.pts - decoded.dts == 66'666,
            "The splice must follow outstanding B-frame PTS and preserve composition delay.");
    auto audio = timeline.map({263'219, 263'219});
    require(audio.dts - decoded.dts == 23'219, "All video and audio tracks must use the same splice offset.");
    timeline.observe(decoded);
    timeline.rebase(1'900'000);
    require(timeline.map({1'900'000, 1'900'000}).dts > decoded.pts, "Returning to live must move forward.");
}
