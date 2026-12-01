// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "veyra/engine/Ps5PromptRecognizer.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

namespace veyra::engine::vehiclecard {

// Video coordinates, including room above the optional navigation banner.
inline ps5prompts::Rect region(int width, int height) {
    return {width * 3 / 100, height * 65 / 100, width * 14 / 100, height / 5};
}

namespace detail {

struct Point { int x, y; };
using Probes = std::array<Point, 8>;
using Offsets = std::array<int, 8>;

// Coordinates relative to each badge centre in the 1440p HUD. Sample the
// engine block and its top cap, and the pump body below its hollow display.
constexpr Probes engineInk{{{0,0}, {-4,0}, {4,0}, {-2,4}, {3,4}, {0,-3}, {0,-7}, {0,2}}};
constexpr Probes engineWell{{{-12,0}, {13,0}, {0,12}, {0,-12}, {-7,-6}, {7,-6}, {-8,6}, {9,7}}};
constexpr Probes pumpInk{{{-4,1}, {1,1}, {-5,4}, {0,4}, {-4,6}, {1,6}, {-4,-6}, {0,-6}}};
constexpr Probes pumpWell{{{-12,0}, {12,0}, {0,12}, {0,-12}, {-3,-3}, {0,-3}, {-10,7}, {8,6}}};

inline Offsets scaled(const Probes& probes, double scale, int stride) {
    Offsets offsets;
    for (std::size_t i = 0; i < probes.size(); ++i)
        offsets[i] = int(std::lround(probes[i].y * scale)) * stride + int(std::lround(probes[i].x * scale));
    return offsets;
}

inline bool matchesGlyph(const uint8_t* p, const Offsets& ink, const Offsets& well) {
    int inkSum = 0, wellSum = 0;
    for (std::size_t i = 0; i < ink.size(); ++i) {
        inkSum += p[ink[i]];
        wellSum += p[well[i]];
    }
    // Normalise each pictogram independently; a dim engine and a flashing
    // pump need not share a colour or brightness. Allow antialiased edges.
    if (inkSum - wellSum < 8 * 12) return false;
    const int midpoint = (inkSum + wellSum) / 16;
    int inkHits = 0, wellHits = 0;
    for (std::size_t i = 0; i < ink.size(); ++i) {
        inkHits += p[ink[i]] > midpoint;
        wellHits += p[well[i]] < midpoint;
    }
    return inkHits >= 6 && wellHits >= 7;
}

} // namespace detail

inline bool matches(ps5prompts::GrayRegion image, int frameHeight) {
    if (!image.pixels || frameHeight < 360 || image.stride < image.rect.width) return false;
    for (const double hudScale : {1.0, 0.90, 1.10}) {
        const double scale = hudScale * frameHeight / 1440.;
        const auto px = [scale](int v) { return int(std::lround(v * scale)); };
        const int gap = px(51), rim = px(13), margin = px(34), step = std::max(1, px(2));
        const int vertical = rim * image.stride, face = px(4) * image.stride;
        const int diagonal = px(10);
        const int shoulder = px(9), shaft = px(2) * image.stride;
        const int titleTop = px(85), titleBottom = px(39), titleHalfWidth = px(79), textStep = std::max(1, px(3));
        const int upLeft = -diagonal * image.stride - diagonal, upRight = upLeft + 2 * diagonal;
        const detail::Offsets wellRim{-vertical, vertical, -rim, rim, upLeft, upRight, -upLeft, -upRight};
        const int fieldTolerance = frameHeight < 720 ? 20 : 12;
        const auto engineInk = detail::scaled(detail::engineInk, scale, image.stride);
        const auto engineWell = detail::scaled(detail::engineWell, scale, image.stride);
        const auto pumpInk = detail::scaled(detail::pumpInk, scale, image.stride);
        const auto pumpWell = detail::scaled(detail::pumpWell, scale, image.stride);
        const int xMargin = std::max(margin, titleHalfWidth - gap / 2);
        for (int y = titleTop; y < image.rect.height - rim; y += step) {
            const auto* row = image.pixels + y * image.stride;
            for (int x = xMargin; x < image.rect.width - gap - xMargin; x += step) {
                const auto* engine = row + x;
                if (engine[0] < engine[-vertical] + 12 || engine[0] < engine[rim] + 12 ||
                    engine[0] < engine[vertical] + 12) continue;
                // The engine shaft spans both sides of its block. The pump,
                // although also bright in the middle, is narrower at this height.
                const auto* shaftRow = engine + shaft;
                const int edge = engine[-vertical] + std::max(8, (engine[0] - engine[-vertical]) / 3);
                if (std::max(shaftRow[-shoulder], shaftRow[1 - shoulder]) < edge ||
                    std::max(shaftRow[shoulder], shaftRow[shoulder - 1]) < edge) continue;
                const auto* pump = engine + gap;
                if (pump[face] < pump[-face] + 9 || pump[face] < pump[vertical] + 12) continue;
                // Both wells sit on a continuous footer, including when the title fades.
                const auto* left = engine - margin;
                const auto* right = pump + margin;
                if (std::abs(left[0] - right[0]) > 24 || std::abs(left[0] - left[vertical]) > 15 ||
                    std::abs(right[0] - right[-vertical]) > 15) continue;
                const int field = engine[-vertical];
                const auto flatWell = [&](const uint8_t* center) {
                    return std::all_of(wellRim.begin(), wellRim.end(), [&](int offset) {
                        return std::abs(center[offset] - field) <= fieldTolerance;
                    });
                };
                if (!flatWell(engine) || !flatWell(pump)) continue;
                if (!detail::matchesGlyph(engine, engineInk, engineWell) ||
                    !detail::matchesGlyph(pump, pumpInk, pumpWell)) continue;
                // Warning gauges can linger without a card. Look for several light
                // strokes in the title above them; the actual script/name is immaterial.
                for (int dy = titleBottom; dy <= titleTop; dy += textStep) {
                    const auto* title = engine + gap / 2 - dy * image.stride;
                    int strokes = 0;
                    for (int dx = -titleHalfWidth; dx + textStep <= titleHalfWidth; dx += textStep) {
                        if (title[dx + textStep] - title[dx] >= 36 && ++strokes >= 4) return true;
                    }
                }
            }
        }
    }
    return false;
}

} // namespace veyra::engine::vehiclecard
