// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <algorithm>
#include <array>
#include <bitset>
#include <cmath>
#include <optional>
#include <utility>
#include <windows.h>

#include "veyra/remoteplay/Types.h"
#include "veyra/ui/Ps5LookCurve.h"
#include "veyra/ui/Ps5VehicleEntryDetector.h"

namespace veyra::ui {

// GTA's Classic layout. The game receives one ordinary DualSense input state
// on each existing Remote Play controller tick.
class Ps5KeyboardMouse {
    using Pad = remoteplay::ControllerState;
    using EntryInput = Ps5VehicleEntryDetector::Input;

public:
    struct MouseMotion {
        double x = 0;
        double y = 0;
        bool saturated = false;
        double pendingCounts = 0;
        double discardedCounts = 0;
        std::optional<remoteplay::MouseLookDelta> lookDelta;
    };

    void key(unsigned vk, bool down, bool dialogueVisible = false) {
        if (vk == 'H') {
            clearRawMouse();
            held_.set('H', down && !calibration.active() && !lowCalibration.active() && !mapShortcutActive());
            if (!held_['H']) vehicleEntry_.releaseHotwire();
            dx_ = dy_ = 0;
            return;
        }
        if (vk >= 256 || calibration.active() || lowCalibration.active()) return;
        if (vk == 'R' || vk == 'F' || (vk == 'E' && driving_)) {
            const auto choice = vk == 'E' ? Pad::Triangle : vk == 'R' ? Pad::Square : Pad::Circle;
            if (dialogueHeld_ & choice) {
                if (!down) dialogueHeld_ &= ~choice;
                return;
            }
            if (down && !held_[vk] && dialogueVisible && focusHeld() && !mapShortcutActive()) {
                dialogueHeld_ |= choice;
                dialoguePressed_ |= choice;
                return;
            }
        }
        if (mapShortcutActive()) {
            if (down && !held_[vk]) pressed_.set(vk);
            held_.set(vk, down);
            return;
        }
        if (!driving_ && down && !held_[vk] && (vk == 'F' || vk == 'E'))
            pendingEntryInput_ = EntryInput::InteractPressed;
        if (vk == VK_LMENU && down && !held_[vk]) {
            partnerSolo_ = held_.none() && !touchpadHeld_;
            partnerWait_ = 0.30;
        } else if (vk == VK_LMENU || down) {
            cancelPendingPartner();
        }
        if ((vk == VK_MBUTTON || vk == VK_F6) && down && !held_[vk]) {
            setDriving(!driving_);
        }
        if (vk == 'B' && driving_ && down && !held_[vk]) {
            throttleGear_ = throttleGear_ == fullThrottleGear ? 1 : throttleGear_ + 1;
        }
        if (vk == 'F' && !down && driving_ && held_[vk]) {
            // Keep Triangle's tap if F went down and up before the next tick.
            const bool pendingExit = pressed_[vk];
            setDriving(false);
            pressed_.set(vk, pendingExit);
            pendingEntryInput_ = EntryInput::DrivingInteractReleased;
        }
        if (vk == 'Q' && driving_ && down != held_[vk]) {
            radioHoldSeconds_ = 0.0;
            clearScroll();
            if (down) {
                loadoutHoldSeconds_ = 0.0;
                loadoutX_ = loadoutY_ = 0.0;
            }
        }
        if (vk == VK_TAB && !driving_ && held_[VK_RBUTTON] && down != held_[vk]) clearScroll();
        if (vk == VK_TAB && down && !held_[vk]) {
            clearRawMouse();
            loadoutHoldSeconds_ = 0.0;
            loadoutX_ = loadoutY_ = 0.0;
            if (!driving_) dx_ = dy_ = 0.0;
        }
        if (vk == VK_RBUTTON && !driving_ && down != held_[vk]) {
            clearRawMouse();
            dx_ = dy_ = 0;
            clearScroll(); // Scope steps and regular D-pad presses belong to different game actions.
        }
        if (down && !held_[vk]) pressed_.set(vk);
        held_.set(vk, down);
    }

    void beginRawMouse() {
        rawMouse_ = std::make_shared<remoteplay::MouseAim>();
        unpolledLook_ = std::make_shared<remoteplay::PendingLookReports>();
    }

