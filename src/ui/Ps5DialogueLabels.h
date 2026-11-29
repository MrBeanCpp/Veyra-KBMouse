#pragma once

#include "veyra/engine/Ps5PromptKeys.h"
#include <cmath>

namespace veyra::ui {

// Display state only. Input routing still requires current focus and a live dialogue layout.
class DialoguePromptLabels {
    using Mapping = engine::ps5prompts::Mapping;
    using Clock = std::chrono::steady_clock;
    struct Row { float x{}, y{}; Clock::time_point until{}; };
    std::array<Row,2> rows_{};
    Mapping mode_ = Mapping::OnFoot;
public:
    uint32_t update(const engine::ps5prompts::Hints& hints, Mapping mode, bool focused, Clock::time_point now = Clock::now()) {
        using engine::ps5prompts::Button;
        std::array<Row,2> next{};
        uint32_t choices = 0;
        for (unsigned i = 0; mode != Mapping::Map && i < hints.count; ++i) {
            const auto& h = hints.items[i];
            if (h.floating || h.x < .82f || (h.button != Button::Square && h.button != Button::Circle)) continue;
            const auto slot = h.button == Button::Square ? 0 : 1;
            const auto& old = rows_[slot];
            const bool driving = mode == Mapping::Driving;
            const bool dialogue = hints.dialogueChoice(h, driving);
            const bool sameRow = mode == mode_ && now < old.until &&
                std::abs(h.x-old.x)*hints.width <= h.diameter*hints.height*.5f &&
                std::abs(h.y-old.y) <= h.diameter*.5f;
            if (!(focused && dialogue)) {
                if (!sameRow) continue;
                const auto otherMenu = [&](const auto& row) {
                    return !row.floating && row.x >= .82f && row.button != Button::L2 &&
                           row.button != Button::Square && row.button != Button::Circle &&
                           !hints.interactionAboveChoice(row,h);
                };
                if (!dialogue && std::any_of(hints.items.begin(),hints.items.begin()+hints.count,otherMenu)) continue;
            }
            // The vehicle pair can outlive focus. Stop renewing it on release
            // so a subsequent two-action menu cannot inherit the conversation.
            const bool renew = dialogue && (!driving || focused);
            next[slot] = {h.x, h.y, renew ? now + std::chrono::milliseconds(driving ? 500 : 180) : old.until};
            choices |= 1u << i;
        }
        rows_ = next;
        mode_ = mode;
        return choices;
    }
};

} // namespace veyra::ui
