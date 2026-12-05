#include "veyra/engine/Ps5PromptCapture.h"
#include "veyra/engine/Ps5PromptRecognizer.h"
#include "veyra/Log.h"
#include "Ps5VehicleCard.h"

#include <wrl/client.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <format>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>
#if defined(_M_X64) || defined(__SSE2__)
#include <emmintrin.h>
#endif

namespace veyra::engine {
namespace {
using Microsoft::WRL::ComPtr;
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;
using namespace ps5prompts;
constexpr auto expiry = 100ms;

// A missed CPU scan may still leave an intact symbol on the current display
// frame. Only the GPU receives these extra search seeds and verifies the pixels.
struct WorldSeedHistory {
    struct Entry { Hint hint; Clock::time_point time; };
    std::array<Entry, 16> tracks{};
    unsigned count{};

    Hints update(const Hints& confirmed, Clock::time_point now) {
        Hints seeds = confirmed;
        std::array<Entry, 16> next{};
        std::array<bool, 16> refreshed{};
        unsigned used = 0;
        for (unsigned i = 0; i < confirmed.count; ++i) {
            const auto& h = confirmed.items[i];
            if (!h.floating) continue;
            next[used++] = {h, now};
            // Two adjacent actions can both be triangles. One observation
            // refreshes only its closest previous row.
            float nearest = h.diameter * seeds.height * 3.f;
            unsigned match = count;
            for (unsigned j = 0; j < count; ++j) {
                const auto& old = tracks[j].hint;
                if (refreshed[j] || old.button != h.button || now-tracks[j].time > 240ms) continue;
                const float distance = std::hypot((h.x-old.x)*seeds.width, (h.y-old.y)*seeds.height);
                if (distance < nearest) { nearest = distance; match = j; }
            }
            if (match < count) refreshed[match] = true;
        }
        // A scan of a split light/dark disk may find neither half. Age each
        // track from its last real observation, independently of scanner cadence.
        for (unsigned i = 0; i < count && seeds.count < seeds.items.size(); ++i) {
            const auto& entry = tracks[i];
            if (refreshed[i] || now - entry.time > 240ms) continue;
            const auto& old = entry.hint;
            const bool replaced = std::any_of(seeds.items.begin(), seeds.items.begin()+seeds.count, [&](const Hint& h) {
                const float distance = std::hypot((h.x-old.x)*seeds.width, (h.y-old.y)*seeds.height);
                return distance < old.diameter*seeds.height*.65f;
            });
            if (!replaced) {
                seeds.items[seeds.count++] = old;
                next[used++] = entry;
            }
        }
        tracks = next;
        count = used;
        return seeds;
    }
};

uint64_t aligned(uint64_t bytes, uint64_t alignment) { return (bytes + alignment - 1) & ~(alignment - 1); }

struct Crop {
    Rect rect{};
    UINT pitch = 0;
    uint64_t offset = 0;
    uint64_t end() const { return offset + uint64_t(pitch) * rect.height; }
};

Crop makeCrop(Rect rect, uint64_t offset) {
    return {rect, UINT(aligned(uint64_t(rect.width) * 4, D3D12_TEXTURE_DATA_PITCH_ALIGNMENT)),
            aligned(offset, D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT)};
}

GrayRegion grayscale(const uint8_t *rgba, const Crop &crop, bool bgra, std::vector<uint8_t> &out) {
    const auto &r = crop.rect;
    if (!r.width || !r.height) return {};
    out.resize(std::size_t(r.width) * r.height);
#if defined(_M_X64) || defined(__SSE2__)
    // Four RGBA pixels per load. The even bytes form pairs of red/blue
    // samples for one multiply-add per pixel. Alpha never contributes.
    const auto rbWeights = _mm_set1_epi32(bgra ? (77 << 16) | 29 : (29 << 16) | 77);
    const auto luma4 = [rbWeights](const uint8_t *src) {
        const auto pixels = _mm_loadu_si128(reinterpret_cast<const __m128i *>(src));
        const auto rb = _mm_and_si128(pixels, _mm_set1_epi16(255));
        const auto green = _mm_and_si128(_mm_srli_epi32(pixels, 8), _mm_set1_epi32(255));
        const auto sum = _mm_add_epi32(_mm_madd_epi16(rb, rbWeights),
                                       _mm_mullo_epi16(green, _mm_set1_epi32(150)));
        return _mm_srli_epi32(sum, 8);
    };
#endif
    for (int y = 0; y < r.height; ++y) {
        const auto *src = rgba + crop.offset + std::size_t(y) * crop.pitch;
        auto *dst = out.data() + std::size_t(y) * r.width;
        int x = 0;
#if defined(_M_X64) || defined(__SSE2__)
        for (; x + 16 <= r.width; x += 16, src += 64) {
            const auto first = _mm_packs_epi32(luma4(src), luma4(src + 16));
            const auto second = _mm_packs_epi32(luma4(src + 32), luma4(src + 48));
            _mm_storeu_si128(reinterpret_cast<__m128i *>(dst + x), _mm_packus_epi16(first, second));
        }
#endif
        for (; x < r.width; ++x, src += 4)
            dst[x] = uint8_t((77u * src[bgra ? 2 : 0] + 150u * src[1] + 29u * src[bgra ? 0 : 2]) >> 8);
    }
    return {out.data(), r.width, r, rgba + crop.offset, crop.pitch, bgra};
}

} // namespace

struct Ps5PromptCapture::Impl {
    struct Sample {
        ComPtr<ID3D12Resource> buffer;
        ComPtr<ID3D12Fence> fence;
        uint64_t fenceValue = 0, revision = 0;
        Clock::time_point time;
        Crop fixed, floating, tutorial, card;
        int64_t cardWindow = 0;
        int width = 0, height = 0;
        bool bgra = false;
    };
    struct Observation {
        Hints hints;
        Clock::time_point time;
        uint64_t revision;
    };