    void mouseMove(int dx, int dy, remoteplay::HostTime time = 0) {
        if (mapStep_ == MapStep::Menu) {
            if (time && timestampedMouse()) rawMouse_->move(dx, dy, time, remoteplay::MouseAim::Motion::Map);
            dx_ += dx;
            dy_ += dy;
            return;
        }
        if (mapShortcutActive() || held_['H'] || calibration.active() || lowCalibration.turning()) return;
        if (held_[VK_TAB] && (!driving_ || loadoutHoldSeconds_ >= menuHoldSeconds)) {
            loadoutX_ += dx;
            loadoutY_ += dy;
            const double distance = std::hypot(loadoutX_, loadoutY_);
            if (distance > loadoutRadius) {
                loadoutX_ *= loadoutRadius / distance;
                loadoutY_ *= loadoutRadius / distance;
            }
            return;
        }
        if (time && timestampedOnFoot() && (held_[VK_RBUTTON] || freeLook()))
            rawMouse_->move(dx, dy, time, held_[VK_RBUTTON] ? remoteplay::MouseAim::Motion::Aim
                                                            : remoteplay::MouseAim::Motion::Look);
        // Preserve small opposite HID reports as net displacement. A
        // saturated burst still waiting in this tick yields to a reversal.
        const double tickCapacity = (freeLook() ? lookCurve.rates.back() / degreesPerCount() : aimCountsPerSecond()) * lastLookSeconds_;
        if (dx_ * dx < 0 && std::abs(dx_) >= tickCapacity) dx_ = 0;
        if (dy_ * dy < 0 && std::abs(dy_) >= tickCapacity) dy_ = 0;
        dx_ += dx;
        dy_ += dy;
        if (time && timestampedMouse() && freeLook() && (dx || dy))
            unpolledLook_->publish({dx_, dy_, dx, dy, time});
    }

    void mouseButton(int button, bool down) {
        constexpr unsigned keys[] = {0, VK_LBUTTON, VK_MBUTTON, VK_RBUTTON, VK_XBUTTON1, VK_XBUTTON2};
        if (button >= 1 && button <= 5) key(keys[button], down);
    }

    void cancelPendingPartner() { partnerSolo_ = false; }

    void touchpadButton(bool down) {
        if (calibration.active() || lowCalibration.active()) return;
        if (down) cancelPendingPartner();
        if (down && !touchpadHeld_) touchpadPressed_ = true;
        touchpadHeld_ = down;
    }

    void scroll(int delta) {
        if (!delta || calibration.active() || lowCalibration.active()) return;
        cancelPendingPartner();
        const bool scope = scopeZoomActive();
        if (mapStep_ == MapStep::Menu || scope) {
            zoomWheel_.add(delta, scope);
            return;
        }
        // The first opposite report drops unissued travel, even on a high-resolution wheel.
        // A new press still needs a full detent, and an active pulse finishes normally.
        if ((pendingScrollDelta_ < 0) != (delta < 0)) pendingScrollDelta_ = 0;
        constexpr int limit = 2 * WHEEL_DELTA;
        const int boundedDelta = std::clamp(delta, -limit, limit);
        pendingScrollDelta_ = std::clamp(pendingScrollDelta_ + boundedDelta, -limit, limit);
    }

    void setLookSpeedPercent(int percent) {
        lookSpeedPercent_ = std::clamp(percent, 50, 300);
    }

    void setAimSpeedPercent(int percent) { aimSpeedPercent_ = std::clamp(percent, 50, 300); }
    void setPrecisionSmoothing(bool enabled) {
        if (smoothPrecision_ != enabled) clearRawMouse();
        smoothPrecision_ = enabled;
    }

    void setMouseStartPercent(int percent) {
        // Keep the low-speed segment below the first measured anchor (40%).
        const auto start = std::clamp(percent, 0, 30) / 100.0;
        if (startDeflection_ != start) clearRawMouse();
        startDeflection_ = start;
    }

