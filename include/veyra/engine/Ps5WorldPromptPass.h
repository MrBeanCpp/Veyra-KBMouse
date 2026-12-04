#pragma once
#include "veyra/engine/Ps5PromptCapture.h"
#include "veyra/engine/PreviewOverlay.h"
#include "veyra/engine/Ps5PromptRecognizer.h"
#include "veyra/pipeline/GpuPassUtils.h"
#include <future>

namespace veyra::engine {
// Owner-thread only. One command list first searches the untouched video, then draws
// onto the existing preview render target. The recording source is never modified.
class Ps5WorldPromptPass final : public PreviewOverlay {
public:
    explicit Ps5WorldPromptPass(const Ps5PromptCapture& prompts) : prompts_(prompts) {}
    void reset() override;
    bool prepareFrame(ID3D12Device* device, DXGI_FORMAT format, unsigned slots,
                      unsigned width, unsigned height) override;
    bool drawFrame(ID3D12Device*, ID3D12GraphicsCommandList*, ID3D12Resource*, D3D12_CPU_DESCRIPTOR_HANDLE,
                   unsigned commandSlot, unsigned slots, const View&) override;
    bool warmUp(ID3D12Device* device, DXGI_FORMAT format, unsigned slots);
    bool draw(ID3D12Device* device, ID3D12GraphicsCommandList* list, ID3D12Resource* source,
              D3D12_CPU_DESCRIPTOR_HANDLE rtv, unsigned commandSlot, unsigned slots, const View& view,
              const ps5prompts::Hints& hints, Ps5PromptCapture::Mapping mode);
private:
    const Ps5PromptCapture& prompts_;
    struct Resources {
        pipeline::ComputePass search;
        pipeline::GraphicsPass label;
        pipeline::DescriptorStager descriptors;
        Microsoft::WRL::ComPtr<ID3D12Resource> matches;
        unsigned capacity{};
        bool prepare(ID3D12Device*, DXGI_FORMAT, unsigned slots);
    };
    std::future<std::unique_ptr<Resources>> pending_;
    std::unique_ptr<Resources> ready_;
    bool firstSubmission_ = true;
    bool failed_ = false;
};
}
