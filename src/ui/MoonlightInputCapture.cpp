// SPDX-License-Identifier: GPL-3.0-only
#include "veyra/ui/MoonlightInputCapture.h"

#include "veyra/engine/EngineController.h"

namespace veyra::ui {

MoonlightInputCapture::MoonlightInputCapture(engine::EngineController& engine)
    : StreamInputCapture(moonlight::InputRouter::Hotkeys::Moonlight, "moonlight-input"), engine_(engine) {}

MoonlightInputCapture::~MoonlightInputCapture() { capture(false); }

void MoonlightInputCapture::captureEnded() { engine_.moonlightReleaseInput(); }

bool MoonlightInputCapture::filterInput(const MSG& msg, qintptr* result) {
    const bool consumed = routeInput(msg, result);
    switch (takeReservedInput()) {
    case moonlight::Reserved::ReleaseCapture: capture(false); emit releaseRequested(); break;
    case moonlight::Reserved::Quit: capture(false); emit quitRequested(); break;
    case moonlight::Reserved::ToggleStats: emit statsRequested(); break;
    case moonlight::Reserved::None: break;
    }
    return consumed;
}

void MoonlightInputCapture::key(uint32_t virtualKey, uint32_t scanCode, bool extended, bool down) {
    engine_.moonlightKey(virtualKey, scanCode, extended, down);
}
void MoonlightInputCapture::mouseMove(int dx, int dy) { engine_.moonlightMouseMove(dx, dy); }
void MoonlightInputCapture::mouseButton(int button, bool down) { engine_.moonlightMouseButton(button, down); }
void MoonlightInputCapture::scroll(int delta, bool horizontal) { engine_.moonlightScroll(delta, horizontal); }

} // namespace veyra::ui