    Ps5LookCurve lookCurve;
    Ps5LookCalibration calibration;
    Ps5LowLookCalibration lowCalibration;
    // Driving L2 is the brake. Only the on-foot right mouse button enters aim.
    bool freeLook() const { return driving_ || (!held_[VK_RBUTTON] && !pressed_[VK_RBUTTON]); }
    void releaseCapture() {
        // Confirm has already sent Cross. Close has already sent Circle.
        const bool mapOpen = mapStep_ == MapStep::Confirm || mapStep_ == MapStep::Menu;
        const int gear = throttleGear_;
        reset();
        if (mapOpen) {
            mapStep_ = MapStep::Menu;
            throttleGear_ = gear;
        }
    }
    void reset() {
        clearRawMouse();
        auto rawMouse = std::move(rawMouse_);
        auto unpolled = std::move(unpolledLook_);
        const int lookSpeed = lookSpeedPercent_;
        const int aimSpeed = aimSpeedPercent_;
        const bool smoothing = smoothPrecision_;
        const auto curve = lookCurve;
        const double start = startDeflection_;
        auto vehicleEntry = vehicleEntry_;
        vehicleEntry.cancel();
        const bool driving = driving_;
        *this = {};
        rawMouse_ = std::move(rawMouse);
        unpolledLook_ = std::move(unpolled);
        lookSpeedPercent_ = lookSpeed;
        aimSpeedPercent_ = aimSpeed;
        smoothPrecision_ = smoothing;
        lookCurve = curve;
        startDeflection_ = start;
        vehicleEntry_ = vehicleEntry;
        driving_ = driving;
    }
    bool driving() const { return driving_; }
    bool focusHeld() const { return held_[VK_RBUTTON]; }
    bool mapMenu() const { return mapStep_ == MapStep::Menu || mapStep_ == MapStep::Close; }
    bool mapShortcutActive() const { return mapStep_ != MapStep::Idle; }
    int throttleGear() const { return throttleGear_; }
    void restoreDrivingMode(bool driving) { setDriving(driving); }

    void resetInputSession() {
        if (mapShortcutActive()) reset();
        pendingEntryInput_ = EntryInput::OnFoot;
        vehicleEntry_.reset();
    }
    void observeUncapturedPad(const Pad& pad) {
        if (pad.buttons & (Pad::Circle | Pad::Options)) mapStep_ = MapStep::Idle;
    }

    remoteplay::HostTime vehicleCardRequest(remoteplay::HostTime now) const { return vehicleEntry_.cardRequest(now); }
    Ps5VehicleEntryDetector::Evidence updateVehicleFeedback(const remoteplay::ControllerFeedback& feedback,
                               remoteplay::HostTime now, bool captured, remoteplay::HostTime confirmedCard = 0,
                               remoteplay::HostTime appearedCard = 0) {
        auto input = std::exchange(pendingEntryInput_, EntryInput::OnFoot);
        if (!captured || driving_ || calibration.active() || lowCalibration.active()) input = EntryInput::Inactive;
        using Menu = Ps5VehicleEntryDetector::Menu;
        Menu menu = Menu::None;
        if (mapShortcutActive() || pressed_['M']) menu = Menu::QuickMap;
        else if (pressed_[VK_ESCAPE]) menu = Menu::OptionsPressed;
        else if (pressed_[VK_BACK] || pressed_[VK_XBUTTON1]) menu = Menu::BackPressed;
        const auto evidence = vehicleEntry_.update(input, feedback, now, pressed_['Z'], held_['H'], confirmedCard, menu, appearedCard);
        if (evidence) setDriving(true, true);
        return evidence;
    }

