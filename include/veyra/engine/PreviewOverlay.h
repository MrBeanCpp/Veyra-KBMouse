#pragma once
#include <d3d12.h>

namespace veyra::engine {
// An optional display-only pass. On entry and return the source is a pixel SRV
// and the target is an RTV. The viewport is the complete preview back buffer.
class PreviewOverlay {
public:
    struct View {
        float scaleX, scaleY, originX, originY;
        unsigned width, height;
    };
    virtual ~PreviewOverlay() = default;
    virtual void reset() = 0; // presenter has drained the old graph
    // Start or poll background preparation even on empty frames. Return true
    // only when content is ready to draw; the presenter can otherwise copy directly.
    virtual bool prepareFrame(ID3D12Device* device, DXGI_FORMAT format, unsigned slots,
                              unsigned width, unsigned height) = 0;
    // True only on the first overlay submission after resources were prepared.
    virtual bool drawFrame(ID3D12Device* device, ID3D12GraphicsCommandList* list, ID3D12Resource* source,
                           D3D12_CPU_DESCRIPTOR_HANDLE target, unsigned commandSlot, unsigned slots,
                           const View& view) = 0;
};
}
