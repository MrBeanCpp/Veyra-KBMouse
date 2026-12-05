#include "veyra/engine/Ps5PromptRecognizer.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace veyra::engine::ps5prompts {
namespace {
struct Glyph {
    Button button;
    const char *levels;
};
constexpr Glyph glyphs[] = {
#include "Ps5PromptGlyphs.inc"
};
constexpr bool directions(Button b) { return b == Button::DpadVertical || b == Button::DpadHorizontal; }
// Fixed menus occupy the right side; inline tutorials occupy the left.
bool tutorialHint(const Hint& h) { return !h.floating && h.x < .5f; }

struct Box {
    int x, y, w, h;
}; // In the cropped region.
int at(GrayRegion r, int x, int y) { return r.pixels[y * r.stride + x]; }

bool roundAction(Button button) {
    return button == Button::Triangle || button == Button::Square ||
           button == Button::Cross || button == Button::Circle;
}

// The shop POI encloses its basket with turquoise arcs. Compare each arc to
// both sides of its rim so a button against a uniformly tinted wall still passes.
bool hasShopRing(GrayRegion image, int x, int y, int d) {
    if (!image.color) return false;
    int arcs = 0;
    for (const auto [dx,dy] : {std::pair{1,0}, {-1,0}, {0,1}, {0,-1}}) {
        const int endX = x + dx*d, endY = y + dy*d;
        if (endX < 0 || endX >= image.rect.width || endY < 0 || endY >= image.rect.height) continue;
        const auto chroma = [&](float distance) {
            const int r = std::lround(distance*d);
            const auto* rgb = image.color + (y+dy*r)*image.colorPitch + 4*(x+dx*r);
            return std::min(rgb[1],rgb[image.bgra ? 0 : 2]) - rgb[image.bgra ? 2 : 0];
        };
        const int peak = std::max({chroma(.65f),chroma(.73f),chroma(.80f),chroma(.88f)});
        arcs += peak > std::max({0,chroma(.58f),chroma(.98f)}) + 35;
    }
    return arcs >= 3;
}

// A round keyline has an outward brightness gradient in both axes at its
// diagonal extremities. A square letter can have an equally bright rim, but
// its horizontal and vertical strokes generally have just one such gradient.
bool curvedKeyline(GrayRegion image, int x, int y, int diameter) {
    const int first = std::lround(.297f * diameter), last = std::lround(.396f * diameter);
    int corners = 0;
    for (int sy : {-1, 1}) {
        for (int sx : {-1, 1}) {
            for (int k = first; k <= last; ++k) {
                const int px = x + sx * k, py = y + sy * k;
                const auto sample = [&](int dx, int dy) { return at(image, px+sx*dx, py+sy*dy); };
                const int normal = sample(-1,-1) - sample(1,1);
                const int tangent = sample(-1,1) - sample(1,-1);
                const int gx = normal + tangent + 2*(sample(-1,0) - sample(1,0));
                const int gy = normal - tangent + 2*(sample(0,-1) - sample(0,1));
                if (std::min(gx,gy) > 41 && std::min(gx,gy) > .46f*std::max(gx,gy)) {
                    ++corners;
                    break;
                }
            }
        }
    }
    return corners >= 3;
}

// The unprinted band around a face button is continuous. A silhouette can
// introduce two large brightness jumps (entering and leaving it). Text strokes
// and cog teeth produce repeated jumps even when their centers match a glyph.
bool hasButtonFace(GrayRegion image, int x, int y, int d) {
    constexpr float rays[][2] = {{1,0},{.9239f,.3827f},{.7071f,.7071f},{.3827f,.9239f}};
    const int margin = int(std::ceil(.56f*d));
    if (x < margin || y < margin || x+margin >= image.rect.width || y+margin >= image.rect.height)
        return false;
    int first = 0, previous = 0, peak = 0, variation = 0, largest = 0, second = 0, rim = 0;
    const auto arc = [&](int delta) {
        variation += delta;
        second = std::max(second, std::min(largest, delta));
        largest = std::max(largest, delta);
    };
    for (int i=0; i<16; ++i) {
        const auto& ray = rays[i%4];
        const float dx = (i&4 ? -ray[1] : ray[0]) * (i&8 ? -d : d);
        const float dy = (i&4 ? ray[0] : ray[1]) * (i&8 ? -d : d);
        const auto sample = [&](float r) {
            return at(image,x+int(std::lround(r*dx)),y+int(std::lround(r*dy)));
        };
        const int paper = std::max(sample(.38f),sample(.42f));
        const int edge = std::min({sample(.49f),sample(.525f),sample(.55f)});
        rim += paper-edge > 20;
        peak = std::max(peak,paper);
        if (i) arc(std::abs(paper-previous));
        else first = paper;
        previous = paper;
    }
    arc(std::abs(first-previous));
    return rim >= 9 && variation-largest-second < peak * (rim >= 14 ? 2.85f : 1.65f)
        && curvedKeyline(image, x, y, d) && !hasShopRing(image, x, y, d);
}

// The middle of a disabled Square or Circle stays isolated even if the outer
// disk merges with bright scenery. Measure the hole at native resolution:
// just inside its bounding corners a square still has paper, a circle has ink.
bool enclosedMenuAction(GrayRegion image, Box face, int cutoff, Button &button) {
    const int cx = face.x + face.w/2, cy = face.y + face.h/2;
    const int outer = std::lround(.39f * face.w), limit = face.w / 3;
    if (cx < outer || cy < outer || cx+outer >= image.rect.width || cy+outer >= image.rect.height)
        return false;
    const auto paper = [&](int dx, int dy) { return at(image,cx+dx,cy+dy) >= cutoff; };
    if (!paper(0,0) || paper(-outer,0) + paper(outer,0) + paper(0,-outer) + paper(0,outer) < 3)
        return false;
    const auto extent = [&](int dx, int dy) {
        int k = 0;
        while (k < limit && paper((k+1)*dx,(k+1)*dy)) ++k;
        return k;
    };
    const int left = extent(-1,0), right = extent(1,0), top = extent(0,-1), bottom = extent(0,1);
    const int width = left+right+1, height = top+bottom+1;
    if (std::min({left,right,top,bottom}) < 1 || std::max({left,right,top,bottom}) >= limit ||
        std::min(width,height) < face.w*.28f || std::max(width,height) > face.w*.55f ||
        std::abs(width-height) > std::max(2,face.w/10)) return false;
    int corners = 0;
    for (int dx : {-left,right})
        for (int dy : {-top,bottom})
            corners += paper(std::lround(dx*.92f),std::lround(dy*.92f));
    if (corners == 2) return false;
    button = corners > 2 ? Button::Square : Button::Circle;
    return true;
}

bool verifyRoundFace(GrayRegion image, Hint &hint, int w, int h, int smallDiameter = 0) {
    const int cx = std::lround(hint.x*w)-image.rect.x, cy = std::lround(hint.y*h)-image.rect.y;
    if (hasButtonFace(image,cx,cy,std::lround(hint.diameter*h))) return true;
    // At low resolution moving one pixel can put a rim sample outside the disk.
    if (!smallDiameter) return false;
    for (int dy : {0,-1,1})
        for (int dx : {0,-1,1}) {
            if (!hasButtonFace(image,cx+dx,cy+dy,smallDiameter)) continue;
            hint.x = float(image.rect.x+cx+dx)/w;
            hint.y = float(image.rect.y+cy+dy)/h;
            hint.diameter = float(smallDiameter)/h;
            return true;
        }
    return false;
}

// GTA shades the paper and ink together as an actor passes in front. A printed
// line still has lighter pixels on both sides, even across that exposure seam.
bool outlinedAction(GrayRegion image, Box box, Button &button) {
    const int d = (box.w + box.h) / 2, cx = box.x + box.w/2, cy = box.y + box.h/2;
    const int margin = (d*6+9)/10 + 2;
    if (std::abs(box.w-box.h) > d/8 || cx < margin || cy < margin ||
        cx+margin >= image.rect.width || cy+margin >= image.rect.height) return false;
    struct Point { float x, y; };
    static constexpr Point rim[]{{1,0},{.707f,.707f},{0,1},{-.707f,.707f},
                                  {-1,0},{-.707f,-.707f},{0,-1},{.707f,-.707f}};
    const auto read = [&](float x, float y) { return at(image, cx+std::lround(x), cy+std::lround(y)); };
    int border = 0;
    for (auto p : rim) {
        const auto radial = [&](float r) { return read(p.x*d*r,p.y*d*r); };
        border += radial(.41f) > std::min({radial(.49f),radial(.52f),radial(.55f)})+24;
    }
    if (border < 5) return false;
    static constexpr Point triangle[]{{0,-.30f},{.32f,.24f},{-.32f,.24f}};
    static constexpr Point square[]{{-.25f,-.25f},{.25f,-.25f},{.25f,.25f},{-.25f,.25f}};
    const auto printed = [&](const auto& corners, int shiftX, int shiftY) {
        for (unsigned i=0; i<std::size(corners); ++i) {
            const auto a=corners[i], b=corners[(i+1)%std::size(corners)];
            const float dx=b.x-a.x, dy=b.y-a.y, normal=d/std::hypot(dx,dy);
            const float nx=-dy*normal, ny=dx*normal;
            int votes=0;
            for (float t : {.28f,.50f,.72f}) {
                const float x=(a.x+t*dx)*d+shiftX, y=(a.y+t*dy)*d+shiftY;
                const int ink=std::min({read(x,y),read(x+.025f*nx,y+.025f*ny),read(x-.025f*nx,y-.025f*ny)});
                const int paper=std::min(read(x+.107f*nx,y+.107f*ny),read(x-.107f*nx,y-.107f*ny));
                votes += paper-ink >= 44;
            }
            if (votes<2) return false;
        }
        return true;
    };
    // Connected components use a two-pixel grid at 1440p. Cover its four
    // subpixel phases as well as the rounded center.
    for (Point offset : {Point{0,0}, {-1,-1}, {1,-1}, {-1,1}, {1,1}}) {
        const bool tri = printed(triangle,int(offset.x),int(offset.y));
        const bool sq = printed(square,int(offset.x),int(offset.y));
        if (tri && sq) return false;
        if (tri || sq) { button = tri ? Button::Triangle : Button::Square; return true; }
    }
    return false;
}

// Refine the coarse component using opposite edges of the native white face.
// Three cross-sections keep a single compression artifact from shifting the center.
float faceCenter(GrayRegion image, Box box, bool horizontal, int step) {
    const int base = horizontal ? box.x : box.y, length = horizontal ? box.w : box.h;
    const int limit = horizontal ? image.rect.width : image.rect.height;
    const int mid = horizontal ? box.y + box.h / 2 : box.x + box.w / 2;
    const int spread = std::max(1, length / 9);
    float centers[3];
    for (int i = 0; i < 3; ++i) {
        const int line = mid + (i - 1) * spread;
        const auto pixel = [&](int p) { return horizontal ? at(image, p, line) : at(image, line, p); };
        const auto edge = [&](int predicted, int sign) {
            int best = predicted, strength = 32;
            for (int k = std::max(1, predicted - step - 1); k <= std::min(limit - 1, predicted + step + 1); ++k) {
                const int contrast = sign * (pixel(k) - pixel(k - 1));
                if (contrast > strength) { strength = contrast; best = k; }
            }
            return best;
        };
        centers[i] = .5f * (edge(base, 1) + edge(base + length, -1));
    }
    std::sort(std::begin(centers), std::end(centers));
    return centers[1];
}

// A held bumper contracts inside its progress ring. Resolve the four paper
// edges at native resolution before sampling the faint R1/L1 ink.
Box bumperPlate(GrayRegion image, Box box, int step) {
    const int cx = box.x + box.w/2, cy = box.y + box.h/2;
    const auto edge = [&](int x, int y, int dx, int dy) {
        const auto read = [&](int k) { return at(image,x+k*dx,y+k*dy); };
        const int inner = read(step), outer = read(-step);
        if (inner-outer < 24) return 0;
        for (int k=1-step; k<=step; ++k)
            if (read(k) >= outer+(inner-outer)*2/3) return k;
        return 0;
    };
    const int left = edge(box.x,cy,1,0), right = edge(box.x+box.w-1,cy,-1,0);
    const int top = edge(cx,box.y,0,1), bottom = edge(cx,box.y+box.h-1,0,-1);
    return {box.x+left,box.y+top,box.w-left-right,box.h-top-bottom};
}

uint32_t faceColor(GrayRegion image, const Hint &hint, int w, int h, const Hint *prior) {
    if (directions(hint.button)) return hint.faceRgb;
    const int cx = std::lround(hint.x * w) - image.rect.x, cy = std::lround(hint.y * h) - image.rect.y;
    const float spacing = hint.diameter * h * .14f;
    struct Sample { int light; uint32_t rgb; };
    std::array<Sample, 25> samples;
    for (int i = 0; i < 25; ++i) {
        const int x = std::clamp(cx + int(std::lround((i % 5 - 2) * spacing)), 0, image.rect.width - 1);
        const int y = std::clamp(cy + int(std::lround((i / 5 - 2) * spacing)), 0, image.rect.height - 1);
        const int light = at(image, x, y);
        uint32_t rgb = light * 0x010101u;
        if (image.color) {
            const auto *v = image.color + y * image.colorPitch + x * 4;
            rgb = (uint32_t(v[image.bgra ? 2 : 0]) << 16) | (uint32_t(v[1]) << 8) | v[image.bgra ? 0 : 2];
        }
        samples[i] = {light, rgb};
    }
    // The upper quartile selects the face paint over the dark printed symbol.
    auto selected = samples.begin() + 18;
    std::nth_element(samples.begin(), selected, samples.end(), [](auto a, auto b) { return a.light < b.light; });
    int red = 0, green = 0, blue = 0, count = 0;
    for (auto [light, rgb] : samples) {
        if (std::abs(light - selected->light) > 3) continue;
        red += (rgb >> 16) & 255; green += (rgb >> 8) & 255; blue += rgb & 255;
        ++count;
    }
    red = (red + count/2) / count;
    green = (green + count/2) / count;
    blue = (blue + count/2) / count;
    if (prior && std::abs(red - int(prior->faceRgb >> 16)) <= 2 &&
        std::abs(green - int((prior->faceRgb >> 8) & 255)) <= 2 && std::abs(blue - int(prior->faceRgb & 255)) <= 2)
        return prior->faceRgb;
    return (red << 16) | (green << 8) | blue;
}

bool classify(GrayRegion image, Box box, bool pair, bool world, const Button *tracked, Button &button) {
    // Ignore corners outside the badge. Local normalization preserves gray ink at compressed edges.
    std::array<int, std::size(glyphs)> errors;
    errors.fill(4096);
    const int stride = image.stride;
    for (int shiftY : {0, -1, 1})
        for (int shiftX : {0, -1, 1}) {
            int ink[144], lo = 255, hi = 0;
            // Different sampling phases arise from scaling and subpixel camera motion.
            int xs[12], fx[12];
            for (int col = 0; col < 12; ++col) {
                const int u = (84 + (2 * col + 1) * 43) * box.w * 16 / 1200 - 8 + shiftX * 12;
                xs[col] = std::clamp(box.x + (u >> 4), 0, image.rect.width - 2);
                fx[col] = u & 15;
            }
            for (int row = 0; row < 12; ++row) {
                const int v = (84 + (2 * row + 1) * 43) * box.h * 16 / 1200 - 8 + shiftY * 12;
                const auto *line =
                    image.pixels + std::clamp(box.y + (v >> 4), 0, image.rect.height - 2) * stride;
                for (int col = 0; col < 12; ++col) {
                    const auto *pixel = line + xs[col];
                    const int f = fx[col], g = v & 15;
                    const int top = pixel[0] * (16 - f) + pixel[1] * f;
                    const int bottom = pixel[stride] * (16 - f) + pixel[stride + 1] * f;
                    const int value = (top * (16 - g) + bottom * g + 128) >> 8;
                    ink[row * 12 + col] = value;
                    lo = std::min(lo, value);
                    hi = std::max(hi, value);
                }
            }
            if (hi - lo < 32) continue;
            const int scale = 3840 / (hi - lo);
            int localInk[144], low[4]{255,255,255,255}, high[4]{};
            if (world) {
                for (int idx=0; idx<144; ++idx) {
                    const int dx=2*(idx%12)-11, dy=2*(idx/12)-11;
                    if (dx*dx+dy*dy>166) continue;
                    const int q=(dx>0)+2*(dy>0);
                    low[q]=std::min(low[q],ink[idx]);
                    high[q]=std::max(high[q],ink[idx]);
                }
            }
            // A foreground character can dim only part of the button. Each quadrant
            // must retain both face and ink before it may establish a local exposure.
            const bool shaded = world && *std::max_element(low,low+4)-lo+hi-*std::min_element(high,high+4)>36 &&
                high[0]-low[0]>32 && high[1]-low[1]>32 && high[2]-low[2]>32 && high[3]-low[3]>32;
            int localScale[4]{};
            if (shaded)
                for (int q=0;q<4;++q) localScale[q]=3840/(high[q]-low[q]);
            for (int idx=0;idx<144;++idx) {
                const int q=(idx%12>=6)+2*(idx/12>=6);
                if (shaded) localInk[idx]=((ink[idx]-low[q])*localScale[q]+128)>>8;
                ink[idx]=((ink[idx]-lo)*scale+128)>>8;
            }
            for (unsigned k = 0; k < std::size(glyphs); ++k) {
                const auto &glyph = glyphs[k];
                if (directions(glyph.button) != pair) continue;
                const bool bumper = glyph.button == Button::R1 || glyph.button == Button::L1;
                if (!pair && bumper != (box.h < box.w * .86f)) continue;
                int error = 0, localError = 16;
                for (int idx = 0; idx < 144; ++idx) {
                    const int dx = 2 * (idx % 12) - 11, dy = 2 * (idx / 12) - 11;
                    if (dx * dx + dy * dy > 166) continue;
                    const char c = glyph.levels[idx];
                    const int expected=c <= '9' ? c - '0' : c - 'a' + 10;
                    error += std::abs(ink[idx] - expected);
                    if (shaded) localError+=std::abs(localInk[idx]-expected);
                }
                if (shaded) error=std::min(error,localError);
                errors[k] = std::min(errors[k], error);
                // A familiar, near-exact fingerprint at the predicted location needs no second search.
                if (tracked && glyph.button == *tracked && error < 95) {
                    button = *tracked;
                    return true;
                }
            }
        }
    const auto best = std::min_element(errors.begin(), errors.end());
    button = glyphs[best - errors.begin()].button;
    const int score = *best;
    // The runner-up must be a different button, including with multiple L2 appearances.
    for (unsigned k = 0; k < std::size(glyphs); ++k)
        if (glyphs[k].button == button) errors[k] = 4096;
    return score <= (world ? 215 : 275) && *std::min_element(errors.begin(), errors.end()) - score >= 52;
}

Rect bounds(int x0, int y0, int x1, int y1, int w, int h) {
    x0 = std::clamp(x0, 0, w);
    y0 = std::clamp(y0, 0, h);
    x1 = std::clamp(x1, x0, w);
    y1 = std::clamp(y1, y0, h);
    return {x0, y0, x1 - x0, y1 - y0};
}
enum class LabelSide { Right, Left };
bool hasAdjacentLabel(GrayRegion image, Box box, LabelSide side = LabelSide::Right, bool allowBadge = false) {
    const int step = std::max(1, box.h / (allowBadge ? 16 : 12));
    const int from = side == LabelSide::Right ? box.x + box.w + step : box.x - step - 2*box.w;
    const int to = std::min(image.rect.width, from + (allowBadge ? 3 : 2)*box.w);
    unsigned edges = 0;
    for (int y = box.y + box.h/4; y < box.y + 3*box.h/4; y += step) {
        for (int x = std::max(0,from) + step; x < to; x += step) {
            if (at(image,x,y) > 170 && at(image,x,y) - at(image,x-step,y) > 85 && ++edges >= 5) return true;
        }
    }
    return false;
}

constexpr int brightWorldCutoff = 209;

// Sum and sum of squares over the common printed area of the three competing glyphs.
struct PrintedShape {
    Button button;
    std::array<int, 144> levels{};
    int sum{}, energy{};
};

constexpr auto printedShapes() {
    std::array<PrintedShape,3> shapes{{{Button::Triangle},{Button::Circle},{Button::Square}}};
    for (auto &shape : shapes) {
        for (const auto &glyph : glyphs) {
            if (glyph.button != shape.button) continue;
            for (int i=0; i<144; ++i) {
                const int x=2*(i%12)-11, y=2*(i/12)-11;
                if (x*x+y*y > 110) continue;
                const char c = glyph.levels[i];
                const int value = c<='9' ? c-'0' : c-'a'+10;
                shape.levels[i]=value;
                shape.sum+=value;
                shape.energy+=value*value;
            }
            break;
        }
    }
    return shapes;
}

// Match only the printed interior. The ink can fade towards the paper while
// the outer disk remains opaque, so use correlation independent of exposure.
bool fadedGlyph(GrayRegion image, int x, int y, int size, Button &button) {
    static constexpr auto shapes = printedShapes();
    std::array<float,3> scores{};
    for (int d : {size, size*9/10}) {
        std::array<int,12> offsets;
        for (int i=0; i<12; ++i)
            offsets[i]=std::lround((2*i-11)*d*(.43f/12));
        for (int dy : {0,-1,1,-2,2}) for (int dx : {0,-1,1,-2,2}) {
            int sum=0, energy=0, n=0;
            std::array<int,3> dot{};
            for (int j=0; j<12; ++j) for (int i=0; i<12; ++i) {
                const int u=2*i-11, v=2*j-11;
                if (u*u+v*v>110) continue;
                const int value=at(image,x+dx+offsets[i],y+dy+offsets[j]);
                sum+=value; energy+=value*value; ++n;
                for (unsigned s=0; s<shapes.size(); ++s) dot[s]+=value*shapes[s].levels[j*12+i];
            }
            const int variance=n*energy-sum*sum;
            if (variance<n*n*8*8) continue;
            for (unsigned s=0; s<shapes.size(); ++s) {
                const auto &shape=shapes[s];
                const float covariance=float(n*dot[s]-sum*shape.sum);
                const float denom=float(variance)*(n*shape.energy-shape.sum*shape.sum);
                if (covariance>0) scores[s]=std::max(scores[s],covariance*covariance/denom);
            }
        }
    }
    const int best=scores[1]>scores[0] ? 1 : 0;
    if (scores[best]<.84f*.84f || scores[best]-std::max(scores[1-best],scores[2])<.12f) return false;
    button=shapes[best].button;
    return true;
}

// Fit the disk before reading its ink. During a fade the white face, printed
// symbol and outer edge change contrast independently; a thresholded island
// can be several pixels smaller than the visible disk.
bool fadedAction(GrayRegion image, Box proposal, Box &face, Button &button) {
    const int d = (proposal.w + proposal.h)/2;
    const int cx = proposal.x + proposal.w/2, cy = proposal.y + proposal.h/2;
    const int limit = std::lround(.66f*d);
    if (std::abs(proposal.w-proposal.h) > d/5 || cx <= limit || cy <= limit ||
        cx+limit+1 >= image.rect.width || cy+limit+1 >= image.rect.height) return false;
    const auto edge = [&](int dx, int dy) {
        int best = 0, peak = 20;
        for (int r = std::lround(.37f*d); r <= limit; ++r) {
            const int grad = at(image,cx+(r-1)*dx,cy+(r-1)*dy) - at(image,cx+(r+1)*dx,cy+(r+1)*dy);
            if (grad > peak) { peak = grad; best = r; }
        }
        return best;
    };
    const int left=edge(-1,0), right=edge(1,0), top=edge(0,-1), bottom=edge(0,1);
    if (!left || !right || !top || !bottom || std::abs(left+right-top-bottom)>d/5+1) return false;
    const int x = cx+int(std::lround(.5f*(right-left))), y = cy+int(std::lround(.5f*(bottom-top)));
    const int size = (left+right+top+bottom+1)/2;
    if (!hasButtonFace(image,x,y,size)) return false;
    face = {x-size/2,y-size/2,size,size};

    return fadedGlyph(image,x,y,size,button);
}

bool matchesPromptColor(GrayRegion image, const Hint& hint, int w, int h) {
    if (!image.color || directions(hint.button)) return true;
    const int cx = std::lround(hint.x*w) - image.rect.x, cy = std::lround(hint.y*h) - image.rect.y;
    const float diameter = hint.diameter*h;
    const int outer = std::lround(.34f*diameter), inner = std::lround(.14f*diameter);
    if (cx < outer || cy < outer || cx+outer >= image.rect.width || cy+outer >= image.rect.height) return false;
    const auto pixel = [&](int x, int y) { return image.color + y*image.colorPitch + 4*x; };
    std::array<const uint8_t*,8> paper;
    unsigned count = 0, neutral = 0;
    for (auto [dx,dy] : {std::pair{outer,inner}, {inner,outer}})
        for (int sx : {-1,1}) for (int sy : {-1,1}) {
            const auto* p = pixel(cx+sx*dx,cy+sy*dy);
            paper[count++] = p;
            neutral += std::max({p[0],p[1],p[2]}) - std::min({p[0],p[1],p[2]}) <= 12;
        }
    if (neutral >= 3) return true;
    const bool bumper = worldFace(hint.button) == WorldFace::Bumper;
    if (!hint.floating || (!bumper && hint.button != Button::Triangle && hint.button != Button::Circle)) return false;

    // Translucent white paper and black ink pick up the same background tint.
    // Probe the lower stroke of a face button or the vertical stem of the L
    // on a bumper. The tinted fallback still requires a matching action label.
    // Keep these samples in sync with the display shader.
    int inkX = cx, inkY = cy, darkest = 256;
    for (float offset : {.16f,.20f,.24f,.28f,.32f}) {
        const int distance = std::lround(offset*diameter);
        const int x = bumper ? cx-distance : cx;
        const int y = bumper ? cy : cy+distance;
        const int level = at(image,x,y);
        if (level < darkest) {
            darkest = level;
            inkX = x;
            inkY = y;
        }
    }
    const auto* ink = pixel(inkX,inkY);
    unsigned matching = 0;
    for (const auto* p : paper) {
        const auto [low,high] = std::minmax({p[0]-ink[0],p[1]-ink[1],p[2]-ink[2]});
        matching += low >= 64 && 3*(high-low) <= low &&
                    4*std::min({p[0],p[1],p[2]}) >= 3*std::max({p[0],p[1],p[2]});
    }
    const int d = std::lround(diameter);
    return matching >= 3 && hasAdjacentLabel(image,{cx-d/2,cy-d/2,d,d},LabelSide::Right,true);
}

// A world selection row can carry a dark badge with three bright dots
// immediately after the button. Text strokes lack the two dark separators.
int choiceBadgeOffset(int unit) { return std::lround(unit*1.43f); }

bool hasChoiceDots(GrayRegion image, int x, int y, int unit) {
    const int spacing = std::max(2, int(std::lround(unit * .30f)));
    const int flank = std::max(2, int(std::lround(unit * .19f)));
    if (x < flank || y < spacing || x+flank >= image.rect.width || y+spacing >= image.rect.height)
        return false;
    const int gap = std::max(at(image,x,y-spacing/2), at(image,x,y+spacing/2));
    for (int dy : {0, -spacing, spacing}) {
        const int surround = std::max({gap, at(image,x-flank,y+dy), at(image,x+flank,y+dy)});
        if (at(image,x,y+dy) < surround+60) return false;
    }
    return true;
}

// The tutorial has a thin rectangular rim. Its translucent interior can be
// brighter on one side, and the world outside can be darker than the rim.
bool panelEdge(GrayRegion im, int x, int y, int dx, int dy, int across, int shade, int inside) {
    int line = 0, contrast = 0, darkInterior = 0;
    const int ax = dy ? across : 0, ay = dx ? across : 0;
    for (int k = 0; k < 7; ++k) {
        const int px = x + dx*k/6, py = y + dy*k/6;
        const int rim = at(im,px,py), a = at(im,px-ax,py-ay), b = at(im,px+ax,py+ay);
        if (std::abs(rim-shade) > 9) continue;
        ++line;
        contrast += std::max(std::abs(rim-a),std::abs(rim-b)) >= 8;
        darkInterior += (inside > 0 ? b : a) < 100;
    }
    return line >= 6 && contrast >= 4 && darkInterior >= 5;
}

bool onTutorialPanel(GrayRegion im, int x, int y, int d, int frameWidth, Rect &panel) {
    const int px = im.rect.x+x, py = im.rect.y+y, radius = d/2;
    if (panel.width && px-radius >= panel.x && px+radius < panel.x+panel.width &&
        py-radius >= panel.y && py+radius < panel.y+panel.height) return true;
    const int cross = std::max(2,d/10), reach = std::max(1,3*d/4);
    if (x-reach < cross || x+reach >= im.rect.width-cross || y-radius < cross ||
        y+radius >= im.rect.height-cross) return false;
    const auto edgeRows = [&](int direction) {
        std::array<int,4> rows{-1,-1,-1,-1};
        unsigned count = 0;
        for (int row = y+direction*radius; row >= cross && row < im.rect.height-cross &&
             std::abs(row-y) <= 12*d; row += direction) {
            const int shade = at(im,x,row);
            if (shade <= 90 && panelEdge(im,x-reach,row,2*reach,0,cross,shade,-direction)) {
                rows[count++] = row;
                if (count == rows.size()) break;
                row += direction*cross;
            }
        }
        return rows;
    };
    const auto topRows = edgeRows(-1);
    if (topRows.front() < 0) return false;
    const auto bottomRows = edgeRows(1);
    for (int top : topRows) {
        if (top < 0) break;
        const int shade = at(im,x,top);
        for (int bottom : bottomRows) {
            if (bottom < 0) break;
            if (std::abs(at(im,x,bottom)-shade) > 9) continue;
            // Find both upright sides and verify the horizontal rim all the
            // way between them. A dark shelf or a single rule has no such box.
            const auto side = [&](int dir) {
                for (int col = x+dir*radius; col >= cross && col < im.rect.width-cross; col += dir) {
                    if (std::abs(at(im,col,top)-shade) <= 9 && std::abs(at(im,col,bottom)-shade) <= 9 &&
                        panelEdge(im,col,top+cross,0,bottom-top-2*cross,cross,shade,-dir)) return col;
                }
                return -1;
            };
            const int left = side(-1);
            // Tutorial cards start at the left HUD margin, including with
            // a reduced safe area. A shelf elsewhere can also be rectangular.
            if (left < 0 || left+im.rect.x > frameWidth/12) continue;
            const int right = side(1);
            if (right-left < 2*d || !panelEdge(im,left+cross,top,right-left-2*cross,0,cross,shade,1) ||
                !panelEdge(im,left+cross,bottom,right-left-2*cross,0,cross,shade,-1)) continue;
            panel = {im.rect.x+left,im.rect.y+top,right-left+1,bottom-top+1};
            return true;
        }
    }
    return false;
}
bool samePosition(const Hint &a, const Hint &b) {
    const float tolerance = a.diameter * .52f;
    return std::abs(a.x - b.x) < tolerance && std::abs(a.y - b.y) < tolerance;
}

} // namespace