    remoteplay::ControllerState sample(double seconds, MouseMotion* motion = nullptr, remoteplay::HostTime time = 0) {
        Pad pad;
        pad.inputActive = true;
        if (calibration.active() || lowCalibration.turning()) {
            const double stick = lowCalibration.turning() ? lowCalibration.stick() : Ps5LookCurve::stick[calibration.step];
            dx_ = dy_ = 0;
            pad.rightX = static_cast<int16_t>(std::lround(32767 * stick));
            if (motion) *motion = {};
            return pad;
        }

        if (const auto mapButtons = sampleMapShortcut(seconds)) {
            // Keep movement and other keyboard inputs from moving the menu selection.
            pressed_.reset();
            clearScroll();
            touchpadPressed_ = false;
            touchpadTimeLeft_ = 0.0;
            dx_ = dy_ = 0.0;
            if (motion) *motion = {};
            pad.buttons = *mapButtons;
            return pad;
        }
        if (mapMenu()) {
            const auto keys = held_ | pressed_;
            pressed_.reset();
            constexpr std::pair<unsigned, Pad::Button> buttons[] = {
                {VK_LBUTTON, Pad::Cross}, {VK_RETURN, Pad::Cross}, {'T', Pad::Cross},
                {'F', Pad::Triangle}, {'E', Pad::Triangle},
                {VK_SPACE, Pad::Square}, {VK_XBUTTON2, Pad::Square},
                {VK_TAB, Pad::L1}, {'Q', Pad::R1}, {'C', Pad::R3},
                {VK_CONTROL, Pad::L3}, {VK_LCONTROL, Pad::L3}, {VK_RCONTROL, Pad::L3},
                {'W', Pad::Up}, {'S', Pad::Down},
                {VK_UP, Pad::Up}, {VK_DOWN, Pad::Down}, {VK_LEFT, Pad::Left}, {VK_RIGHT, Pad::Right}
            };
            for (const auto& [vk, button] : buttons) {
                if (keys[vk]) pad.buttons |= button;
            }
            const int zoom = zoomWheel_.sample(seconds, .075, .160);
            if (zoom > 0) pad.r2 = 255;
            if (zoom < 0) pad.l2 = 255;
            const double mouseX = std::exchange(dx_, 0.0);
            const double mouseY = std::exchange(dy_, 0.0);
            const double interval = std::max(seconds, 0.004);
            const auto [leftX, leftY] = remoteplay::MouseLookDelta::mapPan(lookCurve, mouseX / interval, mouseY / interval);
            pad.leftX = leftX;
            pad.leftY = leftY;
            if (motion) {
                *motion = {};
                if (time && timestampedMouse()) {
                    auto& delta = motion->lookDelta.emplace();
                    delta.mode = remoteplay::MouseLookMode::Map;
                    delta.curve = lookCurve;
                    delta.rawMouse = rawMouse_;
                }
            }
            return pad;
        }

        // Preserve a press even if it was released between two controller ticks.
        const bool useFreeLook = freeLook();
        pad.buttons |= std::exchange(dialoguePressed_, 0u);
        if (focusHeld()) pad.buttons |= dialogueHeld_;
        const auto keys = held_ | pressed_;
        const bool tuningRadio = driving_ && held_['Q'];
        if (tuningRadio && !pressed_['Q'])
            radioHoldSeconds_ = std::min(menuHoldSeconds, radioHoldSeconds_ + seconds);
        if (!tuningRadio && held_[VK_TAB] && !pressed_[VK_TAB])
            loadoutHoldSeconds_ = std::min(menuHoldSeconds, loadoutHoldSeconds_ + seconds);
        const bool loadout = loadoutHoldSeconds_ >= menuHoldSeconds;
        if (!held_[VK_TAB]) loadoutHoldSeconds_ = 0.0;
        if (partnerButtonDown(seconds)) pad.buttons |= Pad::Right;
        pressed_.reset();
        constexpr std::pair<unsigned, Pad::Button> buttons[] = {
            {VK_RETURN, Pad::Cross}, {'T', Pad::Cross}, {VK_BACK, Pad::Circle}, {'F', Pad::Triangle},
            {VK_XBUTTON1, Pad::Circle}, {VK_XBUTTON2, Pad::Square},
            {VK_TAB, Pad::L1}, {'C', Pad::R3}, {'Z', Pad::Down},
            {'V', Pad::Touchpad}, {VK_ESCAPE, Pad::Options},
            {VK_UP, Pad::Up}, {VK_DOWN, Pad::Down}, {VK_LEFT, Pad::Left}, {VK_RIGHT, Pad::Right}
        };
        for (const auto& [vk, button] : buttons) {
            if (keys[vk]) pad.buttons |= button;
        }
        // Give a quick touchpad tap time to reach the game even after the finger lifts.
        if (std::exchange(touchpadPressed_, false)) touchpadTimeLeft_ = 0.040;
        else touchpadTimeLeft_ = std::max(0.0, touchpadTimeLeft_ - seconds);
        if (touchpadHeld_ || touchpadTimeLeft_ > 0.0) pad.buttons |= Pad::Touchpad;
        if (keys[VK_CAPITAL]) pad.buttons |= Pad::L3 | Pad::R3;
        if (scopeZoomActive()) {
            const int zoom = zoomWheel_.sample(seconds, .040, .100);
            if (zoom > 0) pad.buttons |= Pad::Up;
            if (zoom < 0) pad.buttons |= Pad::Down;
        } else if (!tuningRadio || radioHoldSeconds_ >= menuHoldSeconds)
            pad.buttons |= sampleScroll(seconds, tuningRadio);
        if (driving_) {
            pad.l2 = keys['S'] ? 255 : 0;
            pad.r2 = keys['W'] ? throttleByGear[throttleGear_ - 1] : 0;
            if (keys[VK_RBUTTON]) pad.buttons |= Pad::Up;
            if (keys[VK_SPACE]) pad.buttons |= Pad::Cross;
            if (keys['E'] || keys['G']) pad.buttons |= Pad::L3;
            if (keys['X']) pad.buttons |= Pad::Square;
            if (keys[VK_LBUTTON]) pad.buttons |= Pad::R1;
            if (keys['1'] || keys['Q']) pad.buttons |= Pad::Left;
            if (keys['3']) pad.buttons |= Pad::Right;
            // Aircraft yaw is on the face buttons in Classic. Keep it separate
            // from the shared A/D left-stick input for ground steering.
            if (keys[VK_NUMPAD7] || keys['U']) pad.buttons |= Pad::Square;
            if (keys[VK_NUMPAD9] || keys['O']) pad.buttons |= Pad::Circle;
        } else {
            pad.l2 = keys[VK_RBUTTON] ? 255 : 0;
            pad.r2 = keys[VK_LBUTTON] ? 255 : 0;
            if (keys['Q']) pad.buttons |= Pad::R1;
            if (keys['E']) pad.buttons |= Pad::Triangle;
            if (keys[VK_SHIFT] || keys[VK_LSHIFT] || keys[VK_RSHIFT]) pad.buttons |= Pad::Cross;
            if (keys[VK_SPACE]) pad.buttons |= Pad::Square;
            if (keys[VK_CONTROL] || keys[VK_LCONTROL] || keys[VK_RCONTROL]) pad.buttons |= Pad::L3;
            if (keys['G'] || keys['R']) pad.buttons |= Pad::Circle;
        }

        // The minigame requires absolute stick positions for as long as H is held.
        // With no mouse delta the session submits these axes directly.
        if (held_['H']) {
            pad.leftX = 32767;
            pad.rightX = -32767;
            if (motion) *motion = {};
            return pad;
        }
        const bool left = keys['A'] || (driving_ && (keys[VK_NUMPAD4] || keys['J']));
        const bool right = keys['D'] || (driving_ && (keys[VK_NUMPAD6] || keys['L']));
        const int x = int(right) - int(left);
        const bool forward = driving_ ? keys[VK_NUMPAD8] || keys['I'] || keys[VK_LSHIFT] : keys['W'];
        const bool backward = driving_ ? keys[VK_NUMPAD5] || keys['K'] || keys[VK_LCONTROL] : keys['S'];
        const int y = int(backward) - int(forward);
        constexpr int diagonal = 23170; // 32767 / sqrt(2)
        const int walk = x && y ? diagonal : stickMax;
        pad.leftX = static_cast<int16_t>(x * walk);
        pad.leftY = static_cast<int16_t>(y * walk);

        if (loadout || (!driving_ && held_[VK_TAB])) {
            // Keep the stick centered until the wheel opens, then hold the selection through L1 release.
            if (loadout) {
                pad.rightX = static_cast<int16_t>(std::lround(stickMax * loadoutX_ / loadoutRadius));
                pad.rightY = static_cast<int16_t>(std::lround(stickMax * loadoutY_ / loadoutRadius));
            }
            if (driving_ || held_[VK_TAB]) dx_ = dy_ = 0.0;
            if (motion) *motion = {};
            return pad;
        }
        const double rawX = std::exchange(dx_, 0.0);
        const double rawY = std::exchange(dy_, 0.0);
        if (motion) *motion = {rawX, rawY};
        using Mode = remoteplay::MouseLookMode;
        const auto mode = driving_ ? Mode::Vehicle : (useFreeLook ? Mode::OnFoot : Mode::Aim);
        const double perCount = useFreeLook ? degreesPerCount() : 1.0 / aimCountsPerSecond();
        remoteplay::MouseLookDelta delta{rawX * perCount, rawY * perCount, lookCurve, startDeflection_, mode, seconds, smoothPrecision_};
        if (time && timestampedMouse() && useFreeLook) {
            unpolledLook_->publish({});
            delta.unpolledLook = unpolledLook_;
            delta.ratePerCount = perCount;
        }
        if (time && timestampedOnFoot()) {
            delta.rawMouse = rawMouse_;
            delta.ratePerCount = perCount;
        }
        if (mode == Mode::Aim && delta.rawMouse) {
            const auto aim = rawMouse_->sample(time, perCount);
            pad.rightX = aim.x;
            pad.rightY = aim.y;
            if (motion) {
                motion->lookDelta = delta;
                motion->saturated = aim.rate >= 1.0;
            }
            return pad;
        }
        if (motion) motion->lookDelta = delta; // An idle report also identifies the active mode.
        if (!(seconds > 0.0)) return pad;
        lastLookSeconds_ = seconds;
        const double distance = std::hypot(rawX, rawY);
        if (distance > 0.0) {
            const double rate = distance * perCount / seconds;
            const double radius = stickMax * delta.stickForRate(rate);
            pad.rightX = static_cast<int16_t>(std::lround(radius * rawX / distance));
            pad.rightY = static_cast<int16_t>(std::lround(radius * rawY / distance));
            if (motion) {
                motion->saturated = rate >= delta.maxRate();
                motion->discardedCounts = std::max(0.0, distance - seconds * delta.maxRate() / perCount);
            }
        }
        return pad;
    }

private:
    bool timestampedMouse() const { return rawMouse_ && smoothPrecision_ && startDeflection_ == 0.0; }
    bool scopeZoomActive() const {
        return !driving_ && held_[VK_RBUTTON] && !held_[VK_TAB] && !mapShortcutActive();
    }
    bool timestampedOnFoot() const { return timestampedMouse() && !driving_; }
    void clearRawMouse() {
        // An owner still sending the old mode must not interpret new mouse
        // reports as input for that mode before the UI sends the transition.
        if (rawMouse_) {
            rawMouse_->clear();
            unpolledLook_->publish({});
            beginRawMouse();
        }
    }
    static constexpr int stickMax = 32767;
    enum class MapStep { Idle, Pause, Wait, Confirm, Menu, Close };
    static constexpr double mapPausePressSeconds = 0.050;
    static constexpr double mapConfirmDelaySeconds = 0.650;
    static constexpr double mapActionPressSeconds = 0.080;
    static constexpr std::array<unsigned, 4> mapExitKeys{'M', VK_ESCAPE, VK_BACK, VK_XBUTTON1};

