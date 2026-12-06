#include "veyra/source/RemotePlaySessionSource.h"
#include "veyra/engine/DeadlineWait.h"
#include "veyra/remoteplay/ControllerInput.h"
#include "veyra/ui/Ps5KeyboardMouse.h"
#include "veyra/engine/Ps5PromptKeys.h"
#include "veyra/ui/Ps5VehicleEntryDetector.h"
#include "../../src/engine/Ps5VehicleCard.h"
#include "veyra/remoteplay/Discovery.h"
#include <array>
#include <chrono>
#ifdef VEYRA_ENABLE_XBOX
#include "veyra/engine/XboxControllerSession.h"
#endif
#include <string_view>
#include <tuple>
#include <thread>
#include <vector>
#include <SDL3/SDL.h>
#include <cmath>
#include <iostream>
extern "C" {
#include <libavutil/frame.h>
#include <libavutil/pixfmt.h>
}
#include <stdexcept>
#include <algorithm>
namespace veyra::source {
struct RemotePlaySessionSourceTestAccess {
#ifdef VEYRA_ENABLE_XBOX
static void xboxControllerLifetime() {
    engine::XboxControllerSession control;
    source::XboxConnectDesc request;
    request.serverId = "fixture";
    // An unsigned-in request fails before contacting the service. Exercise
    // the real owner thread and replacement/stop path around that failure.
    control.start(request);
    const auto stopAt = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (control.status().stream.state != source::XboxStats::State::Failed &&
           std::chrono::steady_clock::now() < stopAt) std::this_thread::sleep_for(std::chrono::milliseconds(4));
    const auto failed = control.status();
    if (!failed.requested || failed.stream.state != source::XboxStats::State::Failed ||
        !failed.stream.controlOnly || control.inputTarget())
        throw std::runtime_error("controller-only session keeps a visible failure and no input target");
    control.start(request);
    control.stop();
    const std::atomic<bool> cancel{false};
    if (!control.waitIdle(cancel) || control.status().requested || control.inputTarget())
        throw std::runtime_error("replacement followed by stop must leave no controller-only session");
    std::cout << "XBOX_CONTROLLER_LIFETIME unsigned_in_failure=1 replacement_stop=1\n";
}
#endif
static bool slowConsumer(){
    RemotePlaySessionSource s;s.started_=true;
    const auto base=remoteplay::monotonic100ns();
    unsigned neutral=0,lagged=0;size_t highWater=0;
    // UI at 125 Hz; decoder/controller owner at 62.5 Hz, matching the field
    // backlog. No real device, console, sleeping or altered expiry threshold.
    for(int tick=0;tick<625;++tick){
        const auto now=base+tick*80000LL;
        remoteplay::ControllerState held;held.inputActive=true;held.r2=255;held.rightX=int16_t(tick%100);
        s.controller(held);s.controllerStamp_=now;s.pendingControllers_.back().timestamp=now;
        highWater=std::max(highWater,s.pendingControllers_.size());
        if(tick%2==0){const auto out=s.takeControllerLocked(now);if(!out.inputActive||out.r2!=255)++neutral;if(out.rightX!=held.rightX)++lagged;}
    }
    std::cout<<"HELD_RT_SLOW_CONSUMER neutral="<<neutral<<" lagged="<<lagged<<" highWater="<<highWater<<"\n";
    // A stale edge before a fresh held state must not synthesize a release.
    s.pendingControllers_.clear();
    remoteplay::ControllerState old;old.inputActive=true;old.buttons=remoteplay::ControllerState::Cross;
    auto current=old;current.buttons=0;current.r2=255;
    auto pressed=current;
    pressed.buttons=remoteplay::ControllerState::Circle;
    pressed.touches[0].id=2;
    s.pendingControllers_.push_back({base,old});
    s.pendingControllers_.push_back({base+1100000,pressed});
    s.pendingControllers_.push_back({base+1200000,current});
    s.controllerStamp_=base+1200000;
    const bool fresh=s.takeControllerLocked(base+1200000)==pressed
                     &&s.takeControllerLocked(base+1200000)==current;
    const bool stale=s.takeControllerLocked(base+2300001)==remoteplay::ControllerState{};
    s.controller(current);s.controller({});
    const bool focus=s.takeControllerLocked(remoteplay::monotonic100ns())==remoteplay::ControllerState{};
    // Coalescing preserves every sensor sample up to the existing bound.
    for(unsigned i=1;i<=20;++i){
        auto motion=current;motion.motionValid=true;motion.motionSampleCount=1;
        motion.motionTimestampUs=i;motion.motionSamples[0].timestampUs=i;
        s.controller(motion);
    }
    const auto sensor=s.pendingControllers_.back().state;
    const bool ordered=sensor.motionSampleCount==16&&sensor.motionSamples[0].timestampUs==5&&sensor.motionSamples[15].timestampUs==20;
    s.pendingControllers_.clear();auto released=current;released.r2=0;
    s.controller(released);s.controller(current);s.controller(released);
    const auto tapTime=remoteplay::monotonic100ns();
    const auto beforeTap=s.takeControllerLocked(tapTime),duringTap=s.takeControllerLocked(tapTime),afterTap=s.takeControllerLocked(tapTime);
    const bool triggerEdges=beforeTap.r2==0&&duringTap.r2==255&&afterTap.r2==0;
    s.pendingControllers_.clear();
    for(int i=0;i<40;++i){auto edge=current;edge.buttons=(i%2)?remoteplay::ControllerState::Cross:0;s.controller(edge);}
    const bool bounded=s.pendingControllers_.size()<=16;
    std::cout<<"INPUT_SAFETY fresh_after_stale="<<fresh<<" stale_producer_release="<<stale<<" focus_release="<<focus<<" bounded_ordered_motion="<<ordered<<" trigger_edges="<<triggerEdges<<" bounded_edges="<<bounded<<"\n";
    return neutral==0&&lagged==0&&fresh&&stale&&focus&&ordered&&triggerEdges&&bounded;
}
static void stopStreamingBoundary(){
    RemotePlaySessionSource s;
    if(s.stopStreaming(false)||s.stopStreaming(true))throw std::runtime_error("idle source must reject disconnect commands");
    auto inbox=std::make_shared<remoteplay::SessionInbox>();auto token=inbox->begin(remoteplay::monotonic100ns());
    s.sessionInbox_=inbox;s.started_=true;s.alive_=true;
    token.loginPinRequired(false);
    if(s.stopStreaming(true))throw std::runtime_error("standby must require an authenticated live session");
    token.connected();
    if(!s.stopStreaming(true)||s.stopStreaming(false))throw std::runtime_error("queue exactly one stop choice while processing");
    RemotePlaySource noConnection;
    if(s.processStopRequest(noConnection,{}))throw std::runtime_error("failed standby must not disconnect");
    const auto failure=s.stopStatus();
    if(!failure.finished||failure.disconnected||failure.commandSent||failure.error==0||!s.alive())
        throw std::runtime_error("standby failure must be observable and preserve the session");
    if(!s.stopStreaming(false))throw std::runtime_error("user must be able to disconnect after failed standby");
    if(!s.processStopRequest(noConnection,{}))throw std::runtime_error("ordinary disconnect must not require a native standby call");
    const auto plain=s.stopStatus();
    if(plain.standby||plain.commandSent||plain.error||plain.attempt!=2)throw std::runtime_error("ordinary disconnect must not request console power");
    s.alive_=false;s.close();
}
static void psnCancellationBoundary(){
    // Valid synthetic requests: pre-cancellation must stop before any PSN I/O.
    for(bool ps5:{false,true})for(bool control:{false,true})for(bool flag:{false,true}){
        RemotePlaySessionSource s;RemotePlayConnectDesc desc;desc.controlOnly=control;
        desc.request.psn=true;desc.request.ps5=ps5;desc.request.psnDuid=std::string(64,ps5?'1':'0');
        desc.request.video.codec=remoteplay::Codec::H264;
        desc.request.credentials.accountId.fill(7);desc.request.psnToken.assign("synthetic-token");
        if(desc.request.validate())throw std::runtime_error("synthetic PSN request should pass validation");
        std::stop_source stop;std::atomic<bool> canceled{true};
        if(!flag)stop.request_stop();
        if(s.connect(std::move(desc),stop.get_token(),flag?&canceled:nullptr))throw std::runtime_error("pre-canceled PSN source started");
        s.close();if(s.alive()||s.info().opened)throw std::runtime_error("pre-canceled PSN source remained active");
    }
}
static void mailbox(){
    RemotePlaySessionSource s(true);s.started_=true;
    const auto event=s.frameEvent();
    if(!event||WaitForSingleObject(event,0)!=WAIT_TIMEOUT)throw std::runtime_error("empty mailbox event");
    const auto now=remoteplay::monotonic100ns();
    auto inbox=std::make_shared<remoteplay::SessionInbox>();auto token=inbox->begin(now-20000000);token.connected();
    inbox->decodeStarted(now-15000000,now-15050000);inbox->decodeFinished(now-14900000);inbox->frameDecoded(now-14900000);
    s.sessionInbox_=inbox;
    auto progress=s.sessionSnapshot();
    if(progress.decodedFrames!=1||progress.decodedFps!=0||progress.decodeMeanMs||!progress.ratesReady)throw std::runtime_error("stale decode telemetry");
    inbox->decodeStarted(now-100000,now-150000);inbox->decodeFinished(now);inbox->frameDecoded(now);
    progress=s.sessionSnapshot();
    if(progress.decodedFrames!=2||progress.decodedFps!=1||progress.decodeMeanMs!=10.0||progress.ingressWaitMeanMs!=5.0||progress.decodeStarted100ns)throw std::runtime_error("independent decode telemetry");
    remoteplay::ControllerState down;down.inputActive=true;down.touches[0].id=1;
    s.controller(down);s.controller({});
    if(s.takeControllerLocked(now)!=remoteplay::ControllerState{})throw std::runtime_error("focus loss must cancel pending actions");
    s.controller(down);auto up=down;up.touches[0].id=-1;s.controller(up);
    if(s.takeControllerLocked(now).touches[0].id!=1||s.takeControllerLocked(now).touches[0].id!=-1)throw std::runtime_error("input edges overwritten by decoder owner");
    for(int i=0;i<40;++i)s.controller(down);
    if(s.pendingControllers_.size()>16||s.takeControllerLocked(now+2000000)!=remoteplay::ControllerState{})throw std::runtime_error("input queue bound or stale release");
    AVFrame* raw=av_frame_alloc();raw->width=16;raw->height=16;raw->format=AV_PIX_FMT_YUV420P;
    if(av_frame_get_buffer(raw,32)<0)throw std::bad_alloc();
    pipeline::FramePacket packet;SourceInfo info;info.width=16;info.height=16;
    packet.sequence=1;packet.flags=static_cast<pipeline::FrameFlags>(pipeline::FrameFlagBits::Open);s.publishDecoded(raw,packet,info);
    packet.sequence=2;packet.flags=0;s.publishDecoded(raw,packet,info);av_frame_free(&raw);
    if(WaitForSingleObject(event,0)!=WAIT_OBJECT_0||WaitForSingleObject(event,0)!=WAIT_OBJECT_0)
        throw std::runtime_error("mailbox signal cleared while a frame is pending");
    const AVFrame* frame=nullptr;pipeline::FramePacket out;
    if(s.read(out,&frame)!=SourceReadStatus::Frame||!frame||out.sequence!=2||s.skipped()!=1||!pipeline::breaksHistory(out.flags))throw std::runtime_error("latest decoded mailbox");
    if(!pipeline::hasFrameFlag(out.flags,pipeline::FrameFlagBits::Drop)||pipeline::hasFrameFlag(out.flags,pipeline::FrameFlagBits::Discontinuity))throw std::runtime_error("decoded overwrite must be a soft Drop, not a clock discontinuity");
    if(s.read(out,&frame)!=SourceReadStatus::Waiting)throw std::runtime_error("mailbox replay");
    if(WaitForSingleObject(event,0)!=WAIT_TIMEOUT)throw std::runtime_error("consumed mailbox event");
    raw=av_frame_alloc();raw->width=16;raw->height=16;raw->format=AV_PIX_FMT_YUV420P;
    if(av_frame_get_buffer(raw,32)<0)throw std::bad_alloc();
    packet.sequence=1;packet.sourceEpoch=uint64_t(1)<<32;
    packet.flags=static_cast<pipeline::FrameFlags>(pipeline::FrameFlagBits::Discontinuity);
    bool woken=false;
    std::jthread reader([&]{
        engine::DeadlineWait waiter;
        const auto limit=engine::DeadlineWait::now100ns()+10000000;
        while(!woken&&engine::DeadlineWait::now100ns()<limit)woken=waiter.waitForIdleSource(event);
    });
    s.publishDecoded(raw,packet,info);packet.sequence=2;packet.flags=0;s.publishDecoded(raw,packet,info);
    reader.join();
    if(!woken)throw std::runtime_error("real mailbox waiter did not wake on republish");
    if(s.read(out,&frame)!=SourceReadStatus::Frame||out.sequence!=4||out.sourceEpoch!=(uint64_t(1)<<32)||!pipeline::hasFrameFlag(out.flags,pipeline::FrameFlagBits::Discontinuity))throw std::runtime_error("reconnect keeps application sequence and pending clock reset across mailbox overwrite");
    s.publishDecoded(raw,packet,info);av_frame_free(&raw);
    if(WaitForSingleObject(event,0)!=WAIT_OBJECT_0)throw std::runtime_error("pending mailbox event before close");
    s.close();
    if(WaitForSingleObject(event,0)!=WAIT_TIMEOUT)throw std::runtime_error("closed mailbox event");
}

static bool compareFrameWake() {
    using Wait = engine::DeadlineWait;
    constexpr uint64_t frames = 180;
    const auto measure = [&](bool useEvent) {
        RemotePlaySessionSource source(useEvent);
        source.started_ = true;
        if (useEvent && !source.frameEvent()) throw std::runtime_error("mailbox event unavailable");
        const auto freeFrame = [](AVFrame* frame) { av_frame_free(&frame); };
        std::unique_ptr<AVFrame, decltype(freeFrame)> raw(av_frame_alloc(), freeFrame);
        if (!raw) throw std::bad_alloc();
        raw->width = 16;
        raw->height = 16;
        raw->format = AV_PIX_FMT_YUV420P;
        if (av_frame_get_buffer(raw.get(), 32) < 0) throw std::bad_alloc();

        Wait waiter;
        std::unique_ptr<void, decltype(&CloseHandle)> producerTimer(
            CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS), &CloseHandle);
        if (!producerTimer) throw std::runtime_error("high resolution source pacing timer unavailable");
        const auto start = Wait::now100ns();
        ULONG64 cyclesBefore = 0, cyclesAfter = 0;
        if (!QueryThreadCycleTime(GetCurrentThread(), &cyclesBefore)) throw std::runtime_error("cannot sample consumer CPU cycles");
        std::jthread producer([&] {
            constexpr std::array cadence{16667, 13334, 19999, 16667};
            SourceInfo info;
            pipeline::FramePacket packet;
            auto next=Wait::now100ns();
            for (uint64_t index = 0; index < frames; ++index) {
                next+=int64_t(cadence[index % cadence.size()])*10;
                LARGE_INTEGER due;
                due.QuadPart=-std::max<LONGLONG>(1,next-Wait::now100ns());
                if(!SetWaitableTimer(producerTimer.get(),&due,0,nullptr,nullptr,FALSE)||
                   WaitForSingleObject(producerTimer.get(),250)!=WAIT_OBJECT_0)return;
                packet.decodedHost100ns = Wait::now100ns();
                source.publishDecoded(raw.get(), packet, info);
            }
        });
        pipeline::FramePacket packet;
        std::vector<int64_t> latencies;
        latencies.reserve(frames);
        uint64_t polls = 0;
        // Compare the original 1 ms timer with the real PS5 idle-frame wait.
        while (packet.sequence < frames && Wait::now100ns() - start < 90000000) {
            if (source.read(packet, nullptr) == SourceReadStatus::Frame) {
                latencies.push_back(Wait::now100ns() - packet.decodedHost100ns);
                continue;
            }
            ++polls;
            if(useEvent)waiter.waitForIdleSource(source.frameEvent());
            else waiter.slice(1.0);
        }
        const double elapsedMs = double(Wait::now100ns() - start) / 10000.0;
        if (!QueryThreadCycleTime(GetCurrentThread(), &cyclesAfter)) throw std::runtime_error("cannot sample consumer CPU cycles");
        producer.join();
        if (latencies.empty()) return false;
        std::ranges::sort(latencies);
        const auto percentileUs = [&](size_t percent) {
            return double(latencies[(latencies.size() * percent - 1) / 100]) / 10.0;
        };
        const uint64_t overwritten = source.skipped();
        std::cout << "FRAME_WAKE mode=" << (useEvent ? "event" : "poll") << " frames=" << latencies.size()
                  << " overwritten=" << overwritten << " elapsedMs=" << elapsedMs << " timerWaits=" << polls
                  << " cycles=" << cyclesAfter - cyclesBefore << " wakeP50Us=" << percentileUs(50)
                  << " wakeP95Us=" << percentileUs(95) << '\n';
        return packet.sequence == frames && latencies.size() + overwritten == frames;
    };
    bool ok = true;
    for (const bool event : {false, true, true, false}) ok &= measure(event);
    RemotePlaySessionSource idle(true);
    if(!idle.frameEvent())return false;
    Wait waiter;
    double largestIdleWaitMs=0;
    for(unsigned attempt=0;attempt<16;++attempt){
        // A stop without another frame is noticed on this bounded timer.
        const auto before=Wait::now100ns();
        ok&=!waiter.waitForIdleSource(idle.frameEvent());
        largestIdleWaitMs=std::max(largestIdleWaitMs,double(Wait::now100ns()-before)/10000.0);
    }
    std::cout<<"FRAME_WAKE_IDLE_NO_FRAME waits=16 maxMs="<<largestIdleWaitMs<<'\n';
    ok&=largestIdleWaitMs<30.0;
    return ok;
}
static void aimDispatchTrace() {
    RemotePlaySessionSource source;
    const auto sweep = remoteplay::monotonic100ns();
    remoteplay::ControllerState full;
    full.inputActive = true;
    full.rightX = 32767;
    auto neutral = full;
    neutral.rightX = 0;
    source.controller(full, sweep);
    source.controller(neutral, sweep);
    RemotePlaySessionSource::AimDelivery delivery;
    const auto read = [&] { return source.takeControllerLocked(remoteplay::monotonic100ns(), &delivery); };
    if (read() != neutral || delivery.sweep != sweep || delivery.overwrittenX != 1
        || delivery.overwrittenFullX != 1)
        throw std::runtime_error("coalesced near-full aim sample was not attributed to its sweep");
    if (read() != neutral || delivery.sweep != sweep || delivery.overwrittenX)
        throw std::runtime_error("repeated controller submission counted coalescing twice");
    source.controller(full, sweep);
    if (read() != full || delivery.sweep != sweep || delivery.overwrittenX)
        throw std::runtime_error("ordinary aim sample was reported as coalesced");
    source.controller({});
    if (read() != remoteplay::ControllerState{} || delivery.sweep)
        throw std::runtime_error("focus loss kept a stale sweep ID");
    std::cout << "AIM_DISPATCH_TRACE coalescing, repeated state and focus release passed\n";
}
static void timestampedMouseAim() {
    using namespace remoteplay;
    constexpr HostTime ms = 10'000, start = 10'000'000;
    const auto require = [](bool ok, const char* message) { if (!ok) throw std::runtime_error(message); };
    // Drive the normal UI mapper, mailbox and 4 ms owner. Raw Input is allowed
    // to arrive after the most recent UI poll and before the next owner tick.
    for (const auto [shortGap,longGap] : {std::pair{8,8}, {12,12}, {16,16}, {24,24}, {12,20}, {1,1}, {1,3}}) {
        for (const bool jitter : {false, true}) {
            ui::Ps5KeyboardMouse mouse;
            RemotePlaySessionSource session;
            mouse.beginRawMouse();
            mouse.setMouseStartPercent(0);
            mouse.setAimSpeedPercent(170);
            mouse.mouseButton(3,true);
            int low = 32767, high = 0, nextRaw = 0, nRaw = 0, nextPoll = 0, nPoll = 0, nextSend = 0, nSend = 0;
            int lastRaw = 0, lastMoving = 0;
            for (int t = 0; t < 950; ++t) {
                const auto stamp = start + t * ms;
                if (t == nextRaw && t < 900) {
                    // The 1/3 ms case represents constant sub-cap hand speed
                    // with reports containing different amounts of travel.
                    const int counts = shortGap > 1 ? 1 : longGap == 1 ? 8 : 2 * std::max(1,t-lastRaw);
                    mouse.mouseMove(counts,0,stamp);
                    nextRaw += (++nRaw % 2) ? shortGap : longGap;
                    lastRaw = t;
                }
                if (t == nextPoll) {
                    ui::Ps5KeyboardMouse::MouseMotion motion;
                    const auto pad = mouse.sample(.008, &motion,stamp);
                    require(motion.lookDelta && motion.lookDelta->rawMouse, "capture did not connect raw aim");
                    session.queueControllerLocked(pad,0,&*motion.lookDelta,stamp);
                    nextPoll += jitter ? (++nPoll % 2 ? 5 : 11) : 8;
                }
                if (t != nextSend) continue;
                const auto pad = session.takeControllerLocked(stamp);
                require(pad.l2 && !pad.rightY, "raw aim lost L2 or introduced vertical drift");
                if (t >= 100 && t < 900) {
                    low = std::min(low,int(pad.rightX));
                    high = std::max(high,int(pad.rightX));
                }
                if (pad.rightX) lastMoving = t;
                nextSend += jitter ? (++nSend % 2 ? 3 : 5) : 4;
            }
            require(low > 0 && high-low <= 2, "steady raw aim pulsed or went neutral between reports");
            require(longGap != 1 || low == 32767, "fast raw sweep lost full stick");
            const int stopBound = shortGap == 1 ? 9 : shortGap == longGap ? shortGap-1 : 24;
            require(lastMoving-lastRaw <= stopBound, "raw aim coasted after stopping");
            std::cout << "RAW_AIM intervals=" << shortGap << "/" << longGap << " jitter=" << jitter
                      << " stick=" << low << ".." << high << " lastMovingMs=" << lastMoving-lastRaw << '\n';
        }
    }
    ui::Ps5KeyboardMouse mouse;
    mouse.beginRawMouse();
    mouse.setMouseStartPercent(0);
    mouse.mouseButton(3,true);
    RemotePlaySessionSource session;
    ui::Ps5KeyboardMouse::MouseMotion motion;
    const auto poll = [&](HostTime now) {
        auto pad = mouse.sample(.008,&motion,now);
        session.queueControllerLocked(pad,0,motion.lookDelta ? &*motion.lookDelta : nullptr,now);
    };
    poll(start);
    session.takeControllerLocked(start);
    mouse.mouseMove(1,1,start+ms);
    const auto diag = session.takeControllerLocked(start+4*ms);
    require(diag.rightX > 0 && diag.rightX == diag.rightY, "diagonal raw movement waited for a UI poll");
    mouse.mouseMove(-1,-1,start+5*ms);
    require(session.takeControllerLocked(start+8*ms).rightX < 0, "direction reversal replayed old aim");
    mouse.mouseButton(3,false);
    require(!session.takeControllerLocked(start+12*ms).rightX, "L2 release left stale aim");
    mouse.key(VK_F6,true);
    poll(start+16*ms);
    require(!motion.lookDelta->rawMouse && !session.takeControllerLocked(start+16*ms).rightY, "vehicle inherited raw aim");
    mouse.reset();
    session.queueControllerLocked({},0,nullptr,start+20*ms);
    require(session.takeControllerLocked(start+20*ms) == ControllerState{}, "focus loss left active aim");
}

static void timestampedWalkAndMap() {
    using namespace remoteplay;
    constexpr HostTime ms = 10'000, start = 10'000'000;
    const auto require = [](bool ok, const char* what) { if (!ok) throw std::runtime_error(what); };
    for (bool map : {false, true}) {
        ui::Ps5KeyboardMouse mouse;
        RemotePlaySessionSource session;
        mouse.beginRawMouse();
        mouse.lookCurve = ui::Ps5MouseDefaults::lookCurve;
        mouse.setMouseStartPercent(0);
        mouse.setLookSpeedPercent(300);
        auto poll = [&](int t, double seconds) {
            ui::Ps5KeyboardMouse::MouseMotion motion;
            const auto now = start + t*ms;
            auto pad = mouse.sample(seconds, &motion, now);
            session.queueControllerLocked(pad, 0, motion.lookDelta ? &*motion.lookDelta : nullptr, now);
        };
        if (map) {
            mouse.key('M',true);
            mouse.key('M',false);
            for (int i=0;i<100;++i) mouse.sample(.008);
            require(mouse.mapMenu(), "did not enter map");
        }
        mouse.key('W',true);
        int raw = 0, pollAt = 0, lastPoll = -8, send = 0;
        int n = 0, polls = 0, sends = 0;
        int low = 32767, high = 0;
        // Constant average displacement with 12/20 ms HID intervals, 5/11 ms
        // UI polls and 3/5 ms owner ticks. Check the actual outgoing axes.
        for (int t=0;t<380;++t) {
            if (t==raw && t<320) {
                mouse.mouseMove(1,0,start+t*ms);
                raw += ++n%2 ? 12 : 20;
            }
            if (t==pollAt) {
                poll(t,(t-lastPoll)*.001);
                lastPoll=t;
                pollAt += ++polls%2 ? 5 : 11;
            }
            if (t!=send) continue;
            const auto pad=session.takeControllerLocked(start+t*ms);
            const int axis=map ? pad.leftX : pad.rightX;
            if (map) require(pad.buttons==ControllerState::Up && !pad.rightX && !pad.leftY,
                             "map pan consumed menu input or moved the camera");
            else require(pad.leftY==-32767 && !pad.rightY, "walk pan affected player movement");
            if (t>=64 && t<320) { low=std::min(low,axis); high=std::max(high,axis); }
            if (t>=344) require(!axis,"mouse continued after the bounded stop");
            send += ++sends%2 ? 3 : 5;
        }
        const double speed=1000.0/16.0;
        const double walkStick=mouse.lookCurve.deflection(.06*speed,0);
        if (map) require(low >= .174*32767 && high <= .178*32767, "slow map drag exceeded fine placement range");
        else require(std::abs(low-32767*walkStick)<2, "steady walking response lost calibration");
        require(high-low<=1, "steady fine movement varied with the send clock");
        mouse.mouseMove(-1,0,start+380*ms);
        auto pad=session.takeControllerLocked(start+380*ms);
        require((map ? pad.leftX : pad.rightX)<0, "reversal waited for a UI poll");
        if (map) {
            mouse.scroll(WHEEL_DELTA);
            poll(384,.008);
            pad=session.takeControllerLocked(start+384*ms);
            require(pad.r2==255 && pad.leftX<0 && !pad.rightX,"map pan interrupted wheel zoom");
            mouse.key(VK_ESCAPE,true);
            poll(392,.008);
            pad=session.takeControllerLocked(start+392*ms);
            require(pad.buttons==ControllerState::Circle && !pad.leftX && !pad.rightX && !pad.r2,
                    "closing map replayed mouse or zoom input");
        } else {
            mouse.mouseButton(3,true);
            mouse.mouseMove(1,0,start+384*ms);
            require(!session.takeControllerLocked(start+384*ms).rightX,"new aim input leaked into walking");
            poll(388,.008);
            pad=session.takeControllerLocked(start+388*ms);
            require(pad.l2 && pad.rightX>0,"walking masked new aim input");
        }
        session.queueControllerLocked({},0,nullptr,start+400*ms);
        require(session.takeControllerLocked(start+400*ms)==ControllerState{},"focus loss retained mouse movement");
    }
    // Without timestamped capture the mapper submits the UI sample directly.
    // Its left stick must have the same response, including after a reversal.
    ui::Ps5KeyboardMouse mouse;
    mouse.key('M',true);
    mouse.key('M',false);
    for (int i=0;i<100;++i) mouse.sample(.008);
    for (int direction : {1,-1}) {
        mouse.mouseMove(direction,0);
        const auto pad=mouse.sample(.024);
        const double stick=direction*pad.leftX/32767.0;
        require(stick>.17 && stick<.175 && !pad.leftY && !pad.rightX,"fine map pan outside precision range");
        require(!mouse.sample(.024).leftX,"stationary map retained its starting push");
    }
    const auto& look=ui::Ps5MouseDefaults::lookCurve;
    int previous=0;
    for (int speed=1;speed<=3600;++speed) {
        const auto [x,y]=MouseLookDelta::mapPan(look,speed,0);
        require(x>=previous && y==0,"map response fell while hand speed increased");
        if (speed>1 && speed<=625)
            require(x-previous<=.0017*32767,"map pan gain jumped between adjacent hand speeds");
        previous=x;
        if (speed>=1100) {
            for (double gain : {1.0,.75,.25,0.0}) {
                const int expected=int(std::lround(32767*std::min(speed*gain/1100,1.0)));
                require(std::abs(MouseLookDelta::mapPan(look,speed,0,gain).first-expected)<=1,
                        "fast map movement lost its full stick or release");
            }
        }
    }
    const auto [x,y]=MouseLookDelta::mapPan(look,-30,40);
    require(x<0 && y>0 && std::abs(4*x+3*y)<=4,"map startup compensation changed diagonal direction");
    const int slower=MouseLookDelta::mapPan(look,40,0).first;
    const int faster=MouseLookDelta::mapPan(look,80,0).first;
    require(faster>slower && faster-slower<.01*32767, "small speed changes disturb fine map placement");
    // Exercise both the UI-only path and the owner with two different F2
    // calibrations. Low-speed tests alone cannot catch a missing curve at
    // the mailbox because map micro-adjustments have an independent response.
    mouse.setMouseStartPercent(0);
    for (const auto& profile : {look, MouseLookCurve{}}) {
        mouse.lookCurve=profile;
        mouse.beginRawMouse();
        RemotePlaySessionSource session;
        ui::Ps5KeyboardMouse::MouseMotion motion;
        const int expected=int(std::lround(32767*profile.deflection(625.0/1100*profile.rates.back(),0)));
        for (int i=0;i<12;++i) {
            const auto now=start+i*8*ms;
            mouse.mouseMove(5,0,now);
            const auto preview=mouse.sample(.008,&motion,now);
            require(std::abs(preview.leftX-expected)<=1 && motion.lookDelta,"map preview lost walking calibration");
            session.queueControllerLocked(preview,0,&*motion.lookDelta,now);
            const auto sent=session.takeControllerLocked(now);
            if (i>=4) require(std::abs(sent.leftX-expected)<=1 && !sent.rightX,"map owner lost walking calibration");
        }
    }
    std::cout << "RAW_WALK_MAP calibrated speed, menu input, mode and focus transitions passed\n";
}

static void mapDirectionChanges() {
    using namespace remoteplay;
    constexpr HostTime ms=10'000, start=10'000'000;
    for (const bool diagonal : {false,true}) {
        for (const int period : {4,8,16}) {
            ui::Ps5KeyboardMouse mouse;
            RemotePlaySessionSource session;
            mouse.setMouseStartPercent(0);
            mouse.lookCurve=ui::Ps5MouseDefaults::lookCurve;
            mouse.beginRawMouse();
            mouse.key('M',true);
            mouse.key('M',false);
            for (int n=0;n<100;++n) mouse.sample(.008);
            int before=0;
            for (int t=0;t<=160;t++) {
                const auto stamp=start+t*ms;
                // Each direction moves one count per period. The two reports
                // either side of the turn are just 1 ms apart.
                const int dx=t<96 ? int((t+1)%period==0) : -int((t-96)%period==0);
                if (dx) mouse.mouseMove(dx,diagonal?dx:0,stamp);
                if (t%8==0) {
                    ui::Ps5KeyboardMouse::MouseMotion motion;
                    const auto pad=mouse.sample(.008,&motion,stamp);
                    session.queueControllerLocked(pad,0,&*motion.lookDelta,stamp);
                }
                if (t%4) continue;
                const auto sent=session.takeControllerLocked(stamp);
                if (t==92) before=sent.leftX;
                if (t>=96 && (before<=0 || std::abs(int(sent.leftX)+before)>1
                    || sent.leftY!=(diagonal?sent.leftX:0) || sent.rightX || sent.rightY))
                    throw std::runtime_error("map reversal spiked, went neutral or lost its direction");
            }
        }
    }
    MouseAim bend;
    for (int t=0;t<=24;t+=2)
        bend.move(1,t==24?1:0,start+t*ms,MouseAim::Motion::Map);
    bend.move(0,-1,start+25*ms,MouseAim::Motion::Map);
    if (bend.velocity(start+25*ms).x<250)
        throw std::runtime_error("lateral count on a shallow map turn erased forward movement");
    MouseAim repeated;
    for (int t=0;t<=64;t+=16) repeated.move(1,0,start+t*ms,MouseAim::Motion::Map);
    for (int t=65;t<72;++t) {
        const int sign=t%2?-1:1;
        repeated.move(sign,0,start+t*ms,MouseAim::Motion::Map);
        const auto velocity=repeated.velocity(start+t*ms);
        if (std::abs(velocity.x-sign*62.5)>.01 || velocity.gain!=1.0)
            throw std::runtime_error("successive one-count reversals invented a fast map drag");
    }
    // One-count reports 28–40 ms apart represent a continuous, very slow
    // drag. The owner can send many times between those reports.
    for (const auto [period,jitter] : {std::pair{32,0}, {32,4}, {40,0}, {40,4}}) {
        MouseAim sparse;
        int next=0, count=0, last=0;
        for (int t=0;t<=400;++t) {
            if (t==next) {
                sparse.move(1,0,start+t*ms,MouseAim::Motion::Map);
                last=t;
                next+=period-(++count%2 ? jitter : 0);
            }
            if (t>=160) {
                const auto v=sparse.velocity(start+t*ms);
                const double expected=2000.0/(2*period-jitter);
                if (v.gain!=1.0 || std::abs(v.x-expected)>.01 || v.y!=0)
                    throw std::runtime_error("sparse map drag pulsed or changed speed between reports");
            }
        }
        if (sparse.velocity(start+(last+period)*ms).gain!=0)
            throw std::runtime_error("sparse map drag outlasted its measured cadence");
        sparse.move(-1,0,start+(last+1)*ms,MouseAim::Motion::Map);
        for (int t=1; t<=period; ++t) {
            const auto v=sparse.velocity(start+(last+t)*ms);
            if (v.x>=0 || v.gain!=1.0)
                throw std::runtime_error("sparse map reversal lost the next report's deadline");
        }
        sparse.move(1,0,start+(last+72)*ms,MouseAim::Motion::Map);
        if (sparse.velocity(start+(last+72)*ms).x<=0 || sparse.velocity(start+(last+92)*ms).gain!=0)
            throw std::runtime_error("isolated map tap inherited the slow drag's direction or release");
    }
    std::cout << "MAP_TURNS cardinal/diagonal reversal and shallow bend passed\n";
}

static void mouseLookLatePoll(bool driving, bool delayReports) {
    using Sender = remoteplay::MouseLookSender;
    ui::Ps5KeyboardMouse mapper;
    mapper.beginRawMouse();
    mapper.setLookSpeedPercent(300);
    mapper.setMouseStartPercent(0);
    mapper.lookCurve = ui::Ps5MouseDefaults::lookCurve;
    mapper.restoreDrivingMode(driving);
    Sender current, polledOnly;
    int nextPoll = 0, previousPoll = -4, queued = 0, bridged = 0;
    int lastMotion = 0, baselineLastMotion = 0, firstReverse = -1, baselineReverse = -1;
    double travel = 0, originalTravel = 0;
    for (int ms = 0; ms < 690; ++ms) {
        const auto now = 10'000'000LL + ms*10'000LL;
        const auto inStall = [](int t) { return t%64 >= 24 && t%64 < 34; };
        if (ms >= 67 && ms < 584) queued += ms < 322 ? 2 : -2;
        if (queued && !(delayReports && inStall(ms))) {
            mapper.mouseMove(queued,0,now);
            queued = 0;
        }
        if (ms == nextPoll) {
            ui::Ps5KeyboardMouse::MouseMotion motion;
            mapper.sample((ms-previousPoll)*.001,&motion,now);
            auto batch = motion.lookDelta.value();
            current.add(batch,now);
            batch.unpolledLook.reset();
            polledOnly.add(batch,now);
            previousPoll = ms;
            nextPoll += 4;
            if (inStall(nextPoll)) nextPoll += 34-nextPoll%64;
        }
        if (ms%4) continue;
        const auto a = current.sample(now), b = polledOnly.sample(now);
        if (ms >= 147 && ms < 312 && !b.x) {
            if (!delayReports && a.x <= 0) throw std::runtime_error("dense swipe went neutral during a late poll");
            if (a.x > 0) ++bridged;
        }
        if (delayReports && (a.x != b.x || a.y != b.y))
            throw std::runtime_error("missing raw reports must not extend a swipe");
        if (a.x) lastMotion = ms;
        if (b.x) baselineLastMotion = ms;
        if (firstReverse < 0 && a.x < 0) firstReverse = ms;
        if (baselineReverse < 0 && b.x < 0) baselineReverse = ms;
        travel += a.rate*.004;
        originalTravel += b.rate*.004;
    }
    if ((!delayReports && !bridged) || std::abs(travel-originalTravel) > 1e-7 ||
        firstReverse != baselineReverse || lastMotion != baselineLastMotion)
        throw std::runtime_error("late poll changed the turn budget, reversal, or final release");
}

static void mouseLookDispatch() {
    using Sender = remoteplay::MouseLookSender;
    using Pad = remoteplay::ControllerState;
    const auto tick = Sender::tick;
    const auto start = (remoteplay::monotonic100ns() / tick + 1) * tick;
    const auto require = [](bool ok, const char* what) {
        if (!ok) { std::cerr << what << '\n'; throw std::runtime_error(what); }
    };
    const remoteplay::MouseLookCurve measuredCurve{{15.5, 85.4, 288.2}, std::array{0.0, .71, 1.67, 3.60, 6.00}};
    // Real 1 kHz mouse reports, 4 ms producer polls and a separate 4 ms sender.
    // The reversal leaves the final moving poll halfway through a playback window.
    for (bool driving : {false, true}) {
        mouseLookLatePoll(driving,false);
        mouseLookLatePoll(driving,true);
        ui::Ps5KeyboardMouse mapper;
        mapper.beginRawMouse();
        mapper.setMouseStartPercent(0);
        mapper.setLookSpeedPercent(300);
        mapper.lookCurve = ui::Ps5MouseDefaults::lookCurve;
        mapper.restoreDrivingMode(driving);
        Sender sender;
        for (int ms = 0; ms <= 920; ++ms) {
            const auto now = start + ms * 10'000LL;
            if (ms < 872) mapper.mouseMove(ms < 528 ? 2 : -2, 0, now);
            if (ms % 4) continue;
            ui::Ps5KeyboardMouse::MouseMotion motion;
            mapper.sample(.004, &motion, now);
            require(motion.lookDelta.has_value(), "missing free-look subscription");
            sender.add(*motion.lookDelta, now);
            const auto output = sender.sample(now);
            if (ms == 532) require(output.x < 0, "4 ms reversal held the old direction");
            if (ms >= 880) require(output.x == 0, "4 ms free look replayed a stopped swipe");
        }
    }
    // A delayed first send still closes on the same 4 ms grid. The
    // release may be shorter, but the sub-cap travel must be preserved.
    for (const auto mode : {remoteplay::MouseLookMode::OnFoot, remoteplay::MouseLookMode::Vehicle,
                            remoteplay::MouseLookMode::Aim}) {
        for (const auto firstOffset : {0, 16'000, 30'000}) {
            Sender sender;
            remoteplay::MouseLookDelta move;
            move.mode = mode;
            move.xTravel = mode == remoteplay::MouseLookMode::Aim ? .00036 : .06;
            move.inputSeconds = .008;
            move.smoothPrecision = false;
            sender.add(move, start + firstOffset);
            const auto first = sender.sample(start + firstOffset);
            const auto second = sender.sample(start + tick + 9'000);
            const auto end = sender.sample(start + 2*tick);
            const double travel = (first.rate * (tick + 9'000 - firstOffset) + second.rate * (tick - 9'000)) / 1e7;
            require(std::abs(travel - move.xTravel) < 1e-9, "late first send dropped sub-cap travel");
            require(!end.x && !end.y, "late first send extended a sub-cap stop");
        }
    }
    for (const bool driving : {false, true}) {
        RemotePlaySessionSource session;
        ui::Ps5KeyboardMouse mouse;
        if (driving) { mouse.key(VK_F6,true); mouse.key(VK_F6,false); }
        auto now = start;
        const auto poll = [&] {
            ui::Ps5KeyboardMouse::MouseMotion motion;
            const auto pad = mouse.sample(.008, &motion);
            session.queueControllerLocked(pad, 0, motion.lookDelta ? &*motion.lookDelta : nullptr, now);
            return session.takeControllerLocked(now);
        };
        mouse.mouseMove(30,5);
        require(poll().rightX > 0, "expected a pending camera move before H");
        mouse.key('H',true);
        for (int i=0; i<250; ++i) {
            now += 2*tick;
            mouse.mouseMove(12,-4);
            const auto pad = poll();
            require(pad.leftX == 32767 && pad.rightX == -32767 && !pad.leftY && !pad.rightY
                    && !pad.buttons && !pad.l2 && !pad.r2, "H did not hold just the two inward axes");
            require(session.takeControllerLocked(now+tick) == pad, "H was released between UI ticks");
        }
        mouse.key('H',false);
        now += 2*tick;
        const auto released = poll();
        require(!released.leftX && !released.rightX && !released.rightY, "H replayed mouse motion on release");
        mouse.mouseMove(-3,1);
        now += 2*tick;
        require(poll().rightX < 0, "releasing H did not restore mouse look");
        mouse.key('H',true);
        mouse.key(VK_F6,true);
        now += 2*tick;
        require(!poll().leftX, "switching mode left H held");
        mouse.key('H',false);
        mouse.key('H',true);
        now += 2*tick;
        require(poll().leftX == 32767, "fresh H did not re-engage");
        mouse.reset();
        session.queueControllerLocked({},0,nullptr,now+tick);
        require(session.takeControllerLocked(now+tick) == Pad{}, "focus loss kept H active");
    }
    for (const int compensation : {0, 14, 30}) {
        RemotePlaySessionSource session;
        ui::Ps5KeyboardMouse mouse;
        mouse.setLookSpeedPercent(300);
        mouse.setMouseStartPercent(compensation);
        const auto enqueue = [&](int x, int y, double seconds) {
            mouse.mouseMove(x, y);
            ui::Ps5KeyboardMouse::MouseMotion motion;
            const auto pad = mouse.sample(seconds, &motion);
            session.controller(pad, start, motion.lookDelta ? &*motion.lookDelta : nullptr);
        };
        RemotePlaySessionSource::AimDelivery info;
        const auto read = [&](remoteplay::HostTime t) { return session.takeControllerLocked(t, &info); };
        enqueue(1, 0, .0131);  // recorded lost pulse: neutral arrived before the owner read it
        enqueue(0, 0, .0013);
        auto pad = read(start);
        require(pad.rightX > 0 && pad.rightY == 0 && info.overwrittenX == 0, "single count overwritten");
        require(std::abs(info.requestedDegrees - .06) < 1e-10, "wrong single-count target");
        const double firstRate = info.lookRate;
        pad = read(start + 51'000); // delayed intermediate send
        require(pad.rightX > 0 && info.requestedDegrees == 0, "mouse displacement consumed twice");
        const double angle = firstRate * .0051 + info.lookRate * .0029;
        require(std::abs(angle - .06) < 1e-9, "single count modeled angle depends on producer jitter");
        require(read(start + 2*tick).rightX == 0 && read(start + 3*tick).rightX == 0, "mouse stop replayed");

        enqueue(1, -1, .004);
        enqueue(2, -2, .012);
        pad = read(start + 4*tick);
        require(pad.rightX == -pad.rightY && pad.rightX > 0 &&
                std::abs(info.requestedDegrees - .18*std::sqrt(2.)) < 1e-9, "coalesced diagonal displacement");
        enqueue(-1, 0, .008);
        require(read(start + 5*tick).rightX < 0, "reversal delayed behind previous direction");
        session.controller({});
        require(read(start + 6*tick) == Pad{}, "capture loss kept active mouse motion");
        enqueue(6, 0, .008);
        session.controller({});
        require(read(start + 7*tick) == Pad{}, "capture loss kept unsent mouse motion");
        enqueue(2, 0, .008);
        mouse.mouseButton(3, true);
        enqueue(0, 0, .008);
        require(read(start + 8*tick).rightX == 0, "entering aim replayed free-look movement");
    }
    {
        RemotePlaySessionSource session;
        ui::Ps5KeyboardMouse mouse;
        mouse.setMouseStartPercent(0);
        remoteplay::MouseLookDelta aim;
        aim.mode = remoteplay::MouseLookMode::Aim;
        const double oneCountRate = .0003625 / .008;
        const double microAt145 = aim.stickForRate(oneCountRate);
        aim.smoothPrecision = false;
        require(microAt145 > .21 && microAt145 < .22 && aim.stickForRate(oneCountRate) < .18,
                "aim precision toggle did not select the expected fine response");
        aim.smoothPrecision = true;
        double previous = 0;
        for (int i = 1; i <= 1000; ++i) {
            const double rate = i / 1000.0;
            const double value = aim.stickForRate(rate);
            require(value > previous && (rate < .4 || std::abs(value-rate) < 1e-12), "aim curve lost ordering or fast gain");
            previous = value;
        }
        auto calibratedAim = aim;
        calibratedAim.curve = measuredCurve;
        const double calibratedMicro = calibratedAim.stickForRate(oneCountRate);
        require(calibratedMicro > microAt145 + .005 && calibratedMicro < microAt145 + .035,
                "measured low-speed shape made micro aim too weak or too strong");
        require(calibratedAim.stickForRate(0.0) == 0.0 && calibratedAim.stickForRate(1e-7) < .001,
                "aim inherited the free-look deadzone floor");
        previous = 0;
        for (int i = 1; i <= 1000; ++i) {
            const double rate = i / 1000.0;
            const double baseline = aim.stickForRate(rate);
            const double value = calibratedAim.stickForRate(rate);
            require(value > previous && value >= baseline && (rate < .4 || value == baseline),
                    "calibrated aim folded, weakened light input or changed fast gain");
            previous = value;
        }
        calibratedAim.smoothPrecision = aim.smoothPrecision = false;
        require(calibratedAim.stickForRate(oneCountRate) == aim.stickForRate(oneCountRate),
                "aim precision switch no longer restores the original fine response");
        calibratedAim.smoothPrecision = aim.smoothPrecision = true;
        calibratedAim.startDeflection = aim.startDeflection = .14;
        require(calibratedAim.stickForRate(oneCountRate) == aim.stickForRate(oneCountRate),
                "measured aim assistance changed manual start compensation");
        const auto push = [&](int x, int y, double dt) {
            ui::Ps5KeyboardMouse::MouseMotion motion;
            mouse.mouseMove(x,y);
            auto pad = mouse.sample(dt, &motion);
            session.controller(pad,start,&motion.lookDelta.value());
        };
        const auto read = [&](int n) { return session.takeControllerLocked(start + n*tick); };
        push(18,0,.008);
        mouse.mouseButton(3,true);
        push(0,1,.013);
        push(0,0,.003);
        auto pad = read(0);
        require(!pad.l2 && !pad.rightX && !pad.rightY, "aim motion leaked across queued L2 press");
        pad = read(1);
        const auto micro = pad.rightY;
        require(pad.l2 == 255 && !pad.rightX && micro > 4 * 1024 && micro < 6 * 1024, "vertical micro aim was lost or exaggerated");
        require(read(2).rightY == micro && !read(3).rightY, "micro aim escaped its two sender ticks");
        push(1,0,.005);
        require(read(4).rightX == micro, "identical horizontal and vertical displacement had different gain");
        push(-1,0,.009);
        require(read(5).rightX == -micro, "aim reversal was delayed");
        push(400,0,.008);
        require(read(7).rightX == 32767 && !read(9).rightX, "saturated aim continued after stopping");
        push(0,2,.008);
        mouse.mouseButton(3,false);
        push(-1,0,.008);
        pad = read(10);
        require(pad.l2 && !pad.rightY && !pad.rightX, "a queued aim edge used free-look movement");
        pad = read(11);
        require(!pad.l2 && pad.rightX < 0 && !pad.rightY, "leaving aim replayed old movement");
        session.controller({});
        require(read(12) == Pad{}, "aim capture release was not neutral");
    }
    // Decode the emitted 16-bit stick independently of the sender's rate telemetry.
    const auto decodedFreeLookRate = [](double stick, bool precision) {
        if (stick >= .7) return 90 + 188 * (stick - .7) / .3;
        if (stick >= .4) return 42 + 48 * (stick - .4) / .3;
        const double y = stick / .4;
        if (!precision) return 42 * y;
        // Invert y = (t + 6*t*(1-t)) / (1 + 6*t*(1-t)) on the first segment.
        const double q = 6 * (1-y);
        return 42 * (2*y) / (1+q + std::sqrt((1+q)*(1+q) - 4*q*y));
    };
    const auto sweepAngle = [&](int countsPerReport, bool driving, bool smoothing) {
        RemotePlaySessionSource session;
        ui::Ps5KeyboardMouse mouse;
        mouse.setLookSpeedPercent(300);
        mouse.setMouseStartPercent(0);
        mouse.setPrecisionSmoothing(smoothing);
        if (driving) { mouse.key(VK_F6, true); mouse.key(VK_F6, false); mouse.key('S', true); }
        double degrees = 0;
        auto now = start;
        for (int counts = 0; counts < 24; counts += countsPerReport) {
            ui::Ps5KeyboardMouse::MouseMotion motion;
            mouse.mouseMove(countsPerReport, 0);
            const auto pad = mouse.sample(.008, &motion);
            // The queue and its mouse sender must use the same clock as the consumer.
            session.queueControllerLocked(pad, start, &motion.lookDelta.value(), now);
            for (int half = 0; half < 2; ++half) {
                const auto sent = session.takeControllerLocked(now);
                const double stick = sent.rightX / 32767.;
                degrees += decodedFreeLookRate(stick, smoothing) * .004;
                require(!driving || sent.l2 == 255, "vehicle brake lost during look");
                now += tick;
            }
        }
        for (int n = 0; smoothing && n < 4; ++n, now += tick) {
            const double stick = session.takeControllerLocked(now).rightX / 32767.0;
            require(stick >= 0 && stick <= .40, "unexpected tail after precision sweep");
            degrees += decodedFreeLookRate(stick, true) * .004;
        }
        require(session.takeControllerLocked(now).rightX == 0, "unbounded tail after distance sweep");
        return degrees;
    };
    for (bool driving : {false,true}) for (bool smoothing : {false,true}) {
        const auto slow = sweepAngle(2, driving, smoothing);
        const auto fast = sweepAngle(12, driving, smoothing);
        require(std::abs(slow - 1.44) < .001 && std::abs(fast - 1.44) < .001, "slow/fast encoded target angle mismatch");
    }
    for (const auto mode : {remoteplay::MouseLookMode::OnFoot, remoteplay::MouseLookMode::Vehicle}) {
        remoteplay::MouseLookDelta delta;
        delta.mode = mode;
        require(delta.stickForRate(0) == 0 && delta.stickForRate(.00001) < .00001,
                "uncalibrated free look added a fixed starting jump");
        const double single = delta.stickForRate(.06/.008);
        require(single > .22 && single < .23, "one-count free look did not reach its tuned range");
        double previous = 0;
        for (int n=1; n<=2800; ++n) {
            const double rate = n * .1;
            const double output = delta.stickForRate(rate);
            require(output >= previous && output <= 1, "uncalibrated free-look curve folded");
            if (rate >= 42) require(output == delta.curve.deflection(rate,0), "fast turn gain changed");
            previous = output;
        }
        delta.smoothPrecision = false;
        require(delta.stickForRate(7.5) == delta.curve.deflection(7.5,0), "precision off lost old curve");
        delta.smoothPrecision = true;
        delta.startDeflection = .14;
        require(delta.stickForRate(7.5) == delta.curve.deflection(7.5,.14), "manual compensation stacked");
        delta.startDeflection = 0;
        delta.curve.lowRates = std::array{0., 1., 3., 8., 19.};
        require(delta.stickForRate(7.5) == delta.curve.deflection(7.5,0), "F3 calibration overridden");
    }
    // Constant 4000 counts/s at 300% is 240 deg/s, below the 278 deg/s
    // game cap. A jittering producer must achieve the same steady-state
    // gain as even 8 ms reports at every phase of the 4 ms sender clock.
    for (int shortMs : {8, 7, 6, 4}) for (int phase = 0; phase < 4; ++phase) {
        Sender jitter;
        ui::Ps5KeyboardMouse mouse;
        mouse.setLookSpeedPercent(300);
        mouse.setMouseStartPercent(0);
        int gap = shortMs, next = phase + gap;
        double angle = 0;
        for (int ms = 0; ms < 2016; ++ms) {
            const auto t = start + ms * 10000LL;
            if (ms == next) {
                ui::Ps5KeyboardMouse::MouseMotion motion;
                mouse.mouseMove(gap * 4, 0);
                mouse.sample(gap / 1000., &motion);
                jitter.add(*motion.lookDelta, t);
                gap = 16-gap;
                next += gap;
            }
            if (ms % 4 == 0) {
                const auto out = jitter.sample(t);
                const double stick = out.x / 32767.;
                const double rate = stick <= .4 ? stick * 42/.4 :
                    stick <= .7 ? 42 + (stick-.4)*48/.3 : 90 + (stick-.7)*188/.3;
                if (ms >= 416) angle += rate * .004;
            }
        }
        require(std::abs(angle/1.6 - 240) < .02, "sub-cap turn travel lost under input jitter");
    }
    // Check both clocks drifting. A late release must be accounted for
    // in the remaining swipe without emitting an opposite move at rest.
    {
        Sender sender;
        remoteplay::MouseLookDelta delta;
        constexpr std::array<remoteplay::HostTime, 12> delay{16'000, 0, 0, 18'000, 4'000, 12'000,
                                                            0, 1'000, 28'000, 2'000, 7'000, 25'000};
        int inputSlot = 0, inputGap = 2;
        double expected = 0, sent = 0, heldRate = 0;
        auto last = start;
        for (int slot = 0; slot < 1012; ++slot) {
            const auto scheduled = start + slot * tick;
            if (slot == inputSlot && slot < 1000) {
                delta.inputSeconds = .004 * inputGap;
                delta.xTravel = 235 * delta.inputSeconds;
                expected += delta.xTravel;
                sender.add(delta, scheduled);
                inputGap = inputGap == 1 ? 3 : 1;
                inputSlot += inputGap;
            }
            const auto now = scheduled + delay[slot % delay.size()];
            sent += heldRate * double(now - last) / 1e7;
            const auto out = sender.sample(now);
            require(out.x >= 0, "sender jitter created an opposite movement");
            heldRate = out.rate;
            last = now;
        }
        require(!heldRate && std::abs(sent - expected) < .15, "sender jitter changed sustained swipe distance");
    }
    // Constant speed and a rising input ramp under irregular GUI polling.
    // Measure the encoded stick at the session's actual sender cadence.
    for (bool constantSpeed : {false,true}) for (int phase = 0; phase < 4; ++phase) {
        Sender ramp;
        remoteplay::MouseLookDelta move;
        constexpr std::array<int,8> intervals{8,16,4,24,4,4,8,12};
        double fractional = .32, sentTravel = 0.0, stickSteps = 0.0;
        double inputMoment = 0.0, outputMoment = 0.0;
        int previousX = 0, counts = 0, allCounts = 0, samples = 0, pauses = 0;
        int previousInput = 0, batch = phase, nextInput = phase + 1;
        for (int ms = 1; ms <= 2096; ++ms) {
            if (ms < 2000) {
                const double countsPerSecond = constantSpeed ? 1000.0 : 100.0 + 2200.0 * std::min(ms,1800) / 1800;
                fractional += countsPerSecond / 1000;
                const int whole = static_cast<int>(fractional);
                fractional -= whole;
                counts += whole;
                allCounts += whole;
            }
            const auto time = start + ms * 10000LL;
            if (ms == nextInput) {
                move.xTravel = counts * .06;
                move.inputSeconds = (ms - previousInput) / 1000.0;
                inputMoment += ms * move.xTravel;
                ramp.add(move, time);
                counts = 0;
                previousInput = ms;
                nextInput += intervals[++batch % intervals.size()];
            }
            if (ms % 4 != phase) continue;
            const auto out = ramp.sample(time);
            sentTravel += out.rate * .004;
            outputMoment += ms * out.rate * .004;
            if (ms > 80 && ms < 1850) {
                stickSteps += std::abs(out.x - previousX) / 32767.0;
                pauses += out.x == 0;
                ++samples;
            }
            if (ms >= 2056) require(out.x == 0, "medium ramp continued after stopping");
            previousX = out.x;
        }
        require(pauses == 0 && stickSteps / samples < (constantSpeed ? .061 : .050),
                "medium motion produced neutral gaps or sharp steps");
        require(std::abs(sentTravel - allCounts * .06) < .03, "medium ramp changed total travel");
        const double sendDelayMs = outputMoment / sentTravel - inputMoment / (allCounts * .06);
        require(sendDelayMs < (constantSpeed ? 15.5 : 13.3), "medium motion waited too long in the mouse sender");
    }
    // Reproduce irregular input delivery during a continuous aimed pan.
    for (const bool calibrated : {false, true}) for (const int speed : {600, 800}) for (int phase = 0; phase < 4; ++phase) {
        Sender sender;
        remoteplay::MouseLookDelta aim;
        aim.mode = remoteplay::MouseLookMode::Aim;
        if (calibrated) aim.curve = measuredCurve;
        constexpr std::array<int,8> intervals{8,16,4,22,6,4,8,12};
        double fraction = .32, requested = 0.0, delivered = 0.0, steps = 0.0;
        int buffered = 0, lastInput = 0, index = phase, nextInput = phase+1, lastX = 0, measured = 0;
        for (int ms = 1; ms <= 2056; ++ms) {
            if (ms < 2000) {
                fraction += speed / 1000.0;
                const int counts = static_cast<int>(fraction);
                fraction -= counts;
                buffered += counts;
            }
            const auto now = start + ms * 10000LL;
            if (ms == nextInput) {
                aim.xTravel = std::exchange(buffered, 0) * .0003625;
                aim.inputSeconds = (ms - lastInput) / 1000.0;
                requested += aim.xTravel;
                sender.add(aim, now);
                lastInput = ms;
                nextInput += intervals[++index % intervals.size()];
            }
            if (ms % 4 != phase) continue;
            const auto out = sender.sample(now);
            delivered += out.rate * .004;
            if (ms >= 150 && ms < 1800) {
                require(out.x > 0, "aim returned to neutral during a steady pan");
                steps += std::abs(out.x - lastX) / 32767.0;
                ++measured;
            }
            if (ms >= 2040) require(out.x == 0, "aim replayed motion after stop");
            lastX = out.x;
        }
        require(steps / measured < (speed == 600 ? .025 : .10), "aim pan had sharp stick steps");
        require(std::abs(delivered - requested) < .00001, "aim smoothing changed total sent travel");
    }
    Sender queued;
    // One count every 20 ms at 0% offset. All timings use the production 4 ms
    // sender cadence; the expected result is command travel, not game rotation.
    for (const auto mode : {remoteplay::MouseLookMode::OnFoot, remoteplay::MouseLookMode::Aim}) {
        {
            Sender steady, original;
            remoteplay::MouseLookDelta delta;
            delta.mode = mode;
            delta.xTravel = mode == remoteplay::MouseLookMode::Aim ? .0003625 : .06;
            for (int i = 0; i < 30; ++i) {
                const auto now = start + i*tick;
                if (i < 20 && i%2 == 0) {
                    delta.smoothPrecision = true; steady.add(delta, now);
                    delta.smoothPrecision = false; original.add(delta, now);
                }
                const auto current = steady.sample(now), old = original.sample(now);
                require(current.rate == old.rate && (current.x == 0) == (old.x == 0),
                        "steady fine motion acquired extra lag");
                if (mode == remoteplay::MouseLookMode::Aim)
                    require(current.x >= old.x, "precision aim weakened a steady fine movement");
            }
        }
        for (const bool smooth : {false, true}) {
            Sender fine;
            remoteplay::MouseLookDelta delta;
            delta.mode = mode;
            delta.smoothPrecision = smooth;
            const double travel = mode == remoteplay::MouseLookMode::Aim ? .0003625 : .06;
            double total = 0;
            int pauses = 0;
            for (int i = 0; i < 210; ++i) {
                const auto now = start + i*tick;
                if (i < 200 && i%5 == 0) {
                    delta.xTravel = travel;
                    fine.add(delta,now);
                }
                const auto out = fine.sample(now);
                total += out.rate * .004;
                if (i > 12 && i < 195 && !out.x) ++pauses;
                if (i >= 203) require(!out.x, "precision motion replayed after its maximum tail");
            }
            require(std::abs(total - 40*travel) < 1e-8, "precision smoothing lost below-cap travel");
            require(smooth ? pauses == 0 : pauses > 80, "precision smoothing did not bridge sparse counts");
        }
        for (const bool turnUp : {false,true}) {
            Sender fine;
            remoteplay::MouseLookDelta delta;
            delta.mode = mode;
            delta.xTravel = mode == remoteplay::MouseLookMode::Aim ? .0003625 : .06;
            fine.add(delta,start);
            fine.sample(start);
            delta.xTravel *= 2; // uneven second sample actually puts travel in the filter
            fine.add(delta,start+2*tick);
            fine.sample(start+2*tick);
            if (turnUp) { delta.yTravel = delta.xTravel; delta.xTravel = 0; }
            else delta.xTravel *= -1;
            fine.add(delta,start+3*tick);
            const auto out = fine.sample(start+3*tick);
            require(turnUp ? out.x == 0 && out.y > 0 : out.x < 0 && out.y == 0,
                    "old precision travel leaked into a new direction");
            require(!fine.sample(start+5*tick).rate, "reversal kept deferred precision travel");
        }
    }
    remoteplay::MouseLookDelta large{4., 0.};
    large.inputSeconds = .016;
    queued.add(large, start);
    require(queued.sample(start).x == 32767, "16 ms turn failed to reach full stick");
    require(queued.sample(start+2*tick).x > 0, "valid turn clipped by output window");
    require(queued.sample(start+4*tick).x == 0, "turn continued beyond bounded tail");
    queued = {};
    queued.add(large, start);
    queued.sample(start);
    queued.add({-.06,0.}, start+tick);
    require(queued.sample(start+tick).x < 0 && queued.sample(start+3*tick).x == 0,
            "reversal replayed saturated travel");

    ui::Ps5LowLookCalibration calibration;
    ui::Ps5LookCurve base;
    double time = 1;
    calibration.begin(base,time);
    using LowResult = ui::Ps5LowLookCalibration::Result;
    require(calibration.mark(time,true) == LowResult::Wait, "stationary reference accepted");
    for (double target : {42., 0., 0., 3., 8., 19.}) {
        calibration.mark(++time,false);
        if (!target) { time += 2.5; calibration.mark(time,true); }
        else {
            calibration.mark(++time,false);
            time += 42./target;
            calibration.mark(time,false);
        }
    }
    const auto& measured = calibration.measured;
    require(!calibration.active() && measured.valid() && measured.lowRates.has_value(), "low calibration failed");
    require(measured.deflection(0,0) == 0 && std::abs(measured.deflection(.00001,0)-.15)<.001,
            "measured stationary threshold lost at zero extra compensation");
    for (unsigned i=2; i<5; ++i)
        require(std::abs(measured.deflection((*measured.lowRates)[i],0)-measured.lowStick[i])<1e-8,
                "curve misses an observed low-speed anchor");
    for (double offset : {0.,.14,.30}) {
        double prev = 0;
        for (double rate = .001; rate < 280; rate += .05) {
            const auto stick = measured.deflection(rate,offset);
            require(std::isfinite(stick) && stick >= prev-1e-12 && stick <= 1, "non-monotone measured curve");
            if (rate >= 90) require(std::abs(stick-base.deflection(rate,offset))<1e-12, "fast curve changed");
            prev = stick;
        }
    }
    std::cout << "MOUSE_LOOK_REGRESSION 16 producer schedules delivered 240 deg/s; reversal, stop and measured low curve passed\n";
    Sender sender;
    remoteplay::MouseLookDelta delta{1000., 0.};
    sender.add(delta, start);
    require(sender.sample(start).x == 32767 && sender.sample(start + 2*tick).x == 0,
            "saturated mouse swipe replayed beyond the window");
    delta.xTravel = .06;
    sender.add(delta, start + 3*tick);
    require(sender.sample(start + 2'000'000).x == 0, "stale mouse displacement after stall");
    std::cout << "MOUSE_LOOK_DISPATCH single-count, jitter, signed accumulation, reversal, release, aim and cap passed\n";
}
// PS5 手柄控制 (from PR #7): the same local validation boundary as a stream, an
// owner loop that is over once the connect failed, and the shared pad queue.
// No console is contacted.
static void controlOnlyBoundary(){
    for(int i=0;i<3;++i){
        RemotePlaySessionSource s;RemotePlayConnectDesc request;
        request.controlOnly=true;request.request.host="invalid://host";
        if(s.connect(std::move(request)))throw std::runtime_error("controller-only connect must reject an invalid host");
        if(s.info().opened)throw std::runtime_error("failed controller-only connect must not report opened");
        if(!s.failed())throw std::runtime_error("failed controller-only connect must report failed");
        s.close();
        if(s.alive())throw std::runtime_error("closed controller-only session must not be alive");
    }
    RemotePlaySessionSource s;s.started_=true;
    if(s.frameEvent())throw std::runtime_error("controller-only session has no frame event");
    const auto now=remoteplay::monotonic100ns();
    remoteplay::ControllerState down;down.inputActive=true;down.buttons=remoteplay::ControllerState::Cross;
    s.controller(down);
    if(s.takeControllerLocked(now)!=down)throw std::runtime_error("controller-only pad state must pass through the shared queue");
    s.controller({});
    if(s.takeControllerLocked(now)!=remoteplay::ControllerState{})throw std::runtime_error("focus loss must neutralize the controller-only queue");
}
};
}

static void keyboardDialogueBindings() {
    using Pad = veyra::remoteplay::ControllerState;
    veyra::ui::Ps5KeyboardMouse mouse;
    for (const auto [key, choice, normal] : {std::tuple{'R', Pad::Square, Pad::Circle},
                                            std::tuple{'F', Pad::Circle, Pad::Triangle}}) {
        mouse.key(key, true, true);
        mouse.key(key, false);
        if (mouse.sample(.008).buttons != normal) throw std::runtime_error("Dialogue needs focus");
        mouse.key(VK_RBUTTON, true);
        mouse.key(key, true, false);
        mouse.key(key, true, true);
        mouse.key(key, false);
        if (mouse.sample(.008).buttons != normal) throw std::runtime_error("Do not reroute a held key");
        mouse.key(key, true, true);
        mouse.key(key, true, false);
        mouse.key(key, false);
        if (mouse.sample(.008).buttons != choice || mouse.sample(.008).buttons)
            throw std::runtime_error("A short dialogue tap must submit exactly its face button");
        mouse.key(VK_RBUTTON, false);
    }
}

static void keyboardMapBindings() {
    using Pad = veyra::remoteplay::ControllerState;
    using namespace veyra::engine::ps5prompts;
    static_assert(keyFor(Button::Triangle, Mapping::Map) == Key::F);
    veyra::ui::Ps5KeyboardMouse mouse;
    const auto expectButtons = [&](double elapsed, std::uint32_t expected, const char* message) {
        if (mouse.sample(elapsed).buttons != expected) throw std::runtime_error(message);
    };
    for (const bool driving : {false, true}) {
        mouse.restoreDrivingMode(driving);
        if (driving) {
            mouse.key('B', true);
            mouse.key('B', false);
            mouse.sample(.008);
        }
        const int previousGear = mouse.throttleGear();
        mouse.key('V', true);
        mouse.key('V', false);
        expectButtons(.008, Pad::Touchpad, "V must preserve a quick touchpad tap");
        expectButtons(.008, 0, "V must release without confirming a menu");

        mouse.key('M', true);
        if (!driving) mouse.key('M', false);
        expectButtons(.008, Pad::Options, "M must start by pressing Options");
        expectButtons(.032, Pad::Options, "M must hold Options long enough to reach the game");
        expectButtons(.022, 0, "M must release Options before confirming");
        mouse.key(VK_RETURN, true);
        mouse.key(VK_RETURN, false);
        expectButtons(.591, 0, "M must wait before pressing Cross even if Enter is tapped");
        expectButtons(.008, Pad::Cross, "M must confirm after roughly 650 ms");
        expectButtons(.079, Pad::Cross, "M must hold Cross for the game to read it");
        expectButtons(.004, 0, "M must release Cross");
        expectButtons(.500, 0, "Holding M must not repeat the shortcut");
        if (!mouse.mapMenu()) throw std::runtime_error("M must enter map controls after confirming");
        if (driving) mouse.key('M', false);

        for (const char key : {'F', 'E'}) {
            mouse.key(key, true);
            mouse.key(key, false);
            expectButtons(.008, Pad::Triangle, "A quick map interaction must send Triangle");
            expectButtons(.008, 0, "A map interaction must release after a tap");
            mouse.key(key, true);
            expectButtons(.008, Pad::Triangle, "Map interaction press missing");
            expectButtons(.008, Pad::Triangle, "Map interaction hold missing");
            mouse.key(key, false);
            expectButtons(.008, 0, "Map interaction stuck after release");
        }
        if (!mouse.mapMenu() || mouse.driving() != driving)
            throw std::runtime_error("Map interaction changed the active mode");

        mouse.setMouseStartPercent(0);
        mouse.beginRawMouse();
        mouse.mouseMove(18, -9, 100000);
        mouse.key('W', true);
        mouse.mouseButton(1, true);
        mouse.scroll(2 * WHEEL_DELTA);
        mouse.releaseCapture();
        mouse.observeUncapturedPad(Pad{.buttons = Pad::Cross}); // Waypoint selection on the physical pad.
        mouse.beginRawMouse();
        veyra::ui::Ps5KeyboardMouse::MouseMotion motion;
        const auto resumed = mouse.sample(.008, &motion, 200000);
        if (!mouse.mapMenu() || mouse.throttleGear() != previousGear ||
            resumed.buttons || resumed.leftX || resumed.leftY || resumed.rightX || resumed.rightY || resumed.l2 || resumed.r2 ||
            !motion.lookDelta || motion.lookDelta->mode != veyra::remoteplay::MouseLookMode::Map)
            throw std::runtime_error("Recapturing an open map must restore neutral map input and its gameplay context");

        mouse.mouseButton(1, true);
        mouse.mouseButton(1, false);
        const auto waypoint = mouse.sample(.008);
        if (waypoint.buttons != Pad::Cross || waypoint.r2 || waypoint.l2)
            throw std::runtime_error("A quick map click must confirm without firing or zooming");
        expectButtons(.008, 0, "A released map click must not repeat");

        mouse.key('W', true);
        mouse.key(VK_F6, true);
        mouse.mouseMove(12, -6);
        const auto mapMove = mouse.sample(.008);
        if (mapMove.leftX <= 0 || mapMove.leftY >= 0 || mapMove.rightX != 0 || mapMove.rightY != 0
            || mapMove.buttons != Pad::Up || mapMove.l2 != 0 || mapMove.r2 != 0 || mouse.driving() != driving)
            throw std::runtime_error("Map mouse motion must pan, and W must only send D-pad Up");
        mouse.key(VK_F6, false);
        mouse.key('W', false);
        mouse.key('S', true);
        mouse.key('S', false);
        const auto mapStop = mouse.sample(.008);
        if (mapStop.leftX != 0 || mapStop.leftY != 0 || mapStop.buttons != Pad::Down)
            throw std::runtime_error("Map mouse stop must center the stick, and S must send D-pad Down");

        const auto expectZoom = [&](double elapsed, int l2, int r2, const char* message) {
            const auto pad = mouse.sample(elapsed);
            if (pad.l2 != l2 || pad.r2 != r2 || pad.buttons != 0) throw std::runtime_error(message);
        };
        mouse.scroll(WHEEL_DELTA);
        expectZoom(.008, 0, 255, "Map wheel up must press only R2");
        expectZoom(.069, 0, 255, "A single map wheel step must have a readable duration");
        mouse.scroll(-WHEEL_DELTA);
        expectZoom(.008, 255, 0, "Reverse scrolling must immediately replace R2 with L2");
        expectZoom(.080, 0, 0, "Map zoom must release after the last step");

        mouse.scroll(WHEEL_DELTA);
        expectZoom(.008, 0, 255, "A new map zoom must start immediately");
        expectZoom(.096, 0, 0, "An isolated map wheel step must release without a long hold");
        mouse.scroll(WHEEL_DELTA);
        expectZoom(.008, 0, 255, "A fast repeat must restart R2 as soon as it arrives");
        expectZoom(.128, 0, 255, "Fast repeats must bridge gaps longer than the previous hold cap");
        mouse.scroll(WHEEL_DELTA);
        expectZoom(.008, 0, 255, "Repeating at the same cadence must keep R2 held");
        expectZoom(.161, 0, 0, "Stopping the wheel must release the trigger within the repeat hold");
        mouse.scroll(5 * WHEEL_DELTA);
        mouse.scroll(-WHEEL_DELTA);
        expectZoom(.008, 255, 0, "A direction change must discard earlier queued zoom steps");

        mouse.key('W', true);
        mouse.mouseButton(1, true);
        const unsigned close = driving ? VK_ESCAPE : 'M';
        mouse.key(close, true);
        expectButtons(.008, Pad::Circle, "M or Esc must exit the map with Circle");
        expectButtons(.079, Pad::Circle, "The game must have time to read the exit press");
        expectButtons(.004, 0, "Exiting the map must release Circle");
        const auto restored = mouse.sample(.008);
        if (mouse.mapMenu() || mouse.driving() != driving || mouse.throttleGear() != previousGear
            || restored.leftY != 0 || restored.r2 != 0 || restored.buttons != 0)
            throw std::runtime_error("Exiting the map must restore the old mode without carrying held keys");
        mouse.key(close, false);
        mouse.mouseButton(1, false);
        mouse.mouseButton(1, true);
        const auto fire = mouse.sample(.008);
        if (fire.buttons != (driving ? Pad::R1 : 0) || fire.r2 != (driving ? 0 : 255))
            throw std::runtime_error("A fresh click after map exit must use the gameplay binding");
        mouse.mouseButton(1, false);
        mouse.key('W', false);
        mouse.key('W', true);
        const auto gameplay = mouse.sample(.008);
        if (driving ? gameplay.r2 == 0 || gameplay.leftY != 0 : gameplay.leftY != -32767 || gameplay.r2 != 0)
            throw std::runtime_error("A fresh W press must use the restored mapping");
        mouse.key('W', false);
    }

    mouse.key('M', true);
    expectButtons(.008, Pad::Options, "A new M press must start the shortcut again");
    mouse.releaseCapture();
    expectButtons(1.000, 0, "Releasing input capture must cancel confirmation");
    if (mouse.mapShortcutActive()) throw std::runtime_error("Release before Cross must not restore a map");

    // Exercise release on both sides of the actual open/close button submissions.
    const auto releaseAtConfirm = [&] {
        mouse.key('M', true); mouse.key('M', false);
        expectButtons(.008, Pad::Options, "Map release fixture failed to start");
        expectButtons(.050, 0, "Map release fixture failed to release Options");
        expectButtons(.650, Pad::Cross, "Map release fixture failed to confirm");
        mouse.releaseCapture();
        mouse.beginRawMouse();
        if (!mouse.mapMenu()) throw std::runtime_error("Release after Cross lost the map");
        expectButtons(.008, 0, "Reacquiring must not replay the open shortcut");
    };
    for (const auto back : {Pad::Circle, Pad::Options}) {
        releaseAtConfirm();
        mouse.releaseCapture();
        mouse.observeUncapturedPad(Pad{.buttons = back});
        if (mouse.mapShortcutActive()) throw std::runtime_error("Map survived a physical gamepad exit");
    }
    releaseAtConfirm();
    mouse.key(VK_BACK, true);
    expectButtons(.008, Pad::Circle, "Map did not start closing");
    mouse.releaseCapture();
    if (mouse.mapShortcutActive()) throw std::runtime_error("Release after Circle reopened the map");
    releaseAtConfirm();
    mouse.releaseCapture();
    mouse.resetInputSession();
    if (mouse.mapShortcutActive()) throw std::runtime_error("A new PS5 session inherited the previous map");
}

static void keyboardWheelSteps() {
    using Pad = veyra::remoteplay::ControllerState;
    for (bool radio : {false, true}) {
        veyra::ui::Ps5KeyboardMouse mouse;
        const auto up = radio ? Pad::L1 : Pad::Up;
        const auto down = radio ? Pad::R1 : Pad::Down;
        if (radio) {
            mouse.restoreDrivingMode(true);
            mouse.key('Q', true);
        }
        const auto expect = [&](double seconds, std::uint32_t wheel, const char* message) {
            const auto pad = mouse.sample(seconds);
            if (pad.buttons != (wheel | (radio ? Pad::Left : 0)) || pad.l2)
                throw std::runtime_error(message);
        };
        expect(.008, 0, "No wheel output before scrolling");
        mouse.scroll(WHEEL_DELTA);
        if (radio) expect(.400, 0, "Wait for the radio menu before tuning");
        expect(.100, up, "An isolated detent must start one press");
        mouse.scroll(6 * WHEEL_DELTA);
        mouse.scroll(-WHEEL_DELTA);
        expect(.016, up, "Reversing must let the active press finish");
        expect(.024, 0, "Reversing must release the old direction");
        expect(.030, 0, "Keep the gap between opposite presses");
        expect(.012, down, "The next press must immediately use the new direction");
        expect(.040, 0, "Release the reverse step");
        expect(.040, 0, "A reversal must not replay older steps");

        mouse.scroll(-WHEEL_DELTA);
        expect(.008, down, "Slow scrolling must preserve individual steps");
        mouse.scroll(-12 * WHEEL_DELTA);
        for (int i = 0; i < 2; ++i) {
            expect(.040, 0, "Separate repeated presses");
            expect(.040, down, "Allow two pending detents during a burst");
        }
        expect(.040, 0, "Release the last burst step");
        expect(.040, 0, "A stopped wheel must not replay a long burst");

        mouse.scroll(8 * WHEEL_DELTA);
        mouse.scroll(-WHEEL_DELTA / 2);
        expect(.008, 0, "An opposite half-detent must discard the backlog without a phantom press");
        mouse.scroll(-WHEEL_DELTA / 2);
        expect(.008, down, "Two matching half-detents must produce a step");
        mouse.scroll(-2 * WHEEL_DELTA);
        if (radio) mouse.key('Q', false);
        else mouse.reset();
        for (int i = 0; i < 5; ++i) {
            if (mouse.sample(.040).buttons) throw std::runtime_error("Scroll input leaked into the next context");
        }
    }
}

static void keyboardScopeZoom() {
    using Pad = veyra::remoteplay::ControllerState;
    veyra::ui::Ps5KeyboardMouse mouse;
    mouse.mouseButton(3, true);
    const auto expect = [&](double seconds, std::uint32_t buttons) {
        const auto pad = mouse.sample(seconds);
        if (pad.buttons != buttons || pad.l2 != 255 || pad.r2)
            throw std::runtime_error("Unexpected aimed scope wheel or trigger state");
    };
    mouse.scroll(WHEEL_DELTA / 2);
    expect(.008, 0);
    mouse.scroll(WHEEL_DELTA / 2);
    expect(.008, Pad::Up);
    expect(.032, Pad::Up);
    expect(.009, 0);
    // Release the isolated tap, then join detents that are still close together.
    mouse.scroll(WHEEL_DELTA);
    expect(.016, Pad::Up);
    for (int interval : {24, 40, 16, 72}) {
        for (int t = 8; t < interval; t += 8) expect(.008, Pad::Up);
        mouse.scroll(WHEEL_DELTA);
        expect(.008, Pad::Up);
    }
    mouse.scroll(8 * WHEEL_DELTA);
    mouse.scroll(-WHEEL_DELTA / 2);
    expect(.008, Pad::Up);
    mouse.scroll(-WHEEL_DELTA / 2);
    expect(.008, Pad::Down);
    mouse.scroll(-6 * WHEEL_DELTA);
    expect(.008, Pad::Down);
    expect(.096, Pad::Down);
    expect(.008, 0);
    mouse.scroll(4 * WHEEL_DELTA);
    expect(.008, Pad::Up);
    mouse.mouseButton(3, false);
    for (int i = 0; i < 20; ++i) {
        const auto pad = mouse.sample(.008);
        if (pad.buttons || pad.l2 || pad.r2) throw std::runtime_error("Scope zoom leaked after releasing aim");
    }
    mouse.mouseButton(3, true);
    mouse.scroll(WHEEL_DELTA);
    expect(.008, Pad::Up);
    mouse.key(VK_TAB,true);
    expect(.008, Pad::L1);
    mouse.scroll(WHEEL_DELTA);
    mouse.key(VK_TAB,false);
    expect(.008, 0);
    mouse.scroll(-4 * WHEEL_DELTA);
    expect(.008, Pad::Down);
    mouse.restoreDrivingMode(true);
    if (mouse.sample(.008).buttons) throw std::runtime_error("Driving inherited scope zoom");
}

static void keyboardWeaponWheel() {
    using Pad = veyra::remoteplay::ControllerState;
    using Mapper = veyra::ui::Ps5KeyboardMouse;
    Mapper mouse;
    Mapper::MouseMotion motion;

    mouse.key(VK_TAB, true);
    mouse.mouseMove(128, 0);
    const auto pending = mouse.sample(.008, &motion);
    if (pending.buttons != Pad::L1 || pending.rightX || pending.rightY || motion.lookDelta)
        throw std::runtime_error("An early weapon gesture must not move the camera");
    mouse.key(VK_TAB, false);
    const auto tap = mouse.sample(.008, &motion);
    if (tap.buttons || tap.rightX || tap.rightY || !motion.lookDelta || motion.x || motion.y)
        throw std::runtime_error("Tapping Tab must release L1 without replaying the gesture");

    mouse.key(VK_TAB, true);
    mouse.mouseMove(0, -128);
    mouse.sample(.008);
    for (int i = 0; i < 60; ++i) {
        const auto waiting = mouse.sample(.008, &motion);
        if (waiting.buttons != Pad::L1 || waiting.rightX || waiting.rightY || motion.lookDelta)
            throw std::runtime_error("The weapon direction must wait for the long press");
    }
    const auto open = mouse.sample(.024, &motion);
    if (open.buttons != Pad::L1 || open.rightX || open.rightY != -32767 || motion.lookDelta)
        throw std::runtime_error("The wheel must open with the direction chosen before it appeared");
    mouse.mouseMove(-128, 128);
    const auto adjusted = mouse.sample(.008);
    mouse.key(VK_TAB, false);
    mouse.mouseMove(3, 0);
    const auto selected = mouse.sample(.008, &motion);
    if (adjusted.buttons != Pad::L1 || adjusted.rightX != -32767 || adjusted.rightY ||
        selected.buttons || selected.rightX != adjusted.rightX || selected.rightY || motion.lookDelta)
        throw std::runtime_error("Releasing L1 must select the final adjusted direction");
    const auto look = mouse.sample(.008, &motion);
    if (look.rightX <= 0 || !motion.lookDelta || motion.x != 3 || motion.y)
        throw std::runtime_error("Fresh mouse travel after releasing Tab must return to camera control");

    mouse.key(VK_TAB, true);
    mouse.mouseMove(0, 128);
    mouse.reset();
    const auto neutral = mouse.sample(.008);
    if (neutral.buttons || neutral.rightX || neutral.rightY)
        throw std::runtime_error("Releasing capture must clear a pending weapon gesture");
    mouse.restoreDrivingMode(true);
    mouse.key(VK_TAB, true);
    mouse.mouseMove(12, 0);
    const auto driving = mouse.sample(.008, &motion);
    if (driving.buttons != Pad::L1 || driving.rightX <= 0 || !motion.lookDelta)
        throw std::runtime_error("Tapping Tab in a vehicle must preserve camera control");
}

static void vehicleFlightBindings() {
    using Pad = veyra::remoteplay::ControllerState;
    const auto sample = [](unsigned key, bool driving) {
        veyra::ui::Ps5KeyboardMouse mouse;
        mouse.restoreDrivingMode(driving);
        mouse.key(key, true);
        return mouse.sample(.008);
    };
    for (const unsigned key : {unsigned(VK_NUMPAD7), unsigned('U')}) {
        const auto pad = sample(key, true);
        if (pad.leftX != 0 || pad.buttons != Pad::Square) throw std::runtime_error("left yaw moved the roll axis");
    }
    for (const unsigned key : {unsigned(VK_NUMPAD9), unsigned('O')}) {
        const auto pad = sample(key, true);
        if (pad.leftX != 0 || pad.buttons != Pad::Circle) throw std::runtime_error("right yaw moved the roll axis");
    }
    for (const unsigned key : {unsigned(VK_NUMPAD4), unsigned('A'), unsigned('J')}) {
        const auto pad = sample(key, true);
        if (pad.leftX != -32767 || pad.buttons != 0) throw std::runtime_error("left steer/roll changed");
    }
    for (const unsigned key : {unsigned(VK_NUMPAD6), unsigned('D'), unsigned('L')}) {
        const auto pad = sample(key, true);
        if (pad.leftX != 32767 || pad.buttons != 0) throw std::runtime_error("right steer/roll changed");
    }
    for (const unsigned key : {VK_NUMPAD4, VK_NUMPAD6, VK_NUMPAD7, VK_NUMPAD9}) {
        const auto pad = sample(key, false);
        if (pad.leftX != 0 || pad.buttons != 0) throw std::runtime_error("flight binding leaked into on-foot controls");
    }
}

static void vehicleCardShapes() {
    using namespace veyra::engine;
    // A synthetic greyscale card. Vary each gauge independently of the title and ring.
    constexpr int width = 350, height = 250, engine = 130, fuel = 181, row = 155;
    std::vector<uint8_t> pixels(width * height, 32);
    auto box = [&](int x, int y, int w, int h, uint8_t level) {
        for (int dy = 0; dy < h; ++dy)
            std::fill_n(pixels.begin() + (y + dy) * width + x, w, level);
    };
    auto motor = [&](int x, uint8_t ink) {
        box(x - 6, row - 4, 13, 11, ink);
        box(x - 10, row, 21, 4, ink);
        box(x - 4, row - 7, 9, 2, ink);
        box(x - 1, row - 6, 3, 4, ink);
    };
    auto pump = [&](int x, uint8_t ink) {
        box(x - 8, row - 7, 12, 15, ink);
        box(x - 5, row - 5, 6, 4, 32);
        box(x + 6, row - 5, 2, 10, ink);
        box(x + 2, row + 4, 6, 2, ink);
    };
    auto checkCard = [&](bool expected, const char* message) {
        if (vehiclecard::matches({pixels.data(), width, {0, 0, width, height}}, 1440) != expected)
            throw std::runtime_error(message);
    };
    for (int x = engine - 20; x < fuel + 20; x += 10)
        box(x, row - 70, 3, 16, 155);
    motor(engine, 60);
    checkCard(false, "engine alone");
    pump(fuel, 58);
    checkCard(true, "unstarted vehicle");
    motor(engine, 154);
    checkCard(true, "unequal gauge brightness");
    box(engine - 15, row - 15, 31, 31, 32);
    pump(engine, 100);
    checkCard(false, "two pumps");
    box(engine - 15, row - 15, 31, 31, 32);
    motor(engine, 120);
    box(0, 0, width, row - 23, 32);
    checkCard(false, "warning gauges with no vehicle title");
}

static void vehicleEntryDetection() {
    using Detector = veyra::ui::Ps5VehicleEntryDetector;
    using Input = Detector::Input;
    using veyra::remoteplay::ControllerFeedback;
    constexpr veyra::remoteplay::HostTime ms = 10'000;

    ControllerFeedback onFoot;
    onFoot.triggers = true;
    onFoot.leftTrigger[0] = onFoot.rightTrigger[0] = 0x05;
    auto driving = onFoot;
    driving.leftTrigger = driving.rightTrigger = {0x21, 0xff, 0x03};
    auto singleTrigger = driving;
    singleTrigger.leftTrigger = onFoot.leftTrigger;

    Detector detector;
    const auto require = [](bool condition, const char* message) {
        if (!condition) throw std::runtime_error(message);
    };
    const auto arm = [&] {
        detector.reset();
        require(!detector.update(Input::Inactive, onFoot, 0), "Idle trigger feedback confirmed entry");
        require(!detector.update(Input::InteractPressed, {}, ms), "Interaction alone confirmed entry");
    };

    arm();
    require(detector.update(Input::OnFoot, driving, 10'000 * ms), "Trigger transition within window was missed");
    arm();
    require(!detector.update(Input::OnFoot, driving, 10'001 * ms), "Expired window confirmed entry");
    arm();
    require(!detector.update(Input::OnFoot, singleTrigger, 2 * ms), "Single trigger confirmed entry");
    arm();
    require(!detector.update(Input::InteractPressed, driving, 2 * ms), "Same-tick feedback confirmed a new press");
    require(!detector.update(Input::OnFoot, driving, 3 * ms), "Repeated feedback confirmed without a new transition");
    arm();
    require(!detector.update(Input::Inactive, {}, 2 * ms), "Loss of input capture confirmed entry");
    require(!detector.update(Input::OnFoot, driving, 3 * ms), "Loss of input capture kept the pending window");
    arm();
    detector.cancel();
    require(!detector.update(Input::InteractPressed, {}, 2 * ms), "Rearming after a manual cancel confirmed entry");
    require(detector.update(Input::OnFoot, driving, 3 * ms), "Cancelling an attempt discarded its trigger baseline");
    arm();
    detector.reset();
    require(!detector.update(Input::InteractPressed, {}, 2 * ms), "Rearming after a reset confirmed entry");
    require(!detector.update(Input::OnFoot, driving, 3 * ms), "Session reset kept an old trigger baseline");
    detector.reset();
    require(!detector.update(Input::OnFoot, {}, ms, true), "HUD inspection alone confirmed driving");
    require(!detector.cardRequest(1000 * ms), "Z scan started before its delay");
    const auto inspect = detector.cardRequest(1001 * ms);
    require(inspect && !detector.cardRequest(3001 * ms), "Z scan window missing or unbounded");
    require(detector.update(Input::OnFoot, {}, 1100 * ms, false, false, inspect) == Detector::VehicleCard,
            "Fresh vehicle card did not confirm Z inspection");
    require(!detector.cardRequest(1100 * ms), "Confirmed scan remained armed");
    require(!detector.update(Input::InteractPressed, {}, 1200 * ms, false, false, inspect),
            "Stale card confirmed a later interaction");
    const auto interaction = detector.cardRequest(1200 * ms);
    require(interaction && detector.update(Input::OnFoot, {}, 1300 * ms, false, false, interaction) == Detector::VehicleCard,
            "Card-only entry failed without a trigger transition");
    require(!detector.update(Input::OnFoot, {}, 1500 * ms, false, true), "Hotwire switched on press");
    detector.releaseHotwire();
    require(!detector.update(Input::OnFoot, {}, 3499 * ms, false, true), "A new hold inherited the old start");
    require(!detector.update(Input::OnFoot, {}, 4498 * ms, false, true), "Hotwire switched early");
    require(detector.update(Input::OnFoot, {}, 4499 * ms, false, true) == Detector::Hotwire,
            "One second of uninterrupted hotwiring did not switch");
    detector.reset();
    require(!detector.update(Input::OnFoot, {}, ms, true) &&
            !detector.update(Input::OnFoot, {}, 600 * ms, true), "Repeated Z without a card confirmed entry");
    const auto repeated = detector.cardRequest(1001 * ms);
    require(repeated && !detector.cardRequest(1000 * ms), "Repeated Z delayed the first scan");
    require(!detector.update(Input::OnFoot, {}, 1900 * ms, true) && detector.cardRequest(1900 * ms) == repeated,
            "Repeated Z interrupted an active scan");
    require(detector.cardRequest(4899 * ms) == repeated && !detector.cardRequest(4900 * ms),
            "Repeated Z did not extend the same bounded observation");
    require(!detector.update(Input::OnFoot, {}, 4900 * ms, true, false, repeated) &&
            !detector.cardRequest(5899 * ms) && detector.cardRequest(5900 * ms) &&
            detector.cardRequest(5900 * ms) != repeated,
            "An expired Z scan leaked into a new press");
    std::cout << "PS5_VEHICLE_ENTRY triggers, vehicle card, inspection, hotwire and cancellation passed\n";
}

static void vehicleRemountAfterFall() {
    using namespace veyra::remoteplay;
    using Detector = veyra::ui::Ps5VehicleEntryDetector;
    constexpr HostTime ms = 10'000;
    veyra::ui::Ps5KeyboardMouse mouse;
    const auto exit = [&](int at) {
        mouse.restoreDrivingMode(true);
        mouse.key('F', true);
        mouse.key('F', false);
        mouse.updateVehicleFeedback({}, at * ms, true);
        if (mouse.driving() || !(mouse.sample(.008).buttons & ControllerState::Triangle))
            throw std::runtime_error("Driving F did not exit and forward Triangle");
        const auto window = mouse.vehicleCardRequest(at * ms);
        if (!window) throw std::runtime_error("Driving F did not check for remount");
        return window;
    };
    const auto window = exit(1000);
    if (mouse.updateVehicleFeedback({}, 1200 * ms, true, window) ||
        mouse.updateVehicleFeedback({}, 1300 * ms, true, window, window - 1))
        throw std::runtime_error("Lingering or stale card reversed dismount");
    if (mouse.updateVehicleFeedback({}, 5500 * ms, true, window, window) != Detector::VehicleCard || !mouse.driving())
        throw std::runtime_error("New vehicle card after remount missed");

    const auto dismount = exit(6000);
    if (mouse.updateVehicleFeedback({}, 16000 * ms, true, dismount, dismount) || mouse.vehicleCardRequest(16000 * ms))
        throw std::runtime_error("Expired remount scan still active");
    exit(17000);
    mouse.key('Z', true);
    mouse.updateVehicleFeedback({}, 17500 * ms, true);
    mouse.sample(.008);
    mouse.key('Z', false);
    const auto inspect = mouse.vehicleCardRequest(18500 * ms);
    if (!inspect || mouse.updateVehicleFeedback({}, 18500 * ms, true, inspect) != Detector::VehicleCard)
        throw std::runtime_error("Explicit Z could not confirm an already visible card after dismount");
    const auto cancelled = exit(19000);
    mouse.releaseCapture();
    if (mouse.updateVehicleFeedback({}, 20000 * ms, true, cancelled, cancelled) || mouse.vehicleCardRequest(20000 * ms))
        throw std::runtime_error("Remount scan survived capture loss");
}

static void vehicleEntryAcrossMenus() {
    using Detector = veyra::ui::Ps5VehicleEntryDetector;
    using namespace veyra::remoteplay;
    constexpr HostTime ms = 10'000;
    veyra::ui::Ps5KeyboardMouse mouse;
    const auto require = [](bool condition, const char* message) {
        if (!condition) throw std::runtime_error(message);
    };
    const auto tap = [&](unsigned key) { mouse.key(key, true); mouse.key(key, false); };
    const auto tick = [&](int at, const ControllerFeedback& feedback = {}, HostTime confirmed = 0, bool captured = true) {
        const auto evidence = mouse.updateVehicleFeedback(feedback, at * ms, captured, confirmed);
        mouse.sample(.008);
        return evidence;
    };
    ControllerFeedback foot, vehicle;
    foot.triggers = vehicle.triggers = true;
    foot.leftTrigger[0] = foot.rightTrigger[0] = 0x05;
    vehicle.leftTrigger = vehicle.rightTrigger = {0x21, 0xff, 0x03};

    for (unsigned back : {VK_ESCAPE, VK_BACK, VK_XBUTTON1}) {
        mouse = {};
        tap('F'); tick(13430, foot);
        const auto old = mouse.vehicleCardRequest(13430 * ms);
        tap(VK_ESCAPE); tick(15000, {}, old);
        require(old && !mouse.driving() && !mouse.vehicleCardRequest(15000 * ms), "Pause kept the entry scan");
        tap(back); tick(45000, {}, old);
        const auto retry = mouse.vehicleCardRequest(45000 * ms);
        require(retry && retry != old && !tick(45125, vehicle, old), "Return accepted stale evidence or triggers");
        tap(back); tick(54000);
        const auto renewed = mouse.vehicleCardRequest(63500 * ms);
        require(renewed && renewed != retry && !tick(63500, {}, retry), "Nested return reused an expired scan");
        require(tick(63625, {}, renewed) == Detector::VehicleCard && mouse.driving(), "Fresh card after return missed");
    }

    mouse = {};
    tap('E'); tick(1000);
    tap('M'); tick(1100);
    for (int at = 1108; at < 22000; at += 8) {
        tick(at);
        require(!mouse.vehicleCardRequest(at * ms), "Scanning while quick map open");
    }
    require(mouse.mapMenu(), "Quick map was not open");
    tap('M'); tick(22000);
    for (int at = 22008; mouse.mapShortcutActive() && at < 22200; at += 8) tick(at);
    tick(22200);
    require(!mouse.mapShortcutActive() && mouse.vehicleCardRequest(22200 * ms), "Quick map lost pending entry");
    tap(VK_BACK); tick(32200);
    require(!mouse.vehicleCardRequest(32200 * ms), "Expired retry rearmed on Back");

    mouse = {};
    tap(VK_ESCAPE); tick(1000); tap(VK_BACK); tick(1200);
    require(!mouse.vehicleCardRequest(1200 * ms), "Ordinary pause armed entry");
    // The quick-map shortcut consumes other keys on its opening tick.
    tap('E'); tap('M'); tick(1210);
    for (int at = 1218; at < 2000; at += 8) tick(at);
    tap(VK_BACK); tick(2000);
    for (int at = 2008; at < 2200; at += 8) tick(at);
    require(!mouse.mapShortcutActive() && !mouse.vehicleCardRequest(2200 * ms), "Quick map armed a swallowed interaction");
    mouse = {};
    tap('E'); tick(2000); tap(VK_ESCAPE); tick(2100);
    tick(2200, {}, 0, false); tap(VK_BACK); tick(2300);
    require(!mouse.vehicleCardRequest(2300 * ms), "Pending entry survived capture loss");
    tap('F'); tick(3000); tap(VK_ESCAPE); tick(3100);
    tap(VK_F6); tap(VK_F6); tap(VK_ESCAPE); tick(3200);
    require(!mouse.driving() && !mouse.vehicleCardRequest(3200 * ms), "Manual mode changes retained pending entry");
    std::cout << "PS5_VEHICLE_MENU pause, quick map, nested returns, timeout and cancellation passed\n";
}

std::array<int16_t, 240> hapticTestSignal(double frequency) {
    std::array<int16_t, 240> samples{};
    for (size_t i = 0; i < samples.size() / 2; ++i) {
        const auto amplitude = int16_t(std::sin(6.283185307179586 * frequency * double(i) / 3000.0) * 15000.0);
        samples[2 * i] = amplitude;
        samples[2 * i + 1] = int16_t(-amplitude);
    }
    return samples;
}

bool hapticsFilter() {
    using namespace veyra::remoteplay;
    HapticsRumbleFallback low, high;
    const auto bass = hapticTestSignal(30.0), texture = hapticTestSignal(500.0);
    const auto heavy = low.feed(bass, 100000);
    const auto light = high.feed(texture, 100000);
    if (!heavy || !light || heavy->low <= 2 * heavy->high || light->high <= 2 * light->low) return false;

    // Even a large change in payload cannot bypass the motor write limit.
    if (low.feed(texture, 150000)) return false;
    low.noteLegacyRumble(true, 300000);
    if (low.feed(bass, 10000000)) return false;
    low.noteLegacyRumble(false, 10000000);
    if (!low.feed(bass, 10160000)) return false;

    const std::array<int16_t, 240> quiet{};
    unsigned stops = 0;
    for (int64_t time = 10360000; time <= 16360000; time += 200000) {
        const auto motors = low.feed(quiet, time);
        if (motors && motors->low == 0 && motors->high == 0) ++stops;
    }
    return stops == 1 && !low.active();
}

int virtualInput(){
    using namespace veyra::remoteplay;
    if(!SDL_InitSubSystem(SDL_INIT_GAMEPAD))return 20;
    SDL_VirtualJoystickDesc desc;SDL_INIT_INTERFACE(&desc);desc.type=SDL_JOYSTICK_TYPE_GAMEPAD;
    desc.vendor_id=0x054c;desc.product_id=0x0ce6;desc.name="Veyra isolated input fixture";
    desc.naxes=6;desc.nbuttons=21;desc.button_mask=(1u<<21)-1;desc.axis_mask=63;
    SDL_VirtualJoystickTouchpadDesc touch{};touch.nfingers=2;desc.ntouchpads=1;desc.touchpads=&touch;
    SDL_VirtualJoystickSensorDesc sensors[2]={{SDL_SENSOR_GYRO,120},{SDL_SENSOR_ACCEL,120}};desc.nsensors=2;desc.sensors=sensors;
    desc.SetSensorsEnabled=[](void*,bool){return true;};
    struct Fixture {unsigned rumble=0,led=0;Uint16 low=0,high=0;Uint8 rgb[3]{};int player=-1;} fixture;desc.userdata=&fixture;
    unsigned& rumbleCalls=fixture.rumble;
    desc.Rumble=[](void* p,Uint16 low,Uint16 high){
        auto& state=*static_cast<Fixture*>(p);
        ++state.rumble;state.low=low;state.high=high;
        return true;
    };
    desc.SetLED=[](void* p,Uint8 r,Uint8 g,Uint8 b){auto& f=*static_cast<Fixture*>(p);++f.led;f.rgb[0]=r;f.rgb[1]=g;f.rgb[2]=b;return true;};
    desc.SetPlayerIndex=[](void* p,int index){static_cast<Fixture*>(p)->player=index;};
    desc.SendEffect=[](void*,const void*,int){return true;};
    const auto id=SDL_AttachVirtualJoystick(&desc);if(!id)return 21;
    auto* joystick=SDL_OpenJoystick(id);ControllerInput input;
    if(!joystick||!input.start(id))return 22;
    input.poll(true);
    float gyro[3]={.1f,.2f,.3f},accel[3]={0,SDL_STANDARD_GRAVITY,0};
    SDL_SendJoystickVirtualSensorData(joystick,SDL_SENSOR_GYRO,10000000,gyro,3);
    SDL_SendJoystickVirtualSensorData(joystick,SDL_SENSOR_ACCEL,10000000,accel,3);
    SDL_SetJoystickVirtualTouchpad(joystick,0,0,true,.25f,.75f,1);
    SDL_SetJoystickVirtualTouchpad(joystick,0,1,true,1,0,1);
    auto first=input.poll(true);bool ok=first.motionValid&&std::abs(first.accel[1]-1)<1e-5&&std::abs(first.gyro[2]-.3f)<1e-5;
    ok&=first.motionSampleCount>0;
    first=input.poll(true);
    ok&=first.touches[0].id>=0&&first.touches[1].id>=0&&first.touches[0].id!=first.touches[1].id&&first.touches[0].x==479&&first.touches[0].y==809;
    SDL_SetJoystickVirtualTouchpad(joystick,0,0,true,.5f,.5f,1);auto moved=input.poll(true);ok&=moved.touches[0].id==first.touches[0].id&&moved.touches[0].x==959;
    SDL_SetJoystickVirtualTouchpad(joystick,0,0,false,0,0,0);auto up=input.poll(true);ok&=up.touches[0].id==-1;
    // Both edges arrive between UI ticks: a tap must still produce down then up.
    SDL_SetJoystickVirtualTouchpad(joystick,0,0,true,.4f,.4f,1);SDL_UpdateGamepads();
    SDL_SetJoystickVirtualTouchpad(joystick,0,0,false,.4f,.4f,0);SDL_UpdateGamepads();
    auto tapDown=input.poll(true),tapUp=input.poll(true);ok&=tapDown.touches[0].id>=0&&tapUp.touches[0].id<0;
    auto click=touchpadPressOnly(tapDown);
    ok&=click.touches[0].id<0&&!(click.buttons&ControllerState::Touchpad);
    tapDown.buttons|=ControllerState::Touchpad;
    click=touchpadPressOnly(tapDown);
    ok&=click.touches[0].id<0&&(click.buttons&ControllerState::Touchpad);
    ok&=input.calibrate();
    gyro[0]=.01f;gyro[1]=.02f;gyro[2]=.03f;
    for(int i=0;i<121;++i){SDL_SendJoystickVirtualSensorData(joystick,SDL_SENSOR_GYRO,20000000+i*1000000,gyro,3);input.poll(true);}
    auto calibrated=input.poll(true);ok&=std::abs(calibrated.gyro[0])<1e-5&&std::abs(calibrated.gyro[2])<1e-5;
    ControllerFeedback f;f.rumble=true;f.left=5;input.feedback(f,true);ok&=rumbleCalls>0;
    const auto before=rumbleCalls;ok&=input.poll(false)==ControllerState{};ok&=rumbleCalls>before;
    const auto bass=hapticTestSignal(30.0);
    ControllerFeedback native;
    native.haptics.assign(bass.begin(),bass.end());
    const auto beforeFallback=rumbleCalls;
    input.feedback(native,true);
    const bool motorBands = rumbleCalls == beforeFallback + 1 && fixture.low > fixture.high &&
                            !input.capabilities().haptics;
    ControllerFeedback legacy=native;
    legacy.rumble=true;legacy.left=5;legacy.right=0;
    input.feedback(legacy,true);
    const auto afterLegacy=rumbleCalls;
    input.feedback(native,true);
    const bool legacyExclusive=afterLegacy==beforeFallback+2&&rumbleCalls==afterLegacy&&
        fixture.low==uint16_t(5*257)&&fixture.high==0;
    input.poll(false);
    const bool released=fixture.low==0&&fixture.high==0;
    const bool filter=hapticsFilter();
    ok&=motorBands&&legacyExclusive&&released&&filter;
    std::cout<<"VIRTUAL_HAPTICS two_motor="<<motorBands<<" legacy_exclusive="<<legacyExclusive
             <<" focus_stop="<<released<<" filter="<<filter<<std::endl;
    // Console light bar / player indicator: applied when focused; a change while unfocused
    // is kept and applied when focus returns.
    ControllerFeedback lights;lights.led=true;lights.ledColor={255,64,0};lights.playerIndex=true;lights.player=2;
    input.feedback(lights,true);
    ok&=fixture.led>0&&fixture.rgb[0]==255&&fixture.rgb[1]==64&&fixture.rgb[2]==0&&fixture.player==2;
    ControllerFeedback later;later.led=true;later.ledColor={0,0,255};input.feedback(later,false);
    ok&=fixture.rgb[2]==0;
    input.feedback(ControllerFeedback{},true);ok&=fixture.rgb[0]==0&&fixture.rgb[2]==255;
    ControllerFeedback merged;merged.merge(lights);merged.merge(later);ok&=merged.led&&merged.ledColor[2]==255&&merged.playerIndex&&merged.player==2;
    // Held RT must never pulse neutral or become LT; focus loss releases it,
    // and returning focus must resume the held physical state without reconnect.
    SDL_SetJoystickVirtualAxis(joystick,SDL_GAMEPAD_AXIS_LEFT_TRIGGER,-32768);
    SDL_SetJoystickVirtualAxis(joystick,SDL_GAMEPAD_AXIS_RIGHT_TRIGGER,32767);
    for(int n=0;n<250;++n){const auto held=input.poll(true);ok&=held.inputActive&&held.r2==255&&held.l2==0;}
    ok&=input.poll(false)==ControllerState{};
    const auto resumed=input.poll(true);ok&=resumed.inputActive&&resumed.r2==255&&resumed.l2==0;
    SDL_SetJoystickVirtualAxis(joystick,SDL_GAMEPAD_AXIS_LEFT_TRIGGER,32767);
    SDL_SetJoystickVirtualAxis(joystick,SDL_GAMEPAD_AXIS_RIGHT_TRIGGER,-32768);
    const auto brake=input.poll(true);ok&=brake.l2==255&&brake.r2==0;
    ControllerFeedback bounded;for(int i=0;i<20;++i){ControllerFeedback packet;packet.haptics.resize(120,1);bounded.merge(std::move(packet));ok&=bounded.haptics.size()<=600;}
    input.stop();SDL_CloseJoystick(joystick);SDL_DetachVirtualJoystick(id);SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
    std::cout<<"VIRTUAL_INPUT motion_touch_lifecycle_focus_feedback_bounded="<<ok<<" REAL_PS5_NOT_TESTED=1\n";return ok?0:23;
}
// 谁按键就用谁 (PS5 手柄控制): two virtual pads; the one whose button went down last
// is read. Real pads on the test machine may also be open, so only names of the
// virtual pads are asserted.
int followInput(){
    using namespace veyra::remoteplay;
    if(!SDL_InitSubSystem(SDL_INIT_GAMEPAD))return 30;
    // Distinct unknown product ids: pads with the same vendor/product share one
    // SDL mapping and so one reported name.
    auto attach=[](const char* name,Uint16 product){
        SDL_VirtualJoystickDesc desc;SDL_INIT_INTERFACE(&desc);desc.type=SDL_JOYSTICK_TYPE_GAMEPAD;
        desc.vendor_id=0x1209;desc.product_id=product;desc.name=name;
        desc.naxes=6;desc.nbuttons=15;desc.button_mask=(1u<<15)-1;desc.axis_mask=63;
        return SDL_AttachVirtualJoystick(&desc);
    };
    const auto a=attach("Veyra follow pad A",0x5641),b=attach("Veyra follow pad B",0x5642);if(!a||!b)return 31;
    auto* ja=SDL_OpenJoystick(a);auto* jb=SDL_OpenJoystick(b);if(!ja||!jb)return 32;
    const auto press=[&](SDL_Joystick* j,bool down){SDL_SetJoystickVirtualButton(j,SDL_GAMEPAD_BUTTON_SOUTH,down);};
    ControllerInput input;if(!input.start())return 33;
    input.setFollowLastPressed(true);
    bool ok=true;
    const auto check=[&](bool pass,const char* step){if(!pass)std::cout<<"FOLLOW_STEP_FAILED "<<step<<" active="<<input.capabilities().name<<'\n';ok&=pass;};
    input.poll(true); // opens every pad
    press(jb,true);auto state=input.poll(true);
    check(input.capabilities().name=="Veyra follow pad B"&&(state.buttons&ControllerState::Cross),"press B");
    press(jb,false);input.poll(true);
    press(ja,true);state=input.poll(true);
    check(input.capabilities().name=="Veyra follow pad A"&&(state.buttons&ControllerState::Cross),"press A");
    press(ja,false);input.poll(true);
    // Without focus (and no background permission) a press does not take over.
    press(jb,true);input.poll(false);press(jb,false);input.poll(false);
    check(input.capabilities().name=="Veyra follow pad A","unfocused press B");
    // The read pad leaves: another open pad is read instead.
    SDL_CloseJoystick(ja);SDL_DetachVirtualJoystick(a);input.poll(true);
    check(input.capabilities().connected&&input.capabilities().name!="Veyra follow pad A","detach A");
    // Follow off: a press on another pad no longer switches.
    input.setFollowLastPressed(false);
    const auto before=input.capabilities().name;
    press(jb,true);input.poll(true);press(jb,false);input.poll(true);
    check(input.capabilities().name==before,"follow off");
    input.stop();
    SDL_CloseJoystick(jb);SDL_DetachVirtualJoystick(b);SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
    std::cout<<"FOLLOW_INPUT last_pressed_switch_focus_detach_off="<<ok<<" REAL_PS5_NOT_TESTED=1\n";return ok?0:34;
}
int main(int argc,char** argv){
    if(argc==2&&std::string_view(argv[1])=="--frame-wake")return veyra::source::RemotePlaySessionSourceTestAccess::compareFrameWake()?0:54;
    if(argc==2&&std::string_view(argv[1])=="--virtual")return virtualInput();
    if(argc==2&&std::string_view(argv[1])=="--follow")return followInput();
    if(argc==2&&std::string_view(argv[1])=="--control-stress"){
        for(int i=0;i<200;++i){
            veyra::source::RemotePlaySessionSource s;veyra::source::RemotePlayConnectDesc request;
            request.controlOnly=true;request.request.host="invalid://host";
            if(s.connect(std::move(request)))return 11;
            s.close();if(s.alive())return 12;
        }
        std::cout<<"CONTROL_STRESS_PASS iterations=200 PS5_NOT_TESTED=1\n";
        return 0;
    }
    if(argc==2&&std::string_view(argv[1])=="--discover"){
        const auto report=veyra::remoteplay::discoverLocalPs5({});
        for(const auto& line:report.diagnostics)std::cout<<line<<'\n';
        for(const auto& host:report.hosts)std::cout<<"PS5_HOST="<<host.host<<" standby="<<host.standby<<'\n';
        std::cout<<"DISCOVERY_RESULT hosts="<<report.hosts.size()<<" error="<<report.error<<'\n';
        return report.error&&report.hosts.empty()?5:0;
    }
    std::stop_source cancelled;cancelled.request_stop();
    if(!veyra::remoteplay::discoverLocalPs5(cancelled.get_token()).hosts.empty())return 6;
    veyra::source::RemotePlaySessionSourceTestAccess::mailbox();
    veyra::source::RemotePlaySessionSourceTestAccess::aimDispatchTrace();
    veyra::source::RemotePlaySessionSourceTestAccess::mouseLookDispatch();
    veyra::source::RemotePlaySessionSourceTestAccess::timestampedMouseAim();
    veyra::source::RemotePlaySessionSourceTestAccess::timestampedWalkAndMap();
    veyra::source::RemotePlaySessionSourceTestAccess::mapDirectionChanges();
    keyboardDialogueBindings();
    keyboardMapBindings();
    keyboardWheelSteps();
    keyboardScopeZoom();
    keyboardWeaponWheel();
    vehicleFlightBindings();
    vehicleEntryDetection();
    vehicleRemountAfterFall();
    vehicleEntryAcrossMenus();
    vehicleCardShapes();
    veyra::source::RemotePlaySessionSourceTestAccess::controlOnlyBoundary();
    veyra::source::RemotePlaySessionSourceTestAccess::psnCancellationBoundary();
    veyra::source::RemotePlaySessionSourceTestAccess::stopStreamingBoundary();
    if(!veyra::source::RemotePlaySessionSourceTestAccess::slowConsumer())return 44;
#ifdef VEYRA_ENABLE_XBOX
    veyra::source::RemotePlaySessionSourceTestAccess::xboxControllerLifetime();
#endif
    veyra::source::RemotePlaySessionSource source;
    for(int i=0;i<3;++i){
        veyra::source::RemotePlayConnectDesc request;request.request.host="invalid://host";
        if(source.connect(std::move(request)))return 1;
        source.close();if(source.info().opened)return 2;
    }
    veyra::remoteplay::ControllerInput input;
    if(!input.start()){std::cerr<<"SDL_GAMEPAD_INITIALIZATION_FAILED\n";return 3;}
    for(int i=0;i<3;++i)if(input.poll(false)!=veyra::remoteplay::ControllerState{})return 4;
    input.stop();input.stop();
    std::cout<<"REMOTEPLAY_BOUNDARY_PASS invalid_connect_reopen=3 decoded_latest_mailbox=1 control_only_boundary=1 SDL_initialized=1 unfocused_neutral=1 PS5_NOT_TESTED=1\n";
    return 0;
}