bool Hints::interactionAboveChoice(const Hint& action, const Hint& choice) const {
    if (action.floating || action.button != Button::Triangle || choice.diameter <= 0 ||
        std::abs(action.x-choice.x)*width > choice.diameter*height*.45f ||
        std::abs(action.diameter-choice.diameter) > choice.diameter*.25f) return false;
    const float gap = (choice.y-action.y)/choice.diameter;
    return choice.button == Button::Square ? gap > 1.4f && gap < 2.5f :
           choice.button == Button::Circle && gap > 2.8f && gap < 5.f;
}

bool Hints::dialogueChoice(const Hint &hint, bool driving) const {
    if (hint.floating || hint.x < .82f || hint.diameter <= 0 ||
        (hint.button != Button::Square && hint.button != Button::Circle))
        return false;
    const bool square = hint.button == Button::Square;
    // In a vehicle focus is D-pad Up. Its single highlighted arm need not
    // produce a recognized button below the two right-aligned choices.
    const bool vehicleColumn = driving && hint.x >= .90f && hint.y >= .74f;
    bool paired = false, otherAction = false;
    for (unsigned i = 0; i < count; ++i) {
        const auto &row = items[i];
        if (row.floating || std::abs(row.x - hint.x) > .012f || (row.button == hint.button && row.y == hint.y)) continue;
        const float gap = (row.y - hint.y) / hint.diameter;
        if (row.button == Button::L2 && (square ? gap > 3.4f && gap < 5.6f : gap > 1.6f && gap < 3.3f)) return true;
        if (!vehicleColumn || row.y < .70f) continue;
        const float diameter = .5f * (row.diameter + hint.diameter);
        const float spacing = square ? row.y - hint.y : hint.y - row.y;
        if (row.button == (square ? Button::Circle : Button::Square) && row.x >= .90f && row.y >= .74f &&
            spacing > 1.4f * diameter && spacing < 2.5f * diameter &&
            std::abs(row.x - hint.x) * width < diameter * height * .45f &&
            std::abs(row.diameter - hint.diameter) < diameter * .25f) {
            paired = true;
        } else if (!interactionAboveChoice(row,hint) &&
                   !(row.button == Button::DpadVertical && gap > (square ? 3.4f : 1.6f))) {
            otherAction = true;
        }
    }
    return paired && !otherAction;
}