    void resetMapControls(bool preserveExitKeys = true) {
        clearRawMouse();
        const auto held = held_;
        dialogueHeld_ = dialoguePressed_ = 0;
        held_.reset();
        if (preserveExitKeys) {
            // A key held while opening the map must not close it on a repeat.
            for (const unsigned key : mapExitKeys) held_.set(key, held[key]);
        }
        pressed_.reset();
        clearScroll();
        touchpadHeld_ = touchpadPressed_ = false;
        touchpadTimeLeft_ = 0.0;
        radioHoldSeconds_ = loadoutHoldSeconds_ = 0.0;
        loadoutX_ = loadoutY_ = dx_ = dy_ = 0.0;
        partnerSolo_ = false;
        partnerMinLeft_ = 0.0;
        pendingEntryInput_ = EntryInput::OnFoot;
    }

    std::optional<std::uint32_t> sampleMapShortcut(double seconds) {
        if (mapStep_ == MapStep::Idle) {
            if (!pressed_['M']) return std::nullopt;
            mapStep_ = MapStep::Pause;
            mapStepTimeLeft_ = mapPausePressSeconds;
            resetMapControls();
            return Pad::Options;
        }
        if (mapStep_ == MapStep::Menu) {
            if (!std::ranges::any_of(mapExitKeys, [this](unsigned key) { return pressed_[key]; }))
                return std::nullopt;
            mapStep_ = MapStep::Close;
            clearRawMouse();
            mapStepTimeLeft_ = mapActionPressSeconds;
            return Pad::Circle;
        }

        mapStepTimeLeft_ -= seconds;
        if (mapStepTimeLeft_ <= 0.0) {
            switch (mapStep_) {
            case MapStep::Pause:
                mapStep_ = MapStep::Wait;
                mapStepTimeLeft_ += mapConfirmDelaySeconds - mapPausePressSeconds;
                break;
            case MapStep::Wait:
                mapStep_ = MapStep::Confirm;
                mapStepTimeLeft_ = mapActionPressSeconds;
                break;
            case MapStep::Confirm:
                mapStep_ = MapStep::Menu;
                resetMapControls();
                break;
            case MapStep::Close:
                mapStep_ = MapStep::Idle;
                resetMapControls(false);
                break;
            case MapStep::Idle:
            case MapStep::Menu:
                break;
            }
        }
        if (mapStep_ == MapStep::Pause) return Pad::Options;
        if (mapStep_ == MapStep::Confirm) return Pad::Cross;
        if (mapStep_ == MapStep::Close) return Pad::Circle;
        return 0; // Release the previous button even if another key is held.
    }

