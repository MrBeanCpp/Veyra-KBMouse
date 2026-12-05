#include "veyra/engine/Ps5WorldPromptPass.h"
#include <algorithm>
#include <cmath>

namespace veyra::engine {
namespace {
using ps5prompts::Key;
using ps5prompts::WorldFace;
using Mapping = Ps5PromptCapture::Mapping;
void transition(ID3D12GraphicsCommandList* list, ID3D12Resource* resource,
                D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after) {
    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition = {resource, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, before, after};
    list->ResourceBarrier(1, &barrier);
}
}
bool Ps5WorldPromptPass::Resources::prepare(ID3D12Device* device, DXGI_FORMAT format, unsigned slots) {
    std::vector<uint8_t> cs, vs, ps;
    if (!pipeline::loadShaderBytes("Ps5WorldTrack.dxil",cs) ||
        !pipeline::loadShaderBytes("Ps5WorldLabel_vs.dxil",vs) || !pipeline::loadShaderBytes("Ps5WorldLabel_ps.dxil",ps) ||
        !search.create(device,cs,slots+1,1,1,16) || !label.create(device,vs,ps,1,format,7) ||
        !descriptors.initialize(device,1)) return false;
    // One center and four samples of the current frame's face / ink for each prompt.
    matches = pipeline::makeTexture(device,16,5,DXGI_FORMAT_R32G32B32A32_FLOAT,true);
    if (!matches) return false;
    device->CreateUnorderedAccessView(matches.Get(),nullptr,nullptr,pipeline::cpuHandleOf(search,0));
    descriptors.stageSrv(matches.Get(),nullptr,label.heap.Get(),0);
    capacity=slots;
    return true;
}

void Ps5WorldPromptPass::reset() {
    // The presenter has drained this device generation. Join any outstanding
    // preparation here, outside the per-frame draw path.
    pending_={};
    ready_.reset();
    firstSubmission_=true;
    failed_=false;
}

bool Ps5WorldPromptPass::warmUp(ID3D12Device* device, DXGI_FORMAT format, unsigned slots) {
    using Clock=std::chrono::steady_clock;
    if (ready_) return true;
    if (failed_) return false;
    try {
        if (!pending_.valid()) {
            // Own the device while building. The worker never touches the presenter
            // or the command list, and publishes only a complete set of resources.
            pending_=std::async(std::launch::async,[dev=Microsoft::WRL::ComPtr<ID3D12Device>(device),format,slots] {
                const auto start=Clock::now();
                auto resources=std::make_unique<Resources>();
                const bool ok=resources->prepare(dev.Get(),format,slots);
                log::info("ps5-prompts",std::format("world warmup ok={} initMs={:.3f} format={} slots={}",ok,
                    std::chrono::duration<double,std::milli>(Clock::now()-start).count(),unsigned(format),slots));
                if (!ok) resources.reset();
                return resources;
            });
        } else if (pending_.wait_for(std::chrono::seconds(0))==std::future_status::ready) {
            ready_=pending_.get();
            failed_=!ready_;
        }
    } catch (const std::exception& e) {
        failed_=true;
        log::warn("ps5-prompts",std::format("world warmup failed: {}",e.what()));
    }
    return bool(ready_);
}

static bool drawableWorldHint(const ps5prompts::Hint& hint, Ps5PromptCapture::Mapping mode) {
    return hint.floating && hint.signature != decltype(hint.signature){}
        && ps5prompts::keyFor(hint.button,mode) != Key::None && worldFace(hint.button) != WorldFace::Unsupported;
}

bool Ps5WorldPromptPass::prepareFrame(ID3D12Device* device, DXGI_FORMAT format, unsigned slots,
                                     unsigned width, unsigned height) {
    if (!prompts_.replacementsVisible() || !warmUp(device,format,slots)) return false;
    const auto hints = prompts_.latest();
    if (hints.width != int(width) || hints.height != int(height)) return false;
    const auto mode = prompts_.mapping();
    return std::any_of(hints.items.begin(), hints.items.begin() + hints.count,
                       [mode](const auto& hint) { return drawableWorldHint(hint, mode); });
}

bool Ps5WorldPromptPass::drawFrame(ID3D12Device* device, ID3D12GraphicsCommandList* list, ID3D12Resource* source,
                                   D3D12_CPU_DESCRIPTOR_HANDLE target, unsigned commandSlot, unsigned slots,
                                   const View& view) {
    if (!prompts_.replacementsVisible()) return false;
    if (draw(device,list,source,target,commandSlot,slots,view,prompts_.latest(),prompts_.mapping()) && firstSubmission_) {
        firstSubmission_=false;
        return true;
    }
    return false;
}

bool Ps5WorldPromptPass::draw(ID3D12Device* device, ID3D12GraphicsCommandList* list, ID3D12Resource* source,
                              D3D12_CPU_DESCRIPTOR_HANDLE rtv, unsigned commandSlot, unsigned slots, const View& view,
                              const ps5prompts::Hints& hints, Mapping mode) {
    struct Target { const ps5prompts::Hint* hint; Key key; WorldFace face; unsigned x,y,d,radius; };
    std::array<Target,16> targets;
    unsigned count = 0;
    if (!hints.count || commandSlot>=slots) return false;
    const auto desc = source->GetDesc();
    if (hints.width!=int(desc.Width) || hints.height!=int(desc.Height)) return false;
    for (unsigned i=0;i<hints.count;++i) {
        const auto& hint=hints.items[i];
        if (!drawableWorldHint(hint, mode)) continue;
        const auto key=ps5prompts::keyFor(hint.button,mode);
        const auto face=worldFace(hint.button);
        const auto d=unsigned(std::lround(hint.diameter*desc.Height));
        targets[count++]={&hint,key,face,unsigned(std::lround(hint.x*desc.Width)),unsigned(std::lround(hint.y*desc.Height)),
                          d,std::clamp(d*3,32u,128u)};
    }
    if (!count || !warmUp(device,desc.Format,slots) || commandSlot>=ready_->capacity) return false;
    auto& search=ready_->search;
    auto& label=ready_->label;
    auto* matches=ready_->matches.Get();
    // acquireNext already waited for this command slot. Earlier frames retain their own SRV.
    ready_->descriptors.stageSrv(source,nullptr,search.heap.Get(),1+commandSlot);
    transition(list,source,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    transition(list,matches,D3D12_RESOURCE_STATE_COMMON,D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    for (unsigned i=0;i<count;++i) {
        const auto& t=targets[i];
        std::array<uint32_t,16> params{t.x,t.y,t.d,t.radius};
        std::copy(t.hint->signature.begin(),t.hint->signature.end(),params.begin()+4);
        params[11]=t.hint->button==ps5prompts::Button::Triangle || t.hint->button==ps5prompts::Button::Circle;
        params[12]=i; params[13]=unsigned(desc.Width); params[14]=desc.Height;
        params[15]=uint32_t(t.face);
        search.bind(list,reinterpret_cast<const float*>(params.data()),pipeline::gpuHandleOf(search,1+commandSlot).ptr,
                     pipeline::gpuHandleOf(search,0).ptr);
        list->Dispatch(1,1,1);
    }
    transition(list,matches,D3D12_RESOURCE_STATE_UNORDERED_ACCESS,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    transition(list,source,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    ID3D12DescriptorHeap* heaps[]={label.heap.Get()};
    list->SetDescriptorHeaps(1,heaps); list->SetGraphicsRootSignature(label.rootSig.Get());
    list->SetPipelineState(label.pso.Get());
    list->SetGraphicsRootDescriptorTable(1,label.heap->GetGPUDescriptorHandleForHeapStart());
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
        struct { float sx,sy,ox,oy; uint32_t index,key,face; } params{
            view.scaleX,view.scaleY,view.originX,view.originY,i,uint32_t(t.key),uint32_t(t.face)};
        list->RSSetScissorRects(1,&rect);
        list->SetGraphicsRoot32BitConstants(0,7,&params,0);
        list->DrawInstanced(3,1,0,0);
    }
    transition(list,matches,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_COMMON);
    return true;
}
}
