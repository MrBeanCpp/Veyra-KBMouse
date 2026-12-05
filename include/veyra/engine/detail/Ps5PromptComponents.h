#pragma once
#include <algorithm>
#include <bit>
#include <cstdint>
#include <cstring>
#include <vector>

namespace veyra::engine::ps5prompts::detail {

class PromptComponents {
  public:
    struct Component { int left, right, top, bottom, area, parent, band; };
    // The mask has a one-cell border. Coordinates of the first data cell are (1,1).
    const std::vector<Component>& collect(const uint8_t* mask, int width, int height, int pitch);

  private:
    struct Run { int left, right, component; };
    int rootComponent(int id);
    int joinComponents(int a, int b);
    std::vector<Component> components_;
    std::vector<Run> priorRuns_, nextRuns_;
};

inline int PromptComponents::rootComponent(int id) {
    while (id != components_[id].parent) {
        components_[id].parent = components_[components_[id].parent].parent;
        id = components_[id].parent;
    }
    return id;
}

inline int PromptComponents::joinComponents(int a, int b) {
    if (a == b) return a;
    // The earliest seed owns the result, preserving the ordering of hints.
    if (b < a) std::swap(a,b);
    auto &dst = components_[a];
    auto &src = components_[b];
    src.parent = a;
    dst.left = std::min(dst.left,src.left);
    dst.right = std::max(dst.right,src.right);
    dst.top = std::min(dst.top,src.top);
    dst.bottom = std::max(dst.bottom,src.bottom);
    dst.area += src.area;
    return a;
}

// A run belongs to the same four-connected component as every overlapping
// run of its band on the preceding row. No scene pixels need to be revisited.
inline const std::vector<PromptComponents::Component>& PromptComponents::collect(const uint8_t* mask, int width, int height, int pitch) {
    components_.clear();
    priorRuns_.clear();
    for (int y = 1; y <= height; ++y) {
        const auto* line = mask+y*pitch;
        nextRuns_.clear();
        size_t prior = 0;
        for (int x = 1; x <= width;) {
            const int left = x;
            const int band = line[x++];
            const uint64_t repeated = 0x0101010101010101ULL * band;
            while (x+7 <= width) {
                uint64_t word;
                std::memcpy(&word,line+x,sizeof(word));
                if (const auto different = word ^ repeated) {
                    if constexpr (std::endian::native == std::endian::little)
                        x += std::countr_zero(different)/8;
                    break;
                }
                x += 8;
            }
            while (x <= width && line[x] == band) ++x;
            if (!band) continue;
            const int right = x-1;
            while (prior < priorRuns_.size() && priorRuns_[prior].right < left) ++prior;
            int id = -1;
            for (size_t i = prior; i < priorRuns_.size() && priorRuns_[i].left <= right; ++i) {
                const auto old = priorRuns_[i].component;
                if (components_[old].band != band) continue;
                const int parent = rootComponent(old);
                id = id < 0 ? parent : joinComponents(id,parent);
            }
            if (id < 0) {
                id = int(components_.size());
                components_.push_back({left,right,y,y,0,id,band});
            }
            auto &component = components_[id];
            component.left = std::min(component.left,left);
            component.right = std::max(component.right,right);
            component.bottom = y;
            component.area += right-left+1;
            nextRuns_.push_back({left,right,id});
        }
        nextRuns_.swap(priorRuns_);
    }
    return components_;
}

} // namespace veyra::engine::ps5prompts::detail