    // The stream supplies controller inputs, so menu entry follows the game's default hold gesture.
    static constexpr double menuHoldSeconds = 0.50;
    static constexpr double loadoutRadius = 128.0;
    // R2 values for 35%, 65%, and 100% throttle.
    static constexpr std::array<uint8_t, 3> throttleByGear{89, 166, 255};
    static constexpr int fullThrottleGear = static_cast<int>(throttleByGear.size());

    bool partnerButtonDown(double seconds) {
        // Keep short Alt chords local, and give a committed hold time to reach the game.
        partnerMinLeft_ = std::max(0.0, partnerMinLeft_ - seconds);
        if (partnerSolo_ && partnerWait_ > 0.0 && !pressed_[VK_LMENU]) {
            partnerWait_ = std::max(0.0, partnerWait_ - seconds);
            if (partnerWait_ == 0.0) partnerMinLeft_ = 0.65;
        }
        return (partnerSolo_ && partnerWait_ == 0.0) || partnerMinLeft_ > 0.0;
    }

    double aimCountsPerSecond() const {
        const double fullSpeed = timestampedOnFoot() ? remoteplay::MouseAim::fullSpeedCounts : 4000.0;
        return fullSpeed * 100.0 / aimSpeedPercent_;
    }
    double degreesPerCount() const { return 0.02 * lookSpeedPercent_ / 100.0; }

