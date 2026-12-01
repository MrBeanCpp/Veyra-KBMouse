// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "veyra/engine/Ps5PromptRecognizer.h"
#include <algorithm>
#include <cmath>

namespace veyra::engine::vehiclecard {

// Video coordinates, including room above the optional navigation banner.
inline ps5prompts::Rect region(int width, int height) {
    const int left = width * 3 / 100;
    return {left, height * 65 / 100, width * 14 / 100, height / 5};
}

// The low-fuel pump flashes red. Its gauge has only a short arc at the top.
inline bool hasLowFuelColors(ps5prompts::GrayRegion image, int engine, int fuel, int y,
                             int side, int rim, int ring) {
    if (!image.color) return false;
    const auto pixel = [&](int x, int row) {
        return image.color + std::size_t(row) * image.colorPitch + x * 4;
    };
    const int red = image.bgra ? 2 : 0, blue = 2 - red;
    const auto redness = [&](int x, int row) {
        const auto* c = pixel(x, row);
        return c[red] - std::max(c[1], c[blue]);
    };
    const auto* motor = pixel(engine, y);
    return motor[1] - std::max(motor[red], motor[blue]) >= 24 &&
           redness(fuel-side, y+side) >= 32 && redness(fuel+side, y-rim) < 20 &&
           redness(fuel+side, y-ring) >= 32;
}

inline bool matches(ps5prompts::GrayRegion image, int frameHeight) {
    const double scale = frameHeight / 1440.;
    const auto px = [scale](int v) { return int(std::lround(v * scale)); };
    if (!image.pixels || frameHeight < 360) return false;
    // Offsets in the 1440p HUD: contrast within each glyph survives the change
    // from illuminated green to the much dimmer engine-off face.
    const int rim = px(14), diagonal = px(10), gap = px(51), side = px(4);
    const int ring = px(20), ringTolerance = std::max(1, px(2));
    const int outside = ring + 2 * ringTolerance + 1;
    const int leftBand = px(46), rightBand = px(95), above = px(33);
    const int step = std::max(1, px(2));
    const int fieldTolerance = frameHeight < 720 ? 20 : 10; // The scaled rim bleeds into its well.
    for (int y = above; y < image.rect.height - rim; y += step) {
        const auto* row = image.pixels + y * image.stride;
        const auto* top = row - rim * image.stride;
        const auto* bottom = row + rim * image.stride;
        const auto* lower = row + side * image.stride;
        const auto* upper = row - side * image.stride;
        const auto* header = row - above * image.stride;
        for (int x = leftBand; x < image.rect.width - rightBand; x += step) {
            const int engine = row[x], fuel = x + gap;
            if (engine < top[x]+18 || engine < bottom[x]+18 || engine < row[x-rim]+18 ||
                engine < row[x+rim]+18 || std::abs(engine-lower[x]) > 22) continue;
            const int pump = lower[fuel-side];
            if (pump < upper[fuel-side]+15 ||
                pump < top[fuel]+18 || pump < bottom[fuel]+18 ||
                pump < row[fuel-rim]+18 || pump < row[fuel+rim]+18) continue;
            // The two circular wells have the same flat field all around the
            // markings. This rejects paired highlights on roadside scenery.
            const int field = top[x];
            const auto flatWell = [&](int center) {
                const auto* arc = row + center - diagonal*image.stride;
                const auto* base = row + center + diagonal*image.stride;
                for (int value : {int(top[center]), int(bottom[center]), int(row[center-rim]), int(row[center+rim]),
                                  int(arc[-diagonal]), int(arc[diagonal]), int(base[-diagonal]), int(base[diagonal])}) {
                    if (std::abs(value-field) > fieldTolerance) return false;
                }
                return true;
            };
            if (!flatWell(x) || !flatWell(fuel)) continue;
            // A logo can brighten a header sample. Check a neighbouring point
            // on the same side of each badge before ruling out the panel seam.
            const int a = x-leftBand, b = x+rightBand;
            if (std::abs(row[a]-row[b]) > 24 || std::abs(row[a]-top[a]) > 12 ||
                std::abs(row[b]-bottom[b]) > 12) continue;
            const bool sameIntensity = std::abs(engine-pump) <= 22;
            if (sameIntensity && std::max(row[a]-header[a], row[a+rim]-header[a+rim]) >= 6 &&
                std::max(row[b]-header[b], row[b-rim]-header[b-rim]) >= 6)
                return true;
            // At night the header and footer can blend together. The illuminated
            // gauges still have a thin arc on the outside of each dark well.
            if (y < outside || y + outside >= image.rect.height) continue;
            const auto hasRing = [&](int center) {
                const auto* p = row + center;
                int hits = 0;
                for (const int direction : {-image.stride, image.stride, -1, 1}) {
                    const int minimum = std::max(field + 24, p[direction * outside] + 15);
                    for (int r = ring-ringTolerance; r <= ring+ringTolerance; ++r) {
                        if (p[direction*r] >= minimum) {
                            ++hits;
                            break;
                        }
                    }
                }
                return hits >= 2;
            };
            if (!hasRing(x)) continue;
            if ((sameIntensity && hasRing(fuel)) || hasLowFuelColors(image, x, fuel, y, side, rim, ring))
                return true;
        }
    }
    return false;
}

} // namespace veyra::engine::vehiclecard
