// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "veyra/ui/Ps5InputCapture.h"
#include "veyra/ui/Ps5KeyboardMouse.h"

namespace veyra::engine { class EngineController; }
namespace veyra::ui {
class QmlPlayerBridge;

// Independent capture lifetime, settings and mapper instance for one Xbox session.
class XboxKeyboardMouse final : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool ready READ ready NOTIFY changed)
    Q_PROPERTY(bool captured READ captured NOTIFY changed)
    Q_PROPERTY(bool driving READ driving NOTIFY changed)
    Q_PROPERTY(bool mapMenu READ mapMenu NOTIFY changed)
    Q_PROPERTY(int throttleGear READ throttleGear NOTIFY changed)
public:
    XboxKeyboardMouse(QmlPlayerBridge& bridge, engine::EngineController& engine);
    ~XboxKeyboardMouse() override;
    bool ready() const { return target_ != 0; }
    bool captured() const { return capture_ && capture_->captured(); }
    bool driving() const { return mapper_.driving(); }
    bool mapMenu() const { return mapper_.mapMenu(); }
    int throttleGear() const { return mapper_.throttleGear(); }
    void setTarget(uint64_t target);
    void observePhysical(const remoteplay::ControllerState& state) { mapper_.observeUncapturedPad(state); }
    bool begin(HWND window, uint64_t target);
    Q_INVOKABLE void release();
    bool poll();
signals:
    void changed();
    void helpRequested();
private:
    void createCapture();
    QmlPlayerBridge& bridge_;
    engine::EngineController& engine_;
    uint64_t target_ = 0;
    Ps5KeyboardMouse mapper_;
    std::unique_ptr<Ps5InputCapture> capture_;
    bool lastDriving_ = false, lastMap_ = false;
    int lastGear_ = 3;
};
}
