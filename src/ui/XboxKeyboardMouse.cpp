// SPDX-License-Identifier: GPL-3.0-only
#include "veyra/ui/XboxKeyboardMouse.h"
#include "veyra/ui/QmlPlayerBridge.h"
#include "veyra/engine/EngineController.h"

namespace veyra::ui {
XboxKeyboardMouse::XboxKeyboardMouse(QmlPlayerBridge& bridge, engine::EngineController& engine)
    : bridge_(bridge), engine_(engine) {
    mapper_.lookCurve = Ps5MouseDefaults::lookCurve;
    connect(&bridge_, &QmlPlayerBridge::mediaOpenRequested, this, &XboxKeyboardMouse::release);
    connect(&bridge_, &QmlPlayerBridge::preferencesChanged, this, [this] {
        if (!captured()) return;
        if (!bridge_.preferences().value("xboxKeyboardMouseEnabled").toBool()) release();
        else capture_->setLocalShortcuts(bridge_.shortcuts());
    });
}
void XboxKeyboardMouse::createCapture() {
    capture_ = std::make_unique<Ps5InputCapture>(mapper_, [](Ps5CalibrationKey) { return false; },
                                                 [](unsigned) { return false; }, std::function<bool()>{},
                                                 [this] { return bridge_.fullscreenStatsShortcutEnabled(); });
    connect(capture_.get(), &StreamInputCapture::capturedChanged, this, [this](bool on) {
        if (!on) engine_.xboxGtaInput(target_, {}, nullptr);
        emit changed();
    });
    connect(capture_.get(), &Ps5InputCapture::helpRequested, this, &XboxKeyboardMouse::helpRequested);
    connect(capture_.get(), &Ps5InputCapture::screenshotRequested, &bridge_, &QmlPlayerBridge::takeScreenshot);
    connect(capture_.get(), &Ps5InputCapture::recordingRequested, this, [this] { bridge_.toggleRecording("shortcut"); });
    connect(capture_.get(), &Ps5InputCapture::replayRequested, this, [this] { bridge_.saveReplay("shortcut"); });
}
XboxKeyboardMouse::~XboxKeyboardMouse() { release(); }
void XboxKeyboardMouse::release() { if (capture_) capture_->capture(false); }
void XboxKeyboardMouse::setTarget(uint64_t target) {
    if (target_ == target) return;
    release(); // Send neutral to the old generation before adopting a new target.
    mapper_.resetInputSession();
    mapper_.restoreDrivingMode(false);
    target_ = target;
    emit changed();
}
bool XboxKeyboardMouse::begin(HWND window, uint64_t target) {
    setTarget(target);
    const auto settings = bridge_.preferences();
    if (!window || !target || !settings.value("xboxKeyboardMouseEnabled").toBool()
        || bridge_.ps5KeyboardMouseCaptured() || bridge_.moonlightCaptured()) return false;
    mapper_.setLookSpeedPercent(settings.value("xboxMouseLookSpeed", Ps5MouseDefaults::lookSpeed).toInt());
    mapper_.setAimSpeedPercent(settings.value("xboxMouseAimSpeed", Ps5MouseDefaults::aimSpeed).toInt());
    if (!capture_) createCapture();
    capture_->setLocalShortcuts(bridge_.shortcuts());
    capture_->setWindow(GetAncestor(window, GA_ROOT));
    return capture_->capture(true);
}
bool XboxKeyboardMouse::poll() {
    if (!captured()) return false;
    Ps5KeyboardMouse::MouseMotion motion;
    const auto pad = mapper_.sample(capture_->secondsSinceSample(), &motion, remoteplay::monotonic100ns());
    engine_.xboxGtaInput(target_, pad, motion.lookDelta ? &*motion.lookDelta : nullptr);
    if (lastDriving_ != driving() || lastMap_ != mapMenu() || lastGear_ != throttleGear()) {
        lastDriving_ = driving();
        lastMap_ = mapMenu();
        lastGear_ = throttleGear();
        emit changed();
    }
    return true;
}
}
