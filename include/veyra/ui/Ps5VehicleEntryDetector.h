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
    enum class Input { Inactive, OnFoot, InteractPressed, DrivingInteractReleased };
    enum class Menu { None, QuickMap, OptionsPressed, BackPressed };
    enum Evidence { None, Triggers, VehicleCard, Hotwire };
    using Time = remoteplay::HostTime;

    // Inactive input still observes the trigger baseline, but cancels any attempt.
    [[nodiscard]] Evidence update(Input input, const remoteplay::ControllerFeedback& feedback,
                                  Time now, bool inspectPressed = false, bool hotwireHeld = false,
                                  Time confirmedCard = 0, Menu menu = Menu::None, Time appearedCard = 0) {
        if (input == Input::Inactive) cancel();
        if (entryUntil_ && now >= entryUntil_) clearEntry();
        if (input == Input::InteractPressed && menu != Menu::QuickMap) {
            entry_ = Entry::Waiting;
            entryUntil_ = now + entryWindow;
        }
        if (input == Input::DrivingInteractReleased) {
            entry_ = Entry::CheckRemount;
            entryUntil_ = now + entryWindow;
        }
        if (entry_ == Entry::CheckRemount && (menu != Menu::None || inspectPressed)) clearEntry();

        if (menu == Menu::QuickMap || (menu == Menu::OptionsPressed && entry_ == Entry::Waiting)) {
            if (entry_ != Entry::Idle)
                entry_ = menu == Menu::QuickMap ? Entry::InQuickMap : Entry::Paused;
            entryUntil_ = 0;
            inspection_.reset();
            releaseHotwire();
        } else if (entry_ == Entry::InQuickMap ||
                   ((entry_ == Entry::Paused || entry_ == Entry::CardOnly) && menu != Menu::None)) {
            // Options/Back may only close a submenu. Require fresh visual evidence after each return.
            entry_ = Entry::CardOnly;
            entryUntil_ = now + entryWindow;
        }

        if (feedback.triggers) {
            const bool wasOnFoot = footTriggers_;
            footTriggers_ = feedback.leftTrigger[0] == 0x05 && feedback.rightTrigger[0] == 0x05;
            constexpr std::array<std::uint8_t, 3> drivingPrefix{0x21, 0xff, 0x03};
            // Feedback drained on a press tick may predate that press.
            if (input == Input::OnFoot && entry_ == Entry::Waiting && wasOnFoot
                && std::equal(drivingPrefix.begin(), drivingPrefix.end(), feedback.leftTrigger.begin())
                && std::equal(drivingPrefix.begin(), drivingPrefix.end(), feedback.rightTrigger.begin())) {
                cancel();
                return Triggers;
            }
        }

        if (input == Input::Inactive || menu == Menu::QuickMap) return None;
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
        // A real dismount can leave the old HUD visible. Only the remount
        // check needs evidence of a card newly appearing after a clear HUD.
        const Time card = entry_ == Entry::CheckRemount ? appearedCard : confirmedCard;
        if (card && card == cardRequest(now)) {
            cancel();
            return VehicleCard;
        }
        return None;
    }

    // Identify each observation window so a late frame cannot confirm a later interaction.
    Time cardRequest(Time now) const {
        if (now < entryUntil_) return entryUntil_;
        if (inspection_ && now >= inspection_->start && now < inspection_->until) return -inspection_->start;
        return 0;
    }
    void releaseHotwire() { hotwireStart_.reset(); }
    void cancel() { clearEntry(); inspection_.reset(); releaseHotwire(); }
    void reset() { *this = {}; }

private:
    static constexpr Time second = 10'000'000;
    static constexpr Time entryWindow = 10 * second;
    enum class Entry { Idle, Waiting, Paused, InQuickMap, CardOnly, CheckRemount };
    void clearEntry() { entry_ = Entry::Idle; entryUntil_ = 0; }
    Entry entry_ = Entry::Idle;
    Time entryUntil_ = 0;
    bool footTriggers_ = false;
    struct Inspection { Time start, until; };
    std::optional<Inspection> inspection_;
    std::optional<Time> hotwireStart_;
};

} // namespace veyra::ui