bool Hints::hasDialogueChoices(bool driving) const {
    return std::any_of(items.begin(), items.begin() + count,
                       [&](const Hint &h) { return dialogueChoice(h, driving); });
}

bool Hints::sameFixedLabels(const Hints &other) const {
    unsigned a = 0, b = 0;
    for (;;) {
        while (a < count && items[a].floating) ++a;
        while (b < other.count && other.items[b].floating) ++b;
        if (a == count || b == other.count) return a == count && b == other.count;
        if (items[a++] != other.items[b++]) return false;
    }
}

Rect fixedRegion(int w, int h, const Hints &previous, bool tutorial) {
    if (tutorial && previous.tutorialPanel.width) {
        const auto &p = previous.tutorialPanel;
        for (unsigned i = 0; i < previous.count; ++i) {
            const auto &hint = previous.items[i];
            if (!tutorialHint(hint)) continue;
            const float x = hint.x*w, y = hint.y*h;
            if (x < p.x || x >= p.x+p.width || y < p.y || y >= p.y+p.height)
                return fixedRegion(w,h,{},true);
        }
        const int pad = std::max(4,h/70);
        return bounds(p.x-pad,p.y-pad,p.x+p.width+pad,p.y+p.height+pad,w,h);
    }
    int l = w, t = h, r = 0, b = 0;
    for (unsigned i = 0; i < previous.count; ++i) {
        const auto &hint = previous.items[i];
        if (hint.floating || tutorialHint(hint) != tutorial) continue;
        const int x = std::lround(hint.x * w), y = std::lround(hint.y * h);
        const int pad = std::max(12, int(hint.diameter * h * 1.65f));
        // A second action can appear one menu row above or below a held trigger.
        const int verticalPad = x > .94f*w ? std::max(pad + int(hint.diameter*h), int(std::ceil(.068f*h))) : pad;
        l = std::min(l, x - pad);
        t = std::min(t, y - verticalPad);
        r = std::max(r, x + pad);
        b = std::max(b, y + verticalPad);
    }
    if (l < r) return bounds(l, t, r, b, w, h);
    if (tutorial) return bounds(int(.013*w), int(.02*h), int(.30*w), int(.68*h), w, h);
    return bounds(int(.74 * w), int(.43 * h), w, h, w, h);
}

