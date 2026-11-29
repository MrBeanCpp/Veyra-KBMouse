#pragma once
#include "veyra/engine/Ps5PromptRecognizer.h"
#include <algorithm>

namespace veyra::engine::ps5prompts {
enum class Mapping { OnFoot, Driving, Map, OnFootDialogue, DrivingDialogueWithTriangle };

inline Mapping dialogueMapping(Mapping base, const Hints& hints, bool dialogue) {
    if (dialogue && base == Mapping::OnFoot) return Mapping::OnFootDialogue;
    if (dialogue && base == Mapping::Driving &&
        std::any_of(hints.items.begin(), hints.items.begin()+hints.count,
                    [](const Hint& h) { return h.button == Button::Triangle; }))
        return Mapping::DrivingDialogueWithTriangle;
    return base;
}
// Existing key values also select the vector keycaps drawn by Ps5WorldLabel.hlsl.
enum class Key : uint32_t { F, T, X, Space, Backspace, R, C, E, Ctrl, Tab, WheelUp, W, Mouse1, Q, WheelDown, S, Mouse2, Vertical, Horizontal, G, None };
constexpr Key keyFor(Button button, Mapping mode, bool dialogue = false) {
    const bool drive = mode == Mapping::Driving || mode == Mapping::DrivingDialogueWithTriangle;
    switch (button) {
    case Button::Triangle:
        if (mode == Mapping::Map) return Key::None;
        return mode == Mapping::OnFootDialogue || mode == Mapping::DrivingDialogueWithTriangle ? Key::E : Key::F;
    case Button::Square: return dialogue ? Key::R : drive ? Key::X : Key::Space;
    case Button::Cross: return Key::T;
    case Button::Circle: return dialogue ? Key::F : Key::Backspace;
    case Button::R3: return Key::C;
    case Button::L3: return mode == Mapping::DrivingDialogueWithTriangle ? Key::G : drive ? Key::E : Key::Ctrl;
    case Button::L1: return Key::Tab;
    case Button::R2: return mode == Mapping::Map ? Key::WheelUp : drive ? Key::W : Key::Mouse1;
    case Button::R1: return drive ? Key::Mouse1 : Key::Q;
    case Button::L2: return mode == Mapping::Map ? Key::WheelDown : drive ? Key::S : Key::Mouse2;
    case Button::DpadVertical: return Key::Vertical;
    case Button::DpadHorizontal: return Key::Horizontal;
    }
    return Key::None;
}
// Physical shortcuts follow live rows. Only the display retains fading labels.
inline bool dialogueShortcut(unsigned vk, Mapping mode, const Hints& hints) {
    if (mode == Mapping::Map || !hints.hasDialogueChoices(mode == Mapping::Driving))
        return false;
    return vk == 'R' || vk == 'F' ||
           (vk == 'E' && dialogueMapping(mode,hints,true) == Mapping::DrivingDialogueWithTriangle);
}
constexpr const char* keyName(Key key) {
    constexpr const char* names[]{"F","T","X","Space","Backspace","R","C","E","Ctrl","Tab","WheelUp","W","Mouse1","Q","WheelDown","S","Mouse2","↑↓","←→","G",""};
    static_assert(std::size(names) == unsigned(Key::None)+1);
    return names[unsigned(key)];
}
}
