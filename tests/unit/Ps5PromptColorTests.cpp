#include "veyra/engine/Ps5PromptRecognizer.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>

using namespace veyra::engine::ps5prompts;

namespace {
using Rgb = std::array<uint8_t, 3>;
constexpr int width = 160, height = 96, center = 48;

bool detectsTriangle(Rgb paper, Rgb ink, bool label) {
    std::vector<uint8_t> rgba(width * height * 4, 255), gray(width * height);
    for (int y = 0; y < height; ++y) for (int x = 0; x < width; ++x) {
        const int dx = x - center, dy = y - center;
        const int r2 = dx*dx + dy*dy;
        Rgb color{65,48,34};
        if (r2 <= 21*21) color = {15,15,15};
        if (r2 <= 19*19) color = paper;
        const bool outer = dy >= -12 && dy <= 10 && std::abs(dx) <= (dy+12)*.58;
        const bool inner = dy >= -6 && dy <= 6 && std::abs(dx) <= (dy+6)*.58;
        if (outer && !inner) color = ink;
        if (label && x > 75 && x < 112 && x%9 < 4 && std::abs(dy) < 13)
            color = {245,245,245};
        const int i = y*width+x;
        std::copy(color.begin(), color.end(), rgba.data()+4*i);
        gray[i] = (77*color[0] + 150*color[1] + 29*color[2]) >> 8;
    }
    const Rect rect{1140,852,width,height};
    Recognizer recognizer;
    const auto hints = recognizer.update({}, {gray.data(),width,rect,rgba.data(),4*width}, 2560,1440);
    return std::any_of(hints.items.begin(), hints.items.begin()+hints.count, [&](const Hint& h) {
        return h.floating && h.button == Button::Triangle &&
               std::hypot(h.x*2560-rect.x-center, h.y*1440-rect.y-center) < 6;
    });
}
}

int main() {
    constexpr Rgb tintedPaper{209,191,170}, tintedInk{74,56,35};
    struct Case { const char* name; Rgb paper, ink; bool label, expected; };
    for (const auto& test : {
             Case{"neutral", {242,242,242}, {14,14,14}, false, true},
             Case{"translucent over warm background", tintedPaper, tintedInk, true, true},
             Case{"tinted disk without action label", tintedPaper, tintedInk, false, false},
             Case{"saturated cyan marker with label", {54,174,187}, {14,14,14}, true, false}}) {
        if (detectsTriangle(test.paper, test.ink, test.label) != test.expected) {
            std::cerr << test.name << '\n';
            return 1;
        }
    }
    return 0;
}
