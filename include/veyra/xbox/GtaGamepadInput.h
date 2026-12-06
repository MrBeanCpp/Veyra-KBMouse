// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "veyra/remoteplay/MouseLook.h"
#include <deque>

namespace veyra::xbox {

// UI producer and Xbox sender call this under the session's input mutex.
// An empty optional hands the channel back to the physical controller.
class GtaGamepadInput {
    using Pad = remoteplay::ControllerState;
    using Mode = remoteplay::MouseLookMode;
    using Time = remoteplay::HostTime;
    struct Entry { Pad pad; std::optional<Mode> look; Time at; };
    static constexpr Time expiry = 1'000'000; // 100 ms

public:
    std::optional<Time> expiresAt() const {
        if (!active_) return std::nullopt;
        return latest_ + expiry + 1; // sample() expires after 100 ms, in 100 ns ticks.
    }

    void put(Pad pad, const remoteplay::MouseLookDelta* delta, Time now) {
        if (!pad.inputActive) {
            release();
            return;
        }
        if (active_ && now - latest_ > expiry) release();
        active_ = true;
        latest_ = now;
        // GTA's camera/view binding uses the Xbox View button.
        if (pad.buttons & Pad::Touchpad) pad.buttons = (pad.buttons & ~Pad::Touchpad) | Pad::Share;
        std::optional<Mode> mode;
        if (delta) {
            mode = delta->mode;
            look_.add(*delta, now);
        } else {
            look_ = {};
        }
        Entry next{pad, mode, now};
        if (!edges_.empty()) {
            const auto& last = edges_.back();
            if (last.pad.buttons == pad.buttons && last.pad.l2 == pad.l2 && last.pad.r2 == pad.r2 && last.look == mode) {
                edges_.back() = next;
                return;
            }
        }
        if (edges_.size() >= 16) {
            edges_.clear();
            neutral_ = true;
        }
        edges_.push_back(next);
    }

    std::optional<Pad> sample(Time now) {
        if (active_ && now - latest_ > expiry) release();
        if (std::exchange(neutral_, false)) return Pad{};
        if (!active_) return std::nullopt;
        while (!edges_.empty() && now - edges_.front().at > expiry) edges_.pop_front();
        if (!edges_.empty()) {
            current_ = edges_.front();
            edges_.pop_front();
        }
        auto pad = current_.pad;
        if (current_.look && *current_.look == look_.mode()) {
            const auto movement = look_.sample(now);
            if (*current_.look == Mode::Map) {
                pad.leftX = movement.x;
                pad.leftY = movement.y;
            } else {
                pad.rightX = movement.x;
                pad.rightY = movement.y;
            }
        }
        return pad;
    }
private:
    void release() {
        neutral_ |= active_;
        active_ = false;
        look_ = {};
        edges_.clear();
        current_ = {};
    }
    bool active_ = false, neutral_ = false;
    Time latest_ = 0;
    std::deque<Entry> edges_;
    Entry current_{};
    remoteplay::MouseLookSender look_;
};
} // namespace veyra::xbox
