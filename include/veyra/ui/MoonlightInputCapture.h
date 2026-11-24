// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "veyra/ui/StreamInputCapture.h"

namespace veyra::engine { class EngineController; }

namespace veyra::ui {

class MoonlightInputCapture final : public StreamInputCapture {
    Q_OBJECT
public:
    explicit MoonlightInputCapture(engine::EngineController& engine);
    ~MoonlightInputCapture() override;

signals:
    void quitRequested();      // Ctrl+Alt+Shift+Q
    void statsRequested();     // Ctrl+Alt+Shift+S

private:
    void captureEnded() override;
    bool filterInput(const MSG& msg, qintptr* result) override;
    void key(uint32_t virtualKey, uint32_t scanCode, bool extended, bool down) override;
    void mouseMove(int dx, int dy) override;
    void mouseButton(int button, bool down) override;
    void scroll(int delta, bool horizontal) override;

    engine::EngineController& engine_;
};

} // namespace veyra::ui
