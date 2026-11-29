#include "veyra/engine/Ps5WorldPromptPass.h"
#include <algorithm>
#include <cmath>

namespace veyra::engine {
namespace {
using ps5prompts::Key;
using Mapping = Ps5PromptCapture::Mapping;
void transition(ID3D12GraphicsCommandList* list, ID3D12Resource* resource,
                D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after) {
    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition = {resource, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, before, after};
    list->ResourceBarrier(1, &barrier);
}
}
bool Ps5WorldPromptPass::prepare(ID3D12Device* device, DXGI_FORMAT format, unsigned slots) {
    std::vector<uint8_t> cs, vs, ps;
    if (!pipeline::loadShaderBytes("Ps5WorldTrack.dxil",cs) ||
        !pipeline::loadShaderBytes("Ps5WorldLabel_vs.dxil",vs) || !pipeline::loadShaderBytes("Ps5WorldLabel_ps.dxil",ps) ||
        !search_.create(device,cs,slots+1,1,1,16) || !label_.create(device,vs,ps,1,format,6) ||
        !descriptors_.initialize(device,1)) return false;
    // One center and four samples of the current frame's face / ink for each prompt.
    matches_ = pipeline::makeTexture(device,16,5,DXGI_FORMAT_R32G32B32A32_FLOAT,true);
    if (!matches_) return false;
    device->CreateUnorderedAccessView(matches_.Get(),nullptr,nullptr,pipeline::cpuHandleOf(search_,0));
    descriptors_.stageSrv(matches_.Get(),nullptr,label_.heap.Get(),0);
    capacity_=slots;
    return true;
}

void Ps5WorldPromptPass::reset() {
    matches_.Reset();
    search_={}; label_={}; descriptors_={};
    capacity_=0;
    failed_=false;
}

void Ps5WorldPromptPass::drawFrame(ID3D12Device* device, ID3D12GraphicsCommandList* list, ID3D12Resource* source,
                                   D3D12_CPU_DESCRIPTOR_HANDLE target, unsigned commandSlot, unsigned slots,
                                   const View& view) {
    const auto hints=prompts_.latest();
    if (hints.count) draw(device,list,source,target,commandSlot,slots,view,hints,prompts_.mapping());
}

void Ps5WorldPromptPass::draw(ID3D12Device* device, ID3D12GraphicsCommandList* list, ID3D12Resource* source,
                              D3D12_CPU_DESCRIPTOR_HANDLE rtv, unsigned commandSlot, unsigned slots, const View& view,
                              const ps5prompts::Hints& hints, Mapping mode) {
    struct Target { const ps5prompts::Hint* hint; Key key; unsigned x,y,d,radius; };
    std::array<Target,16> targets;
    unsigned count = 0;
    if (failed_ || !hints.count || commandSlot>=slots) return;
    const auto desc = source->GetDesc();
    if (hints.width!=int(desc.Width) || hints.height!=int(desc.Height)) return;
    for (unsigned i=0;i<hints.count;++i) {
        const auto& hint=hints.items[i];
        if (!hint.floating || hint.signature==decltype(hint.signature){}) continue;
        const auto key=ps5prompts::keyFor(hint.button,mode);
        if (key>Key::Backspace && key!=Key::Tab && hint.button!=ps5prompts::Button::L2) continue;
        const auto d=unsigned(std::lround(hint.diameter*desc.Height));
        targets[count++]={&hint,key,unsigned(std::lround(hint.x*desc.Width)),unsigned(std::lround(hint.y*desc.Height)),
                          d,std::clamp(d*3,32u,128u)};
    }
    if (!count) return;
    if (!matches_ && !prepare(device,desc.Format,slots)) {
        failed_=true; log::warn("ps5-prompts","world prompt shaders unavailable"); return;
    }
    if (commandSlot>=capacity_) return;
    // acquireNext already waited for this command slot. Earlier frames retain their own SRV.
    descriptors_.stageSrv(source,nullptr,search_.heap.Get(),1+commandSlot);
    transition(list,source,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    transition(list,matches_.Get(),D3D12_RESOURCE_STATE_COMMON,D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    for (unsigned i=0;i<count;++i) {
        const auto& t=targets[i];
        std::array<uint32_t,16> params{t.x,t.y,t.d,t.radius};
        std::copy(t.hint->signature.begin(),t.hint->signature.end(),params.begin()+4);
        params[12]=i; params[13]=unsigned(desc.Width); params[14]=desc.Height;
        params[15]=t.hint->button==ps5prompts::Button::L2 ? 2u : t.key==Key::Tab ? 1u : 0u;
        search_.bind(list,reinterpret_cast<const float*>(params.data()),pipeline::gpuHandleOf(search_,1+commandSlot).ptr,
                     pipeline::gpuHandleOf(search_,0).ptr);
        list->Dispatch(1,1,1);
    }
    transition(list,matches_.Get(),D3D12_RESOURCE_STATE_UNORDERED_ACCESS,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    transition(list,source,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    ID3D12DescriptorHeap* heaps[]={label_.heap.Get()};
    list->SetDescriptorHeaps(1,heaps); list->SetGraphicsRootSignature(label_.rootSig.Get());
    list->SetPipelineState(label_.pso.Get());
    list->SetGraphicsRootDescriptorTable(1,label_.heap->GetGPUDescriptorHandleForHeapStart());
    list->OMSetRenderTargets(1,&rtv,FALSE,nullptr);
    list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    for (unsigned i=0;i<count;++i) {
        const auto& t=targets[i];
        const int pad=int(t.radius+t.d);
        const float x=t.x*view.scaleX+view.originX, y=t.y*view.scaleY+view.originY;
        const D3D12_RECT rect{std::max(0L,LONG(std::floor(x-pad*view.scaleX))), std::max(0L,LONG(std::floor(y-pad*view.scaleY))),
                              std::min(LONG(view.width),LONG(std::ceil(x+pad*view.scaleX))),
                              std::min(LONG(view.height),LONG(std::ceil(y+pad*view.scaleY)))};
        if (rect.right<=rect.left || rect.bottom<=rect.top) continue;
        struct { float sx,sy,ox,oy; uint32_t index,key; } params{
            view.scaleX,view.scaleY,view.originX,view.originY,i,uint32_t(t.key)};
        list->RSSetScissorRects(1,&rect);
        list->SetGraphicsRoot32BitConstants(0,6,&params,0);
        list->DrawInstanced(3,1,0,0);
    }
    transition(list,matches_.Get(),D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_COMMON);
}
}
