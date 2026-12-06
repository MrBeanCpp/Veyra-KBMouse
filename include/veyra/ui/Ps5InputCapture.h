// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <QElapsedTimer>
#include <QKeySequence>
#include <QVariantMap>

#include <array>
#include <functional>

#include "veyra/ui/StreamInputCapture.h"

namespace veyra::ui {

class Ps5KeyboardMouse;
enum class Ps5CalibrationKey { TurnRate, LowSpeed, Stationary };

class Ps5InputCapture final : public StreamInputCapture {
    Q_OBJECT
public:
    Ps5InputCapture(Ps5KeyboardMouse& keyboardMouse, std::function<bool(Ps5CalibrationKey)> canCalibrate,
                    std::function<bool(unsigned)> dialogueShortcut, std::function<bool()> tryToggleMicMute = {},
                    std::function<bool()> fullscreenStatsEnabled = {});
    ~Ps5InputCapture() override;

    double secondsSinceSample();
    void setLocalShortcuts(const QVariantMap& shortcuts);

signals:
    void helpRequested();
    void calibrationRequested(Ps5CalibrationKey key);
    void screenshotRequested();
    void recordingRequested();
    void replayRequested();

private:
    enum class KeyRoute { Unclaimed, Consume, Forward, Help, Release };
    struct Shortcut {
        unsigned vk = 0;
        Qt::KeyboardModifiers modifiers{};
        static Shortcut fromSequence(const QKeySequence& sequence);
        bool matches(WPARAM key, Qt::KeyboardModifiers mods) const { return vk && key == vk && mods == modifiers; }
    };

    void captureStarted() override;
    void captureEnded() override;
    bool filterInput(const MSG& msg, qintptr* result) override;
    bool filterKey(const MSG& msg, qintptr* result);
    void key(uint32_t virtualKey, uint32_t scanCode, bool extended, bool down) override;
    void mouseMove(int dx, int dy) override;
    void mouseButton(int button, bool down) override;
    void scroll(int delta, bool horizontal) override;

    Ps5KeyboardMouse& keyboardMouse_;
    std::function<bool(Ps5CalibrationKey)> canCalibrate_;
    std::function<bool(unsigned)> dialogueShortcut_;
    std::function<bool()> fullscreenStatsEnabled_;
    std::function<bool()> tryToggleMicMute_;
    QElapsedTimer sampleClock_;
    Shortcut screenshot_, fullscreen_, recording_, replay_, gameSub_, frameStats_;
    std::array<KeyRoute, 256> keys_{};
    bool touchpadRegistered_ = false;
    bool touchpadClickSeen_ = false;
};

} // namespace veyra::ui