Rect worldRegion(int w, int h, const Hints &previous) {
    const int pad = std::max(24, h / 10);
    int l = w, t = h, r = 0, b = 0;
    for (unsigned i = 0; i < previous.count; ++i) {
        const auto &hint = previous.items[i];
        if (!hint.floating) continue;
        const int x = std::lround(hint.x * w), y = std::lround(hint.y * h);
        l = std::min(l, x - pad);
        t = std::min(t, y - pad);
        r = std::max(r, x + pad);
        b = std::max(b, y + pad);
    }
    if (l < r) return bounds(l, t, r, b, w, h);
    // Object prompts can rise into the compass band as the camera tilts.
    return bounds(int(.10 * w), 0, int(.94 * w), h, w, h);
}

ScanPlan ScanScheduler::next(Time now, int w, int h, const Hints &previous) {
    using namespace std::chrono_literals;
    const bool idleProbe = now >= nextIdle_;
    if (!previous.count && !idleProbe && now < nextDiscovery_) return {};
    const bool discover = now >= nextDiscovery_;
    if (discover) nextDiscovery_ = now + 120ms;
    if (discover || idleProbe) nextIdle_ = now + 55ms;
    bool menu = false, world = false, tutorial = false;
    for (unsigned i = 0; i < previous.count; ++i) {
        if (previous.items[i].floating)
            world = true;
        else if (tutorialHint(previous.items[i]))
            tutorial = true;
        else
            menu = true;
    }
    const auto &search = discover ? Hints{} : previous;
    auto objectArea = discover || world ? worldRegion(w,h,search) : Rect{};
    // Between wide surveys, look where a new crosshair interaction is most
    // likely. Once acquired, use the normal per-frame tracking region.
    if (!discover && !world && idleProbe)
        objectArea = bounds(int(.35*w),int(.35*h),int(.65*w),int(.72*h),w,h);
    if (discover && world) {
        const auto tracked = worldRegion(w,h,previous);
        objectArea = bounds(std::min(objectArea.x,tracked.x), std::min(objectArea.y,tracked.y),
            std::max(objectArea.x+objectArea.width,tracked.x+tracked.width),
            std::max(objectArea.y+objectArea.height,tracked.y+tracked.height), w,h);
    }
    const Rect tutorialArea = discover || tutorial ? fixedRegion(w,h,search,true) : Rect{};
    return {discover || menu || (!world && !tutorial) ? fixedRegion(w, h, search) : Rect{}, objectArea, tutorialArea};
}