    void clearScroll() {
        pendingScrollDelta_ = 0;
        scrollButton_ = 0;
        scrollTimeLeft_ = 0.0;
        zoomWheel_ = {};
    }

    struct ZoomWheel {
        int remainder = 0, steps = 0, direction = 0;
        double timeLeft = 0.0, detentAge = 0.0;

        void add(int delta, bool discardOpposite) {
            if (discardOpposite) {
                if ((remainder < 0) != (delta < 0)) remainder = 0;
                if ((steps < 0) != (delta < 0)) steps = 0;
            }
            const auto total = std::int64_t(remainder) + delta;
            const int whole = static_cast<int>(total / WHEEL_DELTA);
            remainder = static_cast<int>(total % WHEEL_DELTA);
            if (!whole) return;
            if ((steps > 0) != (whole > 0)) steps = 0;
            steps = std::clamp(steps + whole, -2, 2);
        }

        int sample(double seconds, double tap, double repeat) {
            detentAge = std::min(repeat, detentAge + seconds);
            timeLeft = std::max(0.0, timeLeft - seconds);
            if (steps) {
                const int next = steps > 0 ? 1 : -1;
                const bool rolling = std::abs(steps) > 1 || (next == direction && detentAge < repeat);
                direction = next;
                detentAge = 0.0;
                timeLeft = rolling ? repeat : tap;
                steps = 0;
            }
            return timeLeft > 0.0 ? direction : 0;
        }
    };

