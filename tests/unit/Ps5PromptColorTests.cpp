#include "veyra/engine/Ps5PromptRecognizer.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>

using namespace veyra::engine::ps5prompts;

namespace {
using Rgb = std::array<uint8_t, 3>;
constexpr int width = 160, height = 96, center = 48;
enum class Location { World, UpperWorld, Tutorial };
enum class Text { None, Left, Right };

bool detectsPrompt(Rgb paper, Rgb ink, Text label, Location location) {
    const bool tutorial = location == Location::Tutorial;
    std::vector<uint8_t> rgba(width * height * 4, 255), gray(width * height);
    for (int y = 0; y < height; ++y) for (int x = 0; x < width; ++x) {
        const int dx = x - center, dy = y - center;
        const int r2 = dx*dx + dy*dy;
        Rgb color{65,48,34};
        if (r2 <= 21*21) color = {15,15,15};
        if (r2 <= 19*19) color = paper;
        const bool outer = dy >= -12 && dy <= 10 && std::abs(dx) <= (dy+12)*.58;
        const bool inner = dy >= -6 && dy <= 6 && std::abs(dx) <= (dy+6)*.58;
        const bool cross = std::max(std::abs(dx),std::abs(dy)) <= 10 &&
                           std::abs(std::abs(dx)-std::abs(dy)) <= 2;
        if (tutorial ? cross : (outer && !inner)) color = ink;
        const bool beside = (label == Text::Right && x > 75 && x < 112) ||
                            (label == Text::Left && x < 23);
        if (beside && x%9 < 4 && std::abs(dy) < 13)
            color = {245,245,245};
        const int i = y*width+x;
        std::copy(color.begin(), color.end(), rgba.data()+4*i);
        gray[i] = (77*color[0] + 150*color[1] + 29*color[2]) >> 8;
    }
    const Rect rect{tutorial ? 100 : 1000, location == Location::World ? 852 : 80, width,height};
    const auto plan = ScanScheduler{}.next(ScanScheduler::Time{},2560,1440,{});
    const auto area = tutorial ? plan.tutorial : plan.world;
    if (rect.x < area.x || rect.y < area.y || rect.x+width > area.x+area.width ||
        rect.y+height > area.y+area.height) return false;
    const GrayRegion sample{gray.data(),width,rect,rgba.data(),4*width};
    Recognizer recognizer;
    const auto hints = recognizer.update({}, tutorial ? GrayRegion{} : sample, 2560,1440,
                                         tutorial ? sample : GrayRegion{});
    return std::any_of(hints.items.begin(), hints.items.begin()+hints.count, [&](const Hint& h) {
        return h.floating == !tutorial && h.button == (tutorial ? Button::Cross : Button::Triangle) &&
               std::hypot(h.x*2560-rect.x-center, h.y*1440-rect.y-center) < 6;
    });
}
}

int main() {
    constexpr Rgb tintedPaper{209,191,170}, tintedInk{74,56,35};
    struct Case { const char* name; Rgb paper, ink; Text label; bool expected; Location location = Location::World; };
    for (const auto& test : {
             Case{"neutral", {242,242,242}, {14,14,14}, Text::None, true},
             Case{"translucent over warm background", tintedPaper, tintedInk, Text::Right, true},
             Case{"tinted disk without action label", tintedPaper, tintedInk, Text::None, false},
             Case{"saturated cyan marker with label", {54,174,187}, {14,14,14}, Text::Right, false},
             Case{"action below compass", {242,242,242}, {14,14,14}, Text::Right, true, Location::UpperWorld},
             Case{"bare compass symbol", {242,242,242}, {14,14,14}, Text::None, false, Location::UpperWorld},
             Case{"tutorial ending with button", {242,242,242}, {14,14,14}, Text::Left, true, Location::Tutorial},
             Case{"isolated disk on panel", {242,242,242}, {14,14,14}, Text::None, false, Location::Tutorial}}) {
        if (detectsPrompt(test.paper, test.ink, test.label, test.location) != test.expected) {
            std::cerr << test.name << '\n';
            return 1;
        }
    }
    return 0;
}
