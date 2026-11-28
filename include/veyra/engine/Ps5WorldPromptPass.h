#pragma once
#include "veyra/engine/Ps5PromptCapture.h"
#include "veyra/engine/PreviewOverlay.h"
#include "veyra/engine/Ps5PromptRecognizer.h"
#include "veyra/pipeline/GpuPassUtils.h"

namespace veyra::engine {
// Owner-thread only. One command list first searches the untouched video, then draws
// onto the existing preview render target. The recording source is never modified.
class Ps5WorldPromptPass final : public PreviewOverlay {
public:
    explicit Ps5WorldPromptPass(const Ps5PromptCapture& prompts) : prompts_(prompts) {}
    void reset() override;
    void drawFrame(ID3D12Device*, ID3D12GraphicsCommandList*, ID3D12Resource*, D3D12_CPU_DESCRIPTOR_HANDLE,
                   unsigned commandSlot, unsigned slots, const View&) override;
    void draw(ID3D12Device* device, ID3D12GraphicsCommandList* list, ID3D12Resource* source,
              D3D12_CPU_DESCRIPTOR_HANDLE rtv, unsigned commandSlot, unsigned slots, const View& view,
              const ps5prompts::Hints& hints, Ps5PromptCapture::Mapping mode);
private:
    const Ps5PromptCapture& prompts_;
    unsigned capacity_ = 0;
    bool prepare(ID3D12Device* device, DXGI_FORMAT format, unsigned slots);
    pipeline::ComputePass search_;
    pipeline::GraphicsPass label_;
    pipeline::DescriptorStager descriptors_;
    Microsoft::WRL::ComPtr<ID3D12Resource> matches_;
    bool failed_ = false;
};
}