void Recognizer::scan(GrayRegion image, bool world, int w, int h, Hints &result, int dimCutoff) {
    if (!image.pixels || image.rect.width < 8 || image.rect.height < 8) return;
    const bool brightWorld = world && dimCutoff == brightWorldCutoff;
    const int step = std::max(1, h / 700);
    const bool tutorial = !world && image.rect.x + image.rect.width < w/2;
    // A zero border allows four-neighbour walks without a bounds check for each pixel.
    const int nx = (image.rect.width - 1) / step + 1, ny = (image.rect.height - 1) / step + 1;
    const int pitch = nx + 2;
    mask_.assign(std::size_t(pitch) * (ny + 2), 0);
    for (int y = 0; y < ny; ++y) {
        auto *dst = mask_.data() + (y + 1) * pitch + 1;
        const auto *src = image.pixels + y * step * image.stride;
        const int first = !world && !tutorial && image.rect.y + y * step < h * .915f
                              ? std::clamp((int(w * .88f) - image.rect.x) / step, 0, nx)
                              : 0;
        // Separate face exposures in one component pass. A single low cutoff
        // would join a bright trigger plate to its darker progress ring.
        if (brightWorld && image.color) {
            const auto *rgb=image.color+y*step*image.colorPitch;
            for (int x=0; x<nx; ++x) {
                const int light=src[x*step];
                const auto *p=rgb+4*x*step;
                dst[x]=light>=brightWorldCutoff ? 1 : 2*(light>=155 &&
                    std::max({p[0],p[1],p[2]})-std::min({p[0],p[1],p[2]})<=32);
            }
        } else if (dimCutoff) {
            // Keep disabled gray faces separate from the map underneath without another scan.
            const int low = !world && dimCutoff == 112 ? 85 : dimCutoff;
            for (int x = first; x < nx; ++x) {
                const int light = src[x*step];
                dst[x] = light >= dimCutoff ? 1 : 2*(light >= low);
            }
        } else if (world) {
            for (int x = 0; x < nx; ++x) {
                const int light = src[x*step];
                dst[x] = (light >= 60) + (light >= 134);
            }
        } else {
            for (int x = first; x < nx; ++x) dst[x] = src[x*step] >= 156;
            if (!tutorial && image.rect.y + y*step >= .915f*h) {
                // The character-selector bumper is left of the normal menu column.
                const int left = std::clamp((int(.84f*w)-image.rect.x)/step,0,nx);
                const int right = std::clamp((int(.94f*w)-image.rect.x)/step,0,nx);
                for (int x = left; x < right; ++x)
                    if (!dst[x] && src[x*step] >= 65) dst[x] = 2;
            }
        }
    }
    const int unit = std::max(10, int(std::lround(h * .025)));
    const auto append = [&](Box box, bool pair, bool fromInterior = false) {
        Button button{};
        if (result.count >= result.items.size()) return;
        const int cx = box.x + box.w / 2, cy = box.y + box.h / 2;
        const float x = float(cx + image.rect.x) / w, y = float(cy + image.rect.y) / h;
        if (brightWorld && (pair || box.h < .62f*box.w || box.h > 1.20f*box.w)) return;
        if (dimCutoff && std::any_of(result.items.begin(), result.items.begin() + result.count,
                [&](const Hint& item) { return std::abs(item.x-x)*w < box.w*.45f &&
                                               std::abs(item.y-y)*h < box.h*.45f; })) return;
        const Button *tracked = nullptr;
        for (unsigned i = 0; i < previous_.count; ++i) {
            const auto &old = previous_.items[i];
            if (old.floating == world && std::abs(x - old.x) * w < box.w && std::abs(y - old.y) * h < box.h) {
                tracked = &old.button;
                break;
            }
        }
        bool fittedBumper = false;
        if (!pair && box.h < .93f*box.w && step > 1 &&
            box.x >= step && box.y >= step && box.x+box.w+step <= image.rect.width &&
            box.y+box.h+step <= image.rect.height) {
            const Box plate = bumperPlate(image,box,step);
            fittedBumper = classify(image,plate,false,world,tracked,button) &&
                           (button == Button::R1 || button == Button::L1);
            if (fittedBumper) box = plate;
        }
        bool fittedAction = false;
        if (fromInterior) {
            if (world) {
                if (!outlinedAction(image, box, button) || button != Button::Square) return;
            } else if (!enclosedMenuAction(image,box,dimCutoff,button)) return;
        } else if (!fittedBumper) {
            const bool known = classify(image,box,pair,world,tracked,button) ||
                               (world && !pair && outlinedAction(image,box,button));
            if (world && !pair && (!known || button==Button::Square)) {
                Box face;
                Button recovered;
                if (fadedAction(image,box,face,recovered)) {
                    fittedAction=true;
                    box=face;
                    button=recovered;
                }
            }
            if (!known && !fittedAction) return;
        }
        // Unsupported glyphs still compete while classifying similar buttons.
        if (world && worldFace(button) == WorldFace::Unsupported) return;
        if (brightWorld && button!=Button::Triangle && button!=Button::Circle && button!=Button::L1) return;
        if (world && y < .20f && !hasAdjacentLabel(image,box)) return;
        if (tutorial) {
            const bool shoulder = button == Button::L1 || button == Button::R1 ||
                                  button == Button::L2 || button == Button::R2;
            if ((!roundAction(button) && !shoulder) || !onTutorialPanel(image,cx,cy,box.w,w,result.tutorialPanel)) return;
            if (!hasAdjacentLabel(image,box) && !hasAdjacentLabel(image,box,LabelSide::Left)) return;
        }
        Hint hint{button, float(box.x+box.w/2+image.rect.x)/w, float(box.y+box.h/2+image.rect.y)/h,
                  float(std::max(box.w, box.h))/h, world};
        if (!fittedAction && !pair && !(fromInterior && !world)) {
            hint.x = (image.rect.x + faceCenter(image, box, true, step)) / w;
            hint.y = (image.rect.y + faceCenter(image, box, false, step)) / h;
        }
        if ((roundAction(button) || (world && button == Button::R3)) &&
            !verifyRoundFace(image,hint,w,h,fromInterior && !world && unit <= 24 ? unit : 0)) return;
        if (!matchesPromptColor(image,hint,w,h)) return;
        for (unsigned i = 0; i < result.count; ++i) {
            auto &existing = result.items[i];
            if (!samePosition(hint, existing)) continue;
            // A tracked object may enter the menu search strip during a camera pan.
            if (world && !existing.floating && !tutorialHint(existing) && ((tracked && *tracked == button) ||
                (y < .93f && x < .95f && hasAdjacentLabel(image,box)))) existing = hint;
            return;
        }
        result.items[result.count++] = hint;
    };
    std::array<Box, 64> tips{};
    unsigned tipCount = 0;
    const auto &blobs = components_.collect(mask_.data(),nx,ny,pitch);
    for (int id = 0; id < int(blobs.size()); ++id) {
        const auto &[l,r,t,b,area,parent,band] = blobs[id];
        if (parent != id) continue;
        Box box{(l - 1) * step, (t - 1) * step,
                std::min((r - l + 1) * step, image.rect.width - (l - 1) * step),
                std::min((b - t + 1) * step, image.rect.height - (t - 1) * step)};
        if (l == 1 || t == 1 || r == nx || b == ny || std::max(box.w, box.h) > unit * 1.8f) continue;
        // The middle dot can survive a fade or a split exposure before
        // the button paper forms a connected component. It proposes a
        // position only; the neighbouring button still has to classify.
        if (world && !dimCutoff && band == 2 && std::min(box.w,box.h) >= unit*.10f &&
            std::max(box.w,box.h) <= unit*.26f && std::abs(box.w-box.h) <= step+1) {
            const int x = box.x+box.w/2, y = box.y+box.h/2;
            if (hasChoiceDots(image,x,y,unit)) {
                // Measure from the middle sampled pixel. The dots sit
                // slightly below the optical center of the button.
                const int cx = x - step/2 - choiceBadgeOffset(unit);
                const int cy = y - step/2 - std::lround(unit*.025f);
                if (cx > unit && cy > unit && cx+unit < image.rect.width && cy+unit < image.rect.height)
                    append({cx-unit/2,cy-unit/2,unit,unit},false);
            }
        }
        if (!world && !dimCutoff && band==2 &&
            (box.w < unit*.73f || box.h < unit*.58f || box.h >= .90f*box.w)) continue;
        // The enclosed paper proposes a center. Check its glyph and the
        // surrounding disk before accepting it as a button.
        if (((world && !dimCutoff) || (!world && dimCutoff)) && band == 1 &&
            std::min(box.w,box.h) >= unit*.32f && std::max(box.w,box.h) <= unit*(world ? .52f : .60f) &&
            std::abs(box.w-box.h) <= 2*step && area*step*step >= box.w*box.h*(world ? .76f : .65f)) {
            const int d = std::lround(unit*1.08f);
            // Fixed rows sample at integer pixel centers. A half-pixel
            // rounding bias can put a small disabled badge on its keyline.
            const float offset = world ? 0.f : .5f;
            const int cx = std::lround(faceCenter(image,box,true,step) - offset);
            const int cy = std::lround(faceCenter(image,box,false,step) - offset);
            append({cx-d/2,cy-d/2,d,d}, false, true);
        }
        // Downscaling can join a hold ring and the button face into one island.
        if (box.w > unit * 1.33f && box.h > unit * 1.33f && std::abs(box.w - box.h) <= unit * .14f) {
            const int insetX = std::lround(box.w * .22f), insetY = std::lround(box.h * .22f);
            append({box.x + insetX, box.y + insetY, box.w - 2 * insetX, box.h - 2 * insetY}, false);
            continue;
        }
        if (std::max(box.w, box.h) > unit * 1.44f) continue;
        if (!world && std::min(box.w, box.h) >= unit * .17f && std::max(box.w, box.h) <= unit * .43f &&
            tipCount < tips.size()) {
            // A highlighted D-pad axis has two disconnected tips separated by a dark hub.
            for (unsigned i = 0; i < tipCount; ++i) {
                const auto &tip = tips[i];
                const int dx = std::abs(tip.x - box.x), dy = std::abs(tip.y - box.y);
                if (std::min(dx, dy) > step + 1 || std::max(dx, dy) < unit * .53f ||
                    std::max(dx, dy) > unit * .81f)
                    continue;
                const int x = std::min(tip.x, box.x), y = std::min(tip.y, box.y);
                const int bw = std::max(tip.x + tip.w, box.x + box.w) - x,
                          bh = std::max(tip.y + tip.h, box.y + box.h) - y;
                const int size = std::max(bw, bh), left = x + (bw - size) / 2, top = y + (bh - size) / 2;
                if (left < 0 || top < 0 || left + size >= image.rect.width ||
                    top + size >= image.rect.height)
                    continue;
                // Unlit arms still have a gray interior with black edging; page dots lack both arms.
                const int cx = left + size / 2, cy = top + size / 2, arm = size * 3 / 8,
                          edge = std::max(2, size / 5);
                int arms = 0;
                for (int sign : {-1, 1}) {
                    const bool vertical = bh > bw;
                    const int px = cx + (vertical ? sign * arm : 0), py = cy + (vertical ? 0 : sign * arm);
                    const int inside = at(image, px, py);
                    const int side = at(image, px + (vertical ? 0 : edge), py + (vertical ? edge : 0));
                    if (inside > side + 10 && inside < 150) ++arms;
                }
                if (arms == 2) append({left, top, size, size}, true);
            }
            tips[tipCount++] = box;
        }
        if (box.w < unit * .73f || box.h < unit * .58f || box.h > box.w * 1.16f || box.w > box.h * 1.43f)
            continue;
        const float fill = float(area * step * step) / (box.w * box.h);
        if (fill > .30f && fill < 1.01f) append(box, false);
    }
}