    std::uint32_t sampleScroll(double seconds, bool tuningRadio) {
        constexpr double pulseSeconds = 0.040;
        scrollTimeLeft_ = std::max(0.0, scrollTimeLeft_ - seconds);
        if (scrollTimeLeft_ > 0.0) return scrollButton_;

        // Give the game time to see both the press and the release between detents.
        if (scrollButton_) {
            scrollButton_ = 0;
            scrollTimeLeft_ = pulseSeconds;
        } else if (std::abs(pendingScrollDelta_) >= WHEEL_DELTA) {
            const bool up = pendingScrollDelta_ > 0;
            pendingScrollDelta_ += up ? -WHEEL_DELTA : WHEEL_DELTA;
            scrollButton_ = tuningRadio ? (up ? Pad::L1 : Pad::R1) : (up ? Pad::Up : Pad::Down);
            scrollTimeLeft_ = pulseSeconds;
        }
        return scrollButton_;
    }

    void setDriving(bool driving, bool confirmedEntry = false) {
        clearRawMouse();
        // Carry physical movement holds into the driving mapping on automatic entry.
        // Options has the same meaning in both modes.
        const auto previousHeld = held_;
        dialogueHeld_ = dialoguePressed_ = 0;
        const bool optionsPressed = confirmedEntry && pressed_[VK_ESCAPE];
        held_.reset();
        held_.set(VK_MBUTTON, previousHeld[VK_MBUTTON]);
        held_.set(VK_F6, previousHeld[VK_F6]);
        if (confirmedEntry) {
            for (const unsigned key : std::array{'W', 'A', 'S', 'D'}) {
                held_.set(key, previousHeld[key]);
            }
            held_.set(VK_ESCAPE, previousHeld[VK_ESCAPE]);
            held_.set('H', previousHeld['H']); // Keep both sticks engaged until the hotwire key is released.
        }
        pressed_.reset();
        pressed_.set(VK_ESCAPE, optionsPressed);
        pendingEntryInput_ = EntryInput::OnFoot;
        vehicleEntry_.cancel();
        partnerSolo_ = false;
        partnerMinLeft_ = 0.0;
        clearScroll();
        radioHoldSeconds_ = loadoutHoldSeconds_ = 0.0;
        loadoutX_ = loadoutY_ = 0.0;
        dx_ = dy_ = 0;
        driving_ = driving;
        throttleGear_ = fullThrottleGear;
    }

    std::bitset<256> held_, pressed_;
    EntryInput pendingEntryInput_ = EntryInput::OnFoot;
    std::shared_ptr<remoteplay::MouseAim> rawMouse_;
    std::shared_ptr<remoteplay::PendingLookReports> unpolledLook_;
    std::uint32_t dialogueHeld_ = 0, dialoguePressed_ = 0;
    MapStep mapStep_ = MapStep::Idle;
    double mapStepTimeLeft_ = 0.0;
    double dx_ = 0;
    double dy_ = 0;
    double lastLookSeconds_ = 0.008;
    double startDeflection_ = 0.14;
    int lookSpeedPercent_ = 100;
    int aimSpeedPercent_ = 100;
    bool smoothPrecision_ = true;
    double radioHoldSeconds_ = 0.0;
    double loadoutHoldSeconds_ = 0.0;
    double loadoutX_ = 0.0, loadoutY_ = 0.0;
    int pendingScrollDelta_ = 0;
    std::uint32_t scrollButton_ = 0;
    double scrollTimeLeft_ = 0.0;
    ZoomWheel zoomWheel_;
    double touchpadTimeLeft_ = 0.0;
    bool touchpadPressed_ = false;
    bool touchpadHeld_ = false;
    bool partnerSolo_ = false;
    double partnerWait_ = 0.0;
    double partnerMinLeft_ = 0.0;
    bool driving_ = false;
    int throttleGear_ = fullThrottleGear;
    Ps5VehicleEntryDetector vehicleEntry_;
};

} // namespace veyra::ui