    // Only the presenter thread writes the staging resource and prepared sample.
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12Resource> buffer;
    ScanScheduler scheduler;
    Clock::time_point nextCardScan{};
    std::optional<Sample> prepared;
    std::atomic_bool enabled{false}, busy{false};
    std::atomic_bool nativePromptPreview{false};
    std::atomic_uint64_t revision{0};
    std::atomic<int64_t> cardRequest{0}, confirmedCard{0}, appearedCard{0};
    std::atomic<Mapping> mapping{Mapping::OnFoot};

    std::mutex mutex;
    std::function<void()> notify;
    bool notificationQueued = false;
    std::condition_variable_any wake;
    std::optional<Sample> pending;
    std::atomic<std::shared_ptr<const Observation>> observed;
    std::jthread worker;

    void startWorker() {
        if (!worker.joinable()) worker = std::jthread([this](std::stop_token stop) { run(stop); });
    }
    void run(std::stop_token stopped) {
        std::vector<uint8_t> fixedGray, floatingGray, tutorialGray, cardGray;
        int64_t previousCardWindow = 0;
        bool previousCardMatched = false;
        bool sawClearHud = false;
        Clock::time_point previousCardTime{};
        int previousCardWidth = 0, previousCardHeight = 0;
        Recognizer recognizer;
        WorldSeedHistory history;
        int lastWidth = 0, lastHeight = 0;
        uint64_t lastRevision = 0;
        Clock::time_point lastTime{};
        Hints lastHints;
        Clock::time_point lastNotify{};
        for (;;) {
            Sample sample;
            {
                std::unique_lock lock(mutex);
                if (!wake.wait(lock, stopped, [&] { return pending.has_value(); }) || stopped.stop_requested())
                    return;
                sample = std::move(*pending);
                pending.reset();
            }
            auto completed = sample.fence->GetCompletedValue();
            while (!stopped.stop_requested() && completed < sample.fenceValue) {
                std::this_thread::sleep_for(2ms);
                completed = sample.fence->GetCompletedValue();
            }
            if (stopped.stop_requested()) return;

            void *mapped = nullptr;
            const bool scanCard = sample.cardWindow && sample.cardWindow == cardRequest.load();
            const bool scanLabels = (sample.fixed.rect.width || sample.floating.rect.width || sample.tutorial.rect.width) &&
                                    sample.revision == revision.load() && enabled.load();
            const D3D12_RANGE readRange{0, SIZE_T(sample.cardWindow ? sample.card.end() : sample.tutorial.end())};
            if (completed != UINT64_MAX && (scanLabels || scanCard) &&
                Clock::now() - sample.time <= expiry && SUCCEEDED(sample.buffer->Map(0, &readRange, &mapped))) {
                const auto *rgba = static_cast<const uint8_t *>(mapped);
                constexpr D3D12_RANGE noWrites{};
                if (scanCard) {
                    const auto card = grayscale(rgba, sample.card, sample.bgra, cardGray);
                    const bool found = vehiclecard::matches(card, sample.height);
                    if (previousCardWindow != sample.cardWindow)
                        log::info("ps5-vehicle-card", std::format("event=first_sample window={} extent={}x{} matched={}",
                                  sample.cardWindow, sample.width, sample.height, found));
                    const bool continuous = previousCardWindow == sample.cardWindow &&
                        previousCardWidth == sample.width && previousCardHeight == sample.height &&
                        sample.time - previousCardTime <= 450ms;
                    if (!continuous) sawClearHud = false;
                    else if (!found && !previousCardMatched) sawClearHud = true;
                    else if (found && previousCardMatched) {
                        if (sawClearHud) appearedCard.store(sample.cardWindow);
                        confirmedCard.store(sample.cardWindow);
                    }
                    previousCardWindow = sample.cardWindow;
                    previousCardMatched = found;
                    previousCardWidth = sample.width;
                    previousCardHeight = sample.height;
                    previousCardTime = sample.time;
                }
                if (!scanLabels) {
                    sample.buffer->Unmap(0, &noWrites);
                    busy.store(false);
                    continue;
                }
                const auto fixed = grayscale(rgba, sample.fixed, sample.bgra, fixedGray);
                const auto floating = grayscale(rgba, sample.floating, sample.bgra, floatingGray);
                const auto tutorial = grayscale(rgba, sample.tutorial, sample.bgra, tutorialGray);
                if (lastRevision != sample.revision || lastWidth != sample.width ||
                    lastHeight != sample.height || sample.time - lastTime > expiry) {
                    recognizer.reset();
                    history={};
                }
                lastWidth = sample.width;
                lastHeight = sample.height;
                const auto hints = recognizer.update(fixed, floating, sample.width, sample.height, tutorial);
                sample.buffer->Unmap(0, &noWrites);
                observed.store(std::make_shared<Observation>(Observation{history.update(hints,sample.time), sample.time, sample.revision}));
                const bool changed = lastRevision != sample.revision || !hints.sameFixedLabels(lastHints);
                const bool hasFixed = std::any_of(hints.items.begin(), hints.items.begin() + hints.count,
                                               [](const Hint &hint) { return !hint.floating; });
                if (changed || (hasFixed && sample.time - lastNotify >= 60ms)) {
                    std::lock_guard lock(mutex);
                    if (notify && !notificationQueued && sample.revision == revision.load()) {
                        notificationQueued = true;
                        notify();
                    }
                    lastNotify = sample.time;
                }
                lastHints = hints;
                lastRevision = sample.revision;
                lastTime = sample.time;
            }
            busy.store(false);
        }
    }
};

Ps5PromptCapture::Ps5PromptCapture() : impl_(std::make_unique<Impl>()) {}
Ps5PromptCapture::~Ps5PromptCapture() = default;
bool Ps5PromptCapture::enabled() const { return impl_->enabled.load(); }
void Ps5PromptCapture::setNativePromptPreview(bool active) { impl_->nativePromptPreview.store(active); }
bool Ps5PromptCapture::replacementsVisible() const { return enabled() && !impl_->nativePromptPreview.load(); }

void Ps5PromptCapture::setVehicleCardRequest(int64_t window) {
    // UI thread. Reuse the bounded readback worker even with prompt icons off.
    if (impl_->cardRequest.load() == window) return;
    if (window) {
        impl_->startWorker();
        log::info("ps5-vehicle-card", std::format("event=scan_requested window={}", window));
    }
    impl_->cardRequest.store(window);
}

int64_t Ps5PromptCapture::confirmedVehicleCard() const { return impl_->confirmedCard.load(); }
int64_t Ps5PromptCapture::newlyAppearedVehicleCard() const { return impl_->appearedCard.load(); }

void Ps5PromptCapture::setMapping(Mapping mode) { impl_->mapping.store(mode); }
Ps5PromptCapture::Mapping Ps5PromptCapture::mapping() const { return impl_->mapping.load(); }

void Ps5PromptCapture::setEnabled(bool enabled, std::function<void()> notify) {
    auto &s = *impl_;
    {
        std::lock_guard lock(s.mutex);
        s.notify = std::move(notify);
        s.notificationQueued = false;
    }
    if (s.enabled.exchange(enabled) == enabled) return;
    ++s.revision;
    s.observed.store({});
    if (enabled) s.startWorker();
}

ps5prompts::Hints Ps5PromptCapture::consumeForUi() const {
    std::lock_guard lock(impl_->mutex);
    impl_->notificationQueued = false;
    return latest();
}

ps5prompts::Hints Ps5PromptCapture::latest() const {
    const auto &s = *impl_;
    if (!s.enabled.load()) return {};
    const auto result = s.observed.load();
    if (result && result->revision == s.revision.load() && Clock::now() - result->time <= expiry)
        return result->hints;
    return {};
}

bool Ps5PromptCapture::record(ID3D12GraphicsCommandList *list, const Frame &frame) {
    auto &s = *impl_;
    const auto cardRequest = s.cardRequest.load();
    const bool labels = s.enabled.load();
    if (frame.generated || (!labels && !cardRequest) || !frame.texture ||
        (frame.format != DXGI_FORMAT_R8G8B8A8_UNORM && frame.format != DXGI_FORMAT_B8G8R8A8_UNORM) ||
        frame.width < 640 || frame.height < 360)
        return false;
    const auto now = Clock::now();
    if (s.busy.load(std::memory_order_acquire)) return false;
    const bool scanCard = cardRequest && now >= s.nextCardScan && cardRequest != s.confirmedCard.load();
    const auto plan = labels ? s.scheduler.next(now, frame.width, frame.height, latest()) : ScanPlan{};
    if (!plan.menu.width && !plan.world.width && !plan.tutorial.width && !scanCard) return false;
    const auto fixed = makeCrop(plan.menu, 0);
    const auto floating = makeCrop(plan.world, fixed.end());
    const auto tutorial = makeCrop(plan.tutorial, floating.end());
    const auto card = makeCrop(scanCard ? vehiclecard::region(frame.width, frame.height) : Rect{}, tutorial.end());
    const auto bytes = scanCard ? card.end() : tutorial.end();
    s.busy.store(true, std::memory_order_release);
    ComPtr<ID3D12Device> device;
    if (FAILED(frame.texture->GetDevice(IID_PPV_ARGS(&device)))) {
        s.busy.store(false);
        return false;
    }
    if (!s.buffer || device.Get() != s.device.Get() ||
        s.buffer->GetDesc().Width < bytes) {
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = D3D12_HEAP_TYPE_READBACK;
        heap.CreationNodeMask = heap.VisibleNodeMask = 1;
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        desc.Width = bytes;
        desc.Height = desc.DepthOrArraySize = desc.MipLevels = desc.SampleDesc.Count = 1;
        desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        if (FAILED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
                                                   D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                                   IID_PPV_ARGS(s.buffer.ReleaseAndGetAddressOf())))) {
            s.busy.store(false);
            return false;
        }
        s.device = device;
    }

    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition = {frame.texture, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, D3D12_RESOURCE_STATE_COMMON,
                          D3D12_RESOURCE_STATE_COPY_SOURCE};
    list->ResourceBarrier(1, &barrier);
    const auto copy = [&](const Crop &crop) {
        const auto &r = crop.rect;
        D3D12_TEXTURE_COPY_LOCATION src{}, dst{};
        src.pResource = frame.texture;
        src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        dst.pResource = s.buffer.Get();
        dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        dst.PlacedFootprint = {crop.offset, {frame.format, UINT(r.width), UINT(r.height), 1, crop.pitch}};
        const D3D12_BOX box{UINT(r.x), UINT(r.y), 0, UINT(r.x + r.width), UINT(r.y + r.height), 1};
        list->CopyTextureRegion(&dst, 0, 0, 0, &src, &box);
    };
    if (fixed.rect.width) copy(fixed);
    if (floating.rect.width) copy(floating);
    if (tutorial.rect.width) copy(tutorial);
    if (scanCard) {
        copy(card);
        s.nextCardScan = now + 125ms;
    }
    std::swap(barrier.Transition.StateBefore, barrier.Transition.StateAfter);
    list->ResourceBarrier(1, &barrier);
    s.prepared = Impl::Sample{s.buffer,
                              {},
                              0,
                              s.revision.load(),
                              now,
                              fixed,
                              floating,
                              tutorial,
                              card,
                              scanCard ? cardRequest : 0,
                              int(frame.width),
                              int(frame.height),
                              frame.format == DXGI_FORMAT_B8G8R8A8_UNORM};
    return true;
}

void Ps5PromptCapture::submitted(ID3D12Fence *fence, uint64_t value) {
    auto &s = *impl_;
    if (!s.prepared) return;
    s.prepared->fence = fence;
    s.prepared->fenceValue = value;
    {
        std::lock_guard lock(s.mutex);
        s.pending = std::move(s.prepared);
        s.prepared.reset();
    }
    s.wake.notify_one();
}

void Ps5PromptCapture::discarded() {
    auto &s = *impl_;
    if (!s.prepared) return;
    s.prepared.reset();
    s.busy.store(false);
}

} // namespace veyra::engine