bool Recognizer::sampleFace(GrayRegion image, int x, int y, int diameter, Face &out) {
    const int margin = diameter / 2 + 1;
    if (!image.pixels || x < margin || y < margin || x + margin >= image.rect.width ||
        y + margin >= image.rect.height)
        return false;
    int low = 255, high = 0;
    for (int j = 0; j < 7; ++j)
        for (int i = 0; i < 7; ++i) {
            const int v = at(image, x + (i - 3) * diameter / 9, y + (j - 3) * diameter / 9);
            out[j * 7 + i] = static_cast<uint8_t>(v);
            // A progress ring darkens independently of the ink inside the badge.
            // Keep its outer diagonal samples from setting the exposure for the face.
            if ((i - 3) * (i - 3) + (j - 3) * (j - 3) <= 12) {
                low = std::min(low, v);
                high = std::max(high, v);
            }
        }
    if (high - low < 32) return false;
    // During a hold animation GTA fades the ink independently of the white button.
    const int scale = 65280 / (high - low);
    for (int j = 0; j < 7; ++j)
        for (int i = 0; i < 7; ++i) {
            auto &value = out[j * 7 + i];
            value = (i - 3) * (i - 3) + (j - 3) * (j - 3) <= 12
                        ? static_cast<uint8_t>(((value - low) * scale + 128) >> 8)
                        : 0;
        }
    return true;
}

