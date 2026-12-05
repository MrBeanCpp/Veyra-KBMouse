#include "veyra/engine/Ps5PromptRecognizer.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>

using namespace veyra::engine::ps5prompts;

namespace {
using Rgb = std::array<uint8_t, 3>;
constexpr int width = 160, height = 96, center = 48;
enum class Location { World, UpperWorld, Tutorial, LeftWorld };
enum class Panel { Closed, Open, None };
enum class Text { None, Left, Right };

// Flat top and rounded lower corners of the L1 shoulder prompt.
Rgb shoulderPixel(int x, int y, Rgb paper, Rgb ink, Rgb background) {
    const int cornerX = std::max(0, std::abs(x)-8);
    const int cornerY = std::max(0, y-4);
    if (std::abs(x)>20 || y < -16 || cornerX*cornerX+cornerY*cornerY>12*12)
        return background;
    if (std::abs(x)>18 || y < -14 || cornerX*cornerX+cornerY*cornerY>10*10)
        return {15,15,15};
    const bool letter = x>=-9 && x<=2 && y>=-9 && y<=9 && (x<=-5 || y>=6);
    const bool digit = y>=-9 && y<=9 &&
        ((x>=5 && x<=9) || (y<=-2 && x>=1 && x<5 && x+y>=-5));
    return letter || digit ? ink : paper;
}

bool detectsPrompt(Rgb paper, Rgb ink, Text label, Location location, Panel panel, Button action = Button::Triangle) {
    const bool tutorial = location == Location::Tutorial;
    const bool leftWorld = location == Location::LeftWorld;
    std::vector<uint8_t> rgba(width * height * 4, 255), gray(width * height);
    for (int y = 0; y < height; ++y) for (int x = 0; x < width; ++x) {
        const int dx = x - center, dy = y - center;
        const int r2 = dx*dx + dy*dy;
        Rgb color{65,48,34};
        if (tutorial && panel != Panel::None) {
            constexpr int left = 5, right = 147, top = 8, bottom = 88;
            if (x >= left && (x <= right || panel == Panel::Open) && y >= top && y <= bottom) {
                color = {18,19,24};
                if (y == top || y == bottom || x == left || (panel == Panel::Closed && x == right))
                    color = {44,45,48};
            }
        }
        if (r2 <= 21*21) color = {15,15,15};
        if (r2 <= 19*19) color = paper;
        const bool outer = dy >= -12 && dy <= 10 && std::abs(dx) <= (dy+12)*.58;
        const bool inner = dy >= -6 && dy <= 6 && std::abs(dx) <= (dy+6)*.58;
        const bool cross = std::max(std::abs(dx),std::abs(dy)) <= 10 &&
                           std::abs(std::abs(dx)-std::abs(dy)) <= 2;
        const bool ring = r2 >= 9*9 && r2 <= 13*13;
        const bool printed = action == Button::Circle ? ring : (outer && !inner);
        if (tutorial ? cross : printed) color = ink;
        if (action == Button::L1)
            color = shoulderPixel(dx,dy,paper,ink,{65,48,34});
        const bool beside = (label == Text::Right && x > 75 && x < 112) ||
                            (label == Text::Left && x > 10 && x < 23);
        if (beside && x%9 < 4 && std::abs(dy) < 13)
            color = {245,245,245};
        if (leftWorld && (dx-51)*(dx-51)+dy*dy <= 19*19) {
            color = {48,48,48};
            for (int dot : {-11,0,11})
                if ((dx-51)*(dx-51)+(dy-dot)*(dy-dot) <= 3*3) color = {242,242,242};
        }
        const int i = y*width+x;
        std::copy(color.begin(), color.end(), rgba.data()+4*i);
        gray[i] = (77*color[0] + 150*color[1] + 29*color[2]) >> 8;
    }
    const Rect rect{tutorial ? 100 : leftWorld ? 480 : 1000,
                    leftWorld ? 560 : location == Location::World ? 852 : 80,width,height};
    const auto plan = ScanScheduler{}.next(ScanScheduler::Time{},2560,1440,{});
    const auto area = tutorial ? plan.tutorial : plan.world;
    if (rect.x < area.x || rect.y < area.y || rect.x+width > area.x+area.width ||
        rect.y+height > area.y+area.height) return false;
    const GrayRegion sample{gray.data(),width,rect,rgba.data(),4*width};
    Recognizer recognizer;
    const auto hints = recognizer.update({}, tutorial ? GrayRegion{} : sample, 2560,1440,
                                         tutorial || leftWorld ? sample : GrayRegion{});
    return std::any_of(hints.items.begin(), hints.items.begin()+hints.count, [&](const Hint& h) {
        return h.floating == !tutorial && h.button == (tutorial ? Button::Cross : action) &&
               std::hypot(h.x*2560-rect.x-center, h.y*1440-rect.y-center) < 6;
    });
}

// Two runs of band 1 merge on the next row. Band 2 only touches
// diagonally and stays separate. The long run crosses an eight-byte boundary.
bool componentsPreserveBandsAndOrder() {
    constexpr int w = 24, h = 4, pitch = w + 2;
    std::array<uint8_t,(h+2)*pitch> mask{};
    const std::array<const char*,h> rows{"100000011110000000020000","111111111110000000002000",
                                         "010000000010000000002000","000000000000000000000000"};
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) mask[(y+1)*pitch+x+1] = rows[y][x]-'0';
    detail::PromptComponents scanner;
    const auto &blobs = scanner.collect(mask.data(),w,h,pitch);
    std::vector<std::array<int,6>> actual;
    for (int id = 0; id < int(blobs.size()); ++id) {
        const auto &b = blobs[id];
        if (b.parent == id) actual.push_back({b.left,b.right,b.top,b.bottom,b.area,b.band});
    }
    return actual == std::vector<std::array<int,6>>{{1,11,1,3,18,1},{20,20,1,1,1,2},{21,21,2,3,2,2}};
}

