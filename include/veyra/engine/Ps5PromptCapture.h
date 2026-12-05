#pragma once

#include "veyra/engine/PresentCapture.h"
#include "veyra/engine/Ps5PromptKeys.h"

#include <functional>
#include <memory>

namespace veyra::engine {
// Optional consumer for real PS5 preview frames. No extra GPU queue.
class Ps5PromptCapture final : public PresentCapture {
  public:
    Ps5PromptCapture();
    ~Ps5PromptCapture() override;
    void setEnabled(bool enabled, std::function<void()> notify = {});
    bool enabled() const;
    void setNativePromptPreview(bool active);
    bool replacementsVisible() const;
    void setVehicleCardRequest(int64_t window);
    int64_t confirmedVehicleCard() const;
    int64_t newlyAppearedVehicleCard() const;
    ps5prompts::Hints consumeForUi() const;
    ps5prompts::Hints latest() const;
    using Mapping = ps5prompts::Mapping;
    void setMapping(Mapping mode);
    Mapping mapping() const;
    bool record(ID3D12GraphicsCommandList *list, const Frame &frame) override;
    void submitted(ID3D12Fence *fence, uint64_t value) override;
    void discarded() override;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace veyra::engine
