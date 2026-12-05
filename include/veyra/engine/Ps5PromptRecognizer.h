#pragma once

#include "veyra/engine/detail/Ps5PromptComponents.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <vector>

namespace veyra::engine::ps5prompts {

enum class Button { Triangle, Square, Cross, Circle, R3, L3, L1, R2, R1, L2, DpadVertical, DpadHorizontal };
// Native face geometry used for world discovery, GPU tracking and drawing.
enum class WorldFace : uint32_t { Round = 0, Bumper = 1, Trigger = 2, Unsupported };
constexpr WorldFace worldFace(Button button) {
    switch (button) {
    case Button::Triangle: case Button::Square: case Button::Cross: case Button::Circle:
    case Button::R3: return WorldFace::Round;
    case Button::L1: return WorldFace::Bumper;
    case Button::L2: case Button::R2: return WorldFace::Trigger;
    default: return WorldFace::Unsupported;
    }
}
struct Rect {
    int x{}, y{}, width{}, height{};
};
struct GrayRegion {
    const uint8_t *pixels{};
    int stride{};
    Rect rect{};
    const uint8_t *color{};
    unsigned colorPitch{};
    bool bgra{};
};
struct Hint {
    Button button{};
    float x{}, y{}, diameter{}; // Relative to the uncropped video.
    bool floating{};
    uint32_t faceRgb{0xf9f9f9};
    // Seven rows of four-bit samples from the original face, for same-frame GPU tracking.
    std::array<uint32_t, 7> signature{};
    bool operator==(const Hint &) const = default;
};
struct Hints {
    std::array<Hint, 16> items{};
    unsigned count{};
    int width{}, height{};
    Rect tutorialPanel{}; // Verified on this frame, in full-frame coordinates.
    bool interactionAboveChoice(const Hint& action, const Hint& choice) const;
    bool dialogueChoice(const Hint &hint, bool driving = false) const;
    bool hasDialogueChoices(bool driving = false) const;
    bool sameFixedLabels(const Hints &other) const;
};

Rect fixedRegion(int width, int height, const Hints &previous = {}, bool tutorial = false);
Rect worldRegion(int width, int height, const Hints &previous);

struct ScanPlan {
    Rect menu, world, tutorial;
};
class ScanScheduler {
  public:
    using Time = std::chrono::steady_clock::time_point;
    ScanPlan next(Time now, int width, int height, const Hints &previous);

  private:
    Time nextIdle_{}, nextDiscovery_{};
};

// All scratch storage and history belong to a single worker.
class Recognizer {
  public:
    Hints update(GrayRegion menu, GrayRegion world, int width, int height, GrayRegion tutorial = {});
    void reset() {
        previous_ = {};
        misses_.fill(0);
    }

  private:
    void scan(GrayRegion image, bool floating, int width, int height, Hints &result, int dimCutoff = 0);
    std::vector<uint8_t> mask_;
    detail::PromptComponents components_;
    Hints previous_;
    using Face = std::array<uint8_t, 49>;
    static bool sampleFace(GrayRegion image, int x, int y, int diameter, Face &out);
    bool follow(unsigned index, GrayRegion image, int w, int h, Hint &hint) const;
    std::array<Face, 16> reference_{};
    std::array<unsigned, 16> misses_{};
};

} // namespace veyra::engine::ps5prompts