bool centerProbeFollowsWideSurvey(Hints previous) {
    using namespace std::chrono_literals;
    ScanScheduler scans;
    const ScanScheduler::Time start{};
    const auto wide = scans.next(start,2560,1440,previous).world;
    if (scans.next(start+33ms,2560,1440,previous).world.width) return false;
    const auto center = scans.next(start+66ms,2560,1440,previous).world;
    return center.x > wide.x && center.x < 1174 && center.x+center.width > 1207 &&
           center.y < 760 && center.y+center.height > 822 &&
           center.width < wide.width/2 && center.height < wide.height/2 &&
           !scans.next(start+99ms,2560,1440,previous).world.width &&
           scans.next(start+133ms,2560,1440,previous).world.width == wide.width;
}
}

int main() {
    constexpr Rgb tintedPaper{209,191,170}, tintedInk{74,56,35};
    struct Case { const char* name; Rgb paper, ink; Text label; bool expected; Location location = Location::World; Panel panel = Panel::Closed; };
    for (const auto& test : {
             Case{"neutral", {242,242,242}, {14,14,14}, Text::None, true},
             Case{"translucent over warm background", tintedPaper, tintedInk, Text::Right, true},
             Case{"tinted disk without action label", tintedPaper, tintedInk, Text::None, false},
             Case{"saturated cyan marker with label", {54,174,187}, {14,14,14}, Text::Right, false},
             Case{"action below compass", {242,242,242}, {14,14,14}, Text::Right, true, Location::UpperWorld},
             Case{"bare compass symbol", {242,242,242}, {14,14,14}, Text::None, false, Location::UpperWorld},
             Case{"tutorial ending with button", {242,242,242}, {14,14,14}, Text::Left, true, Location::Tutorial},
             Case{"world selection inside tutorial search area", {242,242,242}, {14,14,14}, Text::Right, true, Location::LeftWorld},
             Case{"choice dots beside a colored marker", {54,174,187}, {14,14,14}, Text::Right, false, Location::LeftWorld},
             Case{"button and words on an unframed dark shelf", {242,242,242}, {14,14,14}, Text::Left, false, Location::Tutorial, Panel::None},
             Case{"missing right panel edge", {242,242,242}, {14,14,14}, Text::Left, false, Location::Tutorial, Panel::Open},
             Case{"isolated disk on panel", {242,242,242}, {14,14,14}, Text::None, false, Location::Tutorial}}) {
        if (detectsPrompt(test.paper, test.ink, test.label, test.location, test.panel) != test.expected) {
            std::cerr << test.name << '\n';
            return 1;
        }
    }
    if (!detectsPrompt({239,239,239},{198,198,198},Text::Right,Location::World,Panel::None) ||
        !detectsPrompt(tintedPaper,tintedInk,Text::Right,Location::World,Panel::None,Button::Circle) ||
        detectsPrompt(tintedPaper,tintedInk,Text::None,Location::World,Panel::None,Button::Circle)) {
        std::cerr << "faded triangle or translucent circle\\n";
        return 1;
    }
    constexpr Rgb shoulderPaper{215,206,177}, shoulderInk{63,59,45};
    if (!detectsPrompt(shoulderPaper,shoulderInk,Text::Right,Location::World,Panel::None,Button::L1) ||
        detectsPrompt(shoulderPaper,shoulderInk,Text::None,Location::World,Panel::None,Button::L1) ||
        detectsPrompt({60,160,200},{20,20,20},Text::Right,Location::World,Panel::None,Button::L1)) {
        std::cerr << "translucent L1 shoulder prompt\n";
        return 1;
    }
    if (!componentsPreserveBandsAndOrder()) {
        std::cerr << "component connectivity or first-seen order\n";
        return 1;
    }
    Hints fixed;
    fixed.items[fixed.count++] = {Button::Circle,.97f,.9f,.025f,false};
    if (!centerProbeFollowsWideSurvey({}) || !centerProbeFollowsWideSurvey(fixed)) {
        std::cerr << "center discovery cadence\n";
        return 1;
    }
    return 0;
}
