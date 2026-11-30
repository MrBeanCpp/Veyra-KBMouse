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
    enum Evidence { None, Triggers, VehicleCard, Hotwire };
    using Time = remoteplay::HostTime;

    // Inactive input still observes the trigger baseline, but cancels any attempt.
    [[nodiscard]] Evidence update(Input input, const remoteplay::ControllerFeedback& feedback,
                                  Time now, bool inspectPressed = false, bool hotwireHeld = false,
                                  Time confirmedCard = 0) {
        if (input == Input::Inactive) cancel();
        if (entryUntil_ && now >= *entryUntil_) entryUntil_.reset();

        if (feedback.triggers) {
            const bool wasOnFoot = footTriggers_;
            footTriggers_ = feedback.leftTrigger[0] == 0x05 && feedback.rightTrigger[0] == 0x05;
            constexpr std::array<std::uint8_t, 3> drivingPrefix{0x21, 0xff, 0x03};
            // Feedback drained on a press tick may predate that press.
            if (input == Input::OnFoot && entryUntil_ && wasOnFoot
                && std::equal(drivingPrefix.begin(), drivingPrefix.end(), feedback.leftTrigger.begin())
                && std::equal(drivingPrefix.begin(), drivingPrefix.end(), feedback.rightTrigger.begin())) {
                cancel();
                return Triggers;
            }
        }

        if (input == Input::InteractPressed) entryUntil_ = now + entryWindow;
        if (input == Input::Inactive) return None;
        if (inspectPressed) {
            // A second tap can refresh the HUD while two native frames are
            // being verified. Keep the original start and observation ID.
            if (!inspection_ || now >= inspection_->until)
                inspection_ = Inspection{now + second, now + 3 * second};
            else
                inspection_->until = now + 3 * second;
        }
        if (!hotwireHeld) releaseHotwire();
        else if (!hotwireStart_) hotwireStart_ = now;
        else if (now - *hotwireStart_ >= second) {
            cancel();
            return Hotwire;
        }
        if (confirmedCard && confirmedCard == cardRequest(now)) {
            cancel();
            return VehicleCard;
        }
        return None;
    }

    // Identify each observation window so a late frame cannot confirm a later interaction.
    Time cardRequest(Time now) const {
        if (entryUntil_ && now < *entryUntil_) return *entryUntil_;
        if (inspection_ && now >= inspection_->start && now < inspection_->until) return -inspection_->start;
        return 0;
    }
    void releaseHotwire() { hotwireStart_.reset(); }
    void cancel() { entryUntil_.reset(); inspection_.reset(); releaseHotwire(); }
    void reset() { *this = {}; }

private:
    static constexpr Time second = 10'000'000;
    static constexpr Time entryWindow = 10 * second;
    bool footTriggers_ = false;
    struct Inspection { Time start, until; };
    std::optional<Inspection> inspection_;
    std::optional<Time> entryUntil_, hotwireStart_;
};

} // namespace veyra::ui