bool Recognizer::follow(unsigned index, GrayRegion image, int w, int h, Hint &hint) const {
    const int oldX = std::lround(hint.x * w) - image.rect.x, oldY = std::lround(hint.y * h) - image.rect.y;
    const int d = std::max(8, int(std::lround(hint.diameter * h)));
    const int radius = hint.floating ? d : 1;
    const int stride = std::max(1, radius / 6);
    const auto &ref = reference_[index];
    constexpr int samples = 37;
    int best = 26 * samples, bx = 0, by = 0, bestDiameter = d;
    const auto test = [&](int x, int y, int diameter) {
        Face face;
        if (!sampleFace(image, x, y, diameter, face)) return;
        int error = 0;
        for (int k = 0; k < 49; ++k) {
            error += std::abs(int(face[k]) - ref[k]);
            if (error >= best) return;
        }
        best = error;
        bx = x;
        by = y;
        bestDiameter = diameter;
    };
    test(oldX, oldY, d);
    if (best > 8 * samples) {
        // The face contracts inside the progress ring as a held action completes.
        for (int percent : {82, 90, 110}) {
            for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx)
                    test(oldX + dx, oldY + dy, d * percent / 100);
        }
    }
    if (best > 8 * samples) {
        for (int dy = -radius; dy <= radius; dy += stride)
            for (int dx = -radius; dx <= radius; dx += stride)
                test(oldX + dx, oldY + dy, d);
        if (best < 26 * samples) {
            const int cx = bx, cy = by;
            for (int dy = -stride / 2; dy <= stride / 2; ++dy)
                for (int dx = -stride / 2; dx <= stride / 2; ++dx)
                    test(cx + dx, cy + dy, d);
        }
    }
    // A near-identical face can stay on screen indefinitely. Only weaker matches time out.
    if (best >= (misses_[index] >= 3 ? 18 : 26) * samples) {
        // A hold contracts and fades the ink while its center remains pinned to the object.
        // Independently reclassify the inner disk at that center before dropping the track.
        if (!hint.floating || oldX < d || oldY < d ||
            oldX + d >= image.rect.width || oldY + d >= image.rect.height) return false;
        for (int percent : {100, 88, 76, 66}) {
            const int size = d * percent / 100;
            Button found{};
            if (classify(image, {oldX - size / 2, oldY - size / 2, size, size}, false, true,
                         &hint.button, found) && found == hint.button) {
                if (hint.floating) hint.diameter = float(size) / h;
                return true;
            }
        }
        return false;
    }
    hint.x = float(bx + image.rect.x) / w;
    hint.y = float(by + image.rect.y) / h;
    if (hint.floating) hint.diameter = float(bestDiameter) / h;
    return true;
}

