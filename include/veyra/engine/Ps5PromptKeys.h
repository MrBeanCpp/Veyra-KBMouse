#pragma once
#include "veyra/engine/Ps5PromptRecognizer.h"

namespace veyra::engine::ps5prompts {
enum class Mapping { OnFoot, Driving, Map };
// The first five values also select the vector keycaps drawn by Ps5WorldLabel.hlsl.
enum class Key : uint32_t { F, T, X, Space, Backspace, R, C, E, Ctrl, Tab, WheelUp, W, Mouse1, Q, WheelDown, S, Mouse2, Vertical, Horizontal, None };
constexpr Key keyFor(Button button, Mapping mode, bool dialogue = false) {
    const bool drive = mode == Mapping::Driving;
    switch (button) {
    case Button::Triangle: return mode == Mapping::Map ? Key::None : Key::F;
    case Button::Square: return dialogue ? Key::R : drive ? Key::X : Key::Space;
    case Button::Cross: return Key::T;
    case Button::Circle: return dialogue ? Key::F : Key::Backspace;
    case Button::R3: return Key::C;
    case Button::L3: return drive ? Key::E : Key::Ctrl;
    case Button::L1: return Key::Tab;
    case Button::R2: return mode == Mapping::Map ? Key::WheelUp : drive ? Key::W : Key::Mouse1;
    case Button::R1: return drive ? Key::Mouse1 : Key::Q;
    case Button::L2: return mode == Mapping::Map ? Key::WheelDown : drive ? Key::S : Key::Mouse2;
    case Button::DpadVertical: return Key::Vertical;
    case Button::DpadHorizontal: return Key::Horizontal;
    }
    return Key::None;
}
constexpr const char* keyName(Key key) {
    constexpr const char* names[]{"F","T","X","Space","Backspace","R","C","E","Ctrl","Tab","WheelUp","W","Mouse1","Q","WheelDown","S","Mouse2","↑↓","←→",""};
    static_assert(std::size(names) == unsigned(Key::None)+1);
    return names[unsigned(key)];
}
}
