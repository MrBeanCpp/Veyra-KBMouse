// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>

#include "veyra/remoteplay/Types.h"

namespace veyra::ui {

class Ps5VehicleEntryDetector {
public:
    enum class Input { Inactive, OnFoot, InteractPressed };

    // Inactive input still observes the trigger baseline, but cancels any attempt.
    [[nodiscard]] bool update(Input input, const remoteplay::ControllerFeedback& feedback,
                              remoteplay::HostTime now) {
        if (input == Input::Inactive || (entryUntil_ && now >= *entryUntil_)) {
            cancel();
        }

        if (feedback.triggers) {
            const bool wasOnFoot = footTriggers_;
            footTriggers_ = feedback.leftTrigger[0] == 0x05 && feedback.rightTrigger[0] == 0x05;
            constexpr std::array<std::uint8_t, 3> drivingPrefix{0x21, 0xff, 0x03};
            // Feedback drained on a press tick may predate that press.
            if (input == Input::OnFoot && entryUntil_ && wasOnFoot
                && std::equal(drivingPrefix.begin(), drivingPrefix.end(), feedback.leftTrigger.begin())
                && std::equal(drivingPrefix.begin(), drivingPrefix.end(), feedback.rightTrigger.begin())) {
                cancel();
                return true;
            }
        }

        if (input == Input::InteractPressed) entryUntil_ = now + entryWindow;
        return false;
    }

    void cancel() { entryUntil_.reset(); }
    void reset() { *this = {}; }

private:
    static constexpr remoteplay::HostTime entryWindow = 10 * 10'000'000; // 10 seconds in 100 ns units.
    bool footTriggers_ = false;
    std::optional<remoteplay::HostTime> entryUntil_;
};

} // namespace veyra::ui