Hints Recognizer::update(GrayRegion menu, GrayRegion world, int w, int h, GrayRegion tutorial) {
    Hints result;
    result.width=w; result.height=h;
    scan(menu, false, w, h, result);
    // Menus have aligned buttons on the right. Recheck that narrow strip at
    // lower exposures without expanding the full-frame discovery workload.
    if (menu.pixels && menu.rect.width) {
        auto strip=menu;
        const int offset=std::clamp(int(w*.94f)-menu.rect.x, 0, menu.rect.width);
        strip.rect.x+=offset;
        strip.rect.width-=offset;
        strip.pixels+=offset;
        if (strip.color) strip.color+=4*offset;
        for (int cutoff : {112, 65}) scan(strip, false, w, h, result, cutoff);
    }
    scan(tutorial, false, w, h, result);
    scan(world, true, w, h, result);
    // Re-expose just the interaction area. Very light ink and scenery can
    // become one island at the ordinary world thresholds.
    if (world.pixels) {
        auto bright = world;
        if (int64_t(world.rect.width)*world.rect.height > int64_t(h)*h/8) {
            const int x=std::max(world.rect.x,int(.30f*w)), y=std::max(world.rect.y,int(.32f*h));
            const int right=std::min(world.rect.x+world.rect.width,int(.72f*w));
            const int bottom=std::min(world.rect.y+world.rect.height,int(.82f*h));
            if (right>x && bottom>y) {
                const int dx=x-world.rect.x, dy=y-world.rect.y;
                bright.pixels+=dy*bright.stride+dx;
                if (bright.color) bright.color+=dy*bright.colorPitch+4*dx;
                bright.rect={x,y,right-x,bottom-y};
            } else bright={};
        }
        scan(bright,true,w,h,result,brightWorldCutoff);
    }
    // A silhouette can split one disk into two exposure bands. Rejoin them
    // inside the tracked area only.
    if (world.pixels && int64_t(world.rect.width) * world.rect.height <= int64_t(h) * h / 8)
        scan(world, true, w, h, result, 100);
    std::array<Face, 16> nextReference{};
    std::array<unsigned, 16> nextMiss{};
    std::array<bool, 16> matched{};
    for (unsigned j = 0; j < result.count; ++j) {
        const auto &hint = result.items[j];
        const auto &r = hint.floating ? world : tutorialHint(hint) ? tutorial : menu;
        // Two triangles can move together on different prompt rows. Match each old row at most once.
        float nearest = hint.floating ? hint.diameter * h * 2 : hint.diameter * h * .55f;
        unsigned index = previous_.count;
        for (unsigned i = 0; i < previous_.count; ++i) {
            const auto &old = previous_.items[i];
            if (matched[i] || old.floating != hint.floating || old.button != hint.button) continue;
            const float distance = std::hypot((old.x - hint.x) * w, (old.y - hint.y) * h);
            if (distance < nearest) {
                nearest = distance;
                index = i;
            }
        }
        if (index < previous_.count) {
            matched[index] = true;
            const auto &old = previous_.items[index];
            auto &stable = result.items[j];
            const float tolerance = std::max(1.5f, old.diameter * h * .085f);
            // Floating squares may alternate between a measured face and an
            // interior-derived proposal. Fingerprint the current measurement;
            // the display pass fits its own perimeter for drawing.
            if (!(stable.floating && stable.button == Button::Square) &&
                std::abs(stable.diameter - old.diameter) * h <= tolerance)
                stable.diameter = old.diameter;
            if (!stable.floating && nearest <= tolerance) {
                stable.x = old.x;
                stable.y = old.y;
            }
        }
        // The GPU samples this exact center and diameter on subsequent frames.
        const bool saved = sampleFace(r, int(std::lround(hint.x * w)) - r.rect.x,
            int(std::lround(hint.y * h)) - r.rect.y, int(std::lround(hint.diameter * h)), nextReference[j]);
        if (!saved) nextMiss[j] = 4;
        if (saved && hint.floating) {
            for (int row = 0; row < 7; ++row)
                for (int col = 0; col < 7; ++col)
                    result.items[j].signature[row] |= uint32_t(nextReference[j][row*7+col] >> 4) << (4*col);
        }
        result.items[j].faceRgb = faceColor(r, hint, w, h, index < previous_.count ? &previous_.items[index] : nullptr);
    }
    for (unsigned i = 0; i < previous_.count && result.count < result.items.size(); ++i) {
        if (matched[i] || misses_[i] > 3) continue;
        auto hint = previous_.items[i];
        const auto &region = hint.floating ? world : tutorialHint(hint) ? tutorial : menu;
        if (!region.pixels || !region.rect.width || !follow(i, region, w, h, hint)) continue;
        if (tutorialHint(hint) && !onTutorialPanel(region, std::lround(hint.x*w)-region.rect.x,
                std::lround(hint.y*h)-region.rect.y, std::lround(hint.diameter*h),w,result.tutorialPanel)) continue;
        if ((roundAction(hint.button) || (hint.floating && hint.button == Button::R3)) &&
            !verifyRoundFace(region,hint,w,h)) continue;
        if (!matchesPromptColor(region,hint,w,h)) continue;
        if (std::any_of(result.items.begin(), result.items.begin() + result.count,
                        [&](const Hint &other) { return samePosition(other, hint); }))
            continue;
        nextMiss[result.count] = std::min(3u, misses_[i] + 1);
        nextReference[result.count] = reference_[i];
        hint.faceRgb = faceColor(region, hint, w, h, &previous_.items[i]);
        result.items[result.count++] = hint;
    }
    previous_ = result;
    reference_ = nextReference;
    misses_ = nextMiss;
    return result;
}
} // namespace veyra::engine::ps5prompts
