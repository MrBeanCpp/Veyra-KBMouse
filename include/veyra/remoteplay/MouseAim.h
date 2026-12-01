// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "veyra/remoteplay/Types.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <mutex>

namespace veyra::remoteplay {

// Raw Input produces counts on the window thread. The controller owner reads
// velocity on its own clock, even between two UI controller polls.
class MouseAim {
public:
    struct Reading { std::int16_t x{}, y{}; double rate{}; };
    struct Velocity { double x{}, y{}, gain{}; }; // counts per second before stop decay
    enum class Motion { Aim, Look, Map };

    // The 100% baseline is 16 cm/s at the reference 1300 DPI. Other devices
    // can use the existing aim slider without changing their desktop DPI.
    static constexpr double fullSpeedCounts = 1300.0 * 16.0 / 2.54;

    void clear() {
        std::lock_guard lock(mutex_);
        size_ = 0;
    }

    void move(int dx, int dy, HostTime now, Motion motion = Motion::Aim) {
        if (!dx && !dy) return;
        std::lock_guard lock(mutex_);
        auto& last = reports_[head_];
        if (size_ && now < last.time) return;
        const HostTime gap = size_ ? now - last.time : 0;
        // Neighboring mouse counts can be separated by a long gap during
        // fine map placement. Only tiny reports qualify for the longer span.
        const auto unitStep = [](double x, double y) { return std::abs(x) <= 1 && std::abs(y) <= 1; };
        const bool fineMap = motion == Motion::Map && unitStep(dx,dy);
        const HostTime gapLimit = fineMap && size_ && unitStep(last.x,last.y) ? 40 * ms : 32 * ms;
        const double along = dx * vx_ + dy * vy_;
        // A single lateral count on a shallow bend must not discard the
        // ongoing forward movement. Reset only on an opposing map heading.
        const bool reversing = size_ && along < 0.0 && (motion != Motion::Map
            || along < -.5 * std::hypot(double(dx), double(dy)) * std::hypot(vx_, vy_));
        HostTime reversalPeriod = 0;
        const HostTime priorHold = hold_;
        if (fineMap && reversing && gap < end_) {
            // Crossing the same sensor count on the way back can take only
            // 1 ms even during a very slow drag. Retain cadence, never the
            // previous direction. Subsequent reports supply their own periods.
            const double interval = 1e7 * std::hypot(double(dx), double(dy)) / std::hypot(vx_, vy_);
            reversalPeriod = static_cast<HostTime>(std::clamp(interval, double(ms), double(std::max(24 * ms, priorHold))));
        }
        // Forget a genuine pause. A reversal starts contributing on this
        // report, without averaging in the previous camera direction.
        if (gap > gapLimit || reversing) size_ = 0;
        if (size_ && now / ms == last.time / ms) {
            last.x += dx;
            last.y += dy;
        } else {
            const bool single = std::abs(double(dx)) + std::abs(double(dy)) == 1.0;
            const auto measured = std::max(gap, reversalPeriod);
            const HostTime period = measured && measured <= gapLimit ? std::max(ms, measured)
                : single ? frame : 4 * ms;
            head_ = (head_ + 1) % reports_.size();
            reports_[head_] = {now, period, double(dx), double(dy)};
            size_ = std::min(size_ + 1, reports_.size());
        }
        const auto& newest = reports_[head_];
        // A count describes travel over its report interval. Weight by overlap,
        // so one count every 16 ms is the same speed at each intervening send.
        const auto previousPeriod = size_ > 1 ? reports_[(head_ + reports_.size() - 1) % reports_.size()].period : newest.period;
        const bool sparse = newest.period >= 4 * ms && std::hypot(newest.x, newest.y) <= 2.0;
        // One-count arrivals often alternate short/long intervals. Cover both
        // for the estimate and tolerate the longer one before declaring a stop.
        auto window = sparse ? std::clamp(newest.period + previousPeriod, 6 * ms, 48 * ms)
                                   : std::clamp(2 * newest.period, 6 * ms, 12 * ms);
        if (sparse) {
            // Hold up to the observed cadence. Allow a bounded release only
            // for measured jitter: a stable train needs no extra trailing tick.
            hold_ = std::min(24 * ms, std::max(newest.period, std::min(previousPeriod, newest.period + 8 * ms)));
            const auto variation = std::abs(newest.period - previousPeriod);
            end_ = std::min(24 * ms, hold_ + std::min(variation, 4 * ms));
        } else {
            hold_ = std::clamp(newest.period + 15 * ms / 10, 25 * ms / 10, 10 * ms);
            end_ = hold_ + 4 * ms;
        }
        if (motion != Motion::Aim && std::hypot(newest.x, newest.y) <= 3.0) {
            // An integer count can take e.g. 8, 8 and 9 ms at constant
            // speed. Two equal gaps alone cannot predict the next deadline.
            HostTime longest = newest.period, shortest = newest.period;
            bool fineSteps = fineMap && unitStep(newest.x,newest.y);
            for (size_t i = 1; i < std::min<size_t>(size_, 4); ++i) {
                const auto& r = reports_[(head_ + reports_.size() - i) % reports_.size()];
                longest = std::max(longest, r.period);
                shortest = std::min(shortest, r.period);
                fineSteps = fineSteps && unitStep(r.x,r.y);
            }
            if (longest >= 4 * ms) {
                const auto pair = newest.period + previousPeriod;
                window = std::clamp(pair >= 24 * ms ? pair : 3 * longest, 16 * ms, 48 * ms);
                hold_ = std::min(24 * ms, longest + ms);
                end_ = std::min(24 * ms, hold_ + std::min(longest - shortest, 2 * ms));
                // A confirmed sparse map drag can have no new integer count
                // for an entire 30 Hz frame. Bridge its measured spacing.
                // A lone tap still uses the short, initial release.
                const bool knownCadence = size_ >= 3 || reversalPeriod > 24 * ms
                    || (size_ == 2 && previousPeriod > 24 * ms);
                if (fineSteps && knownCadence && shortest >= 16 * ms && longest > 24 * ms) {
                    window = pair;
                    // A reversal starts a fresh direction history. Keep its
                    // last observed deadline until two new gaps are available.
                    const auto cadence = size_ <= 2 ? std::max(longest, priorHold) : longest;
                    hold_ = end_ = std::min(cadence, gapLimit);
                }
            }
        }
        // At moderate map speeds, adjacent 6 ms slices may alternate
        // mostly X and mostly Y counts on a smooth diagonal.
        const auto history = motion == Motion::Map && size_ >= 6 && std::hypot(newest.x, newest.y) <= 2.0
            ? std::max(window, 12 * ms) : window;
        double x = 0, y = 0, olderX = 0, olderY = 0;
        HostTime covered = 0;
        for (size_t i = 0; i < size_ && covered < history; ++i) {
            const auto& r = reports_[(head_ + reports_.size() - i) % reports_.size()];
            const auto span = std::min(history - covered, r.period);
            const auto recent = std::clamp<HostTime>(window - covered, 0, span);
            const double weight = double(recent) / r.period;
            x += r.x * weight;
            y += r.y * weight;
            if (span > recent) {
                const double olderWeight = double(span - recent) / r.period;
                olderX += r.x * olderWeight;
                olderY += r.y * olderWeight;
            }
            covered += span;
        }
        const auto recentTime = std::min(window, covered);
        vx_ = x * 1e7 / recentTime;
        vy_ = y * 1e7 / recentTime;
        if (covered > recentTime) {
            // Borrow the older slice only when headings agree. A sharp
            // corner or a fast sweep keeps the original short response.
            const double lengths = std::hypot(x, y) * std::hypot(olderX, olderY);
            if (lengths > 0.0) {
                const double cosine = (x * olderX + y * olderY) / lengths;
                const double alignment = std::clamp((cosine - .85) / .12, 0.0, 1.0);
                const double weight = alignment * std::clamp((1000.0 - std::hypot(vx_, vy_)) / 200.0, 0.0, 1.0);
                vx_ = std::lerp(vx_, (x + olderX) * 1e7 / covered, weight);
                vy_ = std::lerp(vy_, (y + olderY) * 1e7 / covered, weight);
            }
        }
    }

    Velocity velocity(HostTime now) const {
        std::lock_guard lock(mutex_);
        if (!size_) return {};
        const auto& last = reports_[head_];
        const HostTime age = std::max<HostTime>(0, now - last.time);
        const double gain = age >= end_ ? 0.0 : age <= hold_ ? 1.0 : double(end_ - age) / (end_ - hold_);
        return {vx_, vy_, gain};
    }

    Reading sample(HostTime now, double perCount) const {
        auto [x, y, gain] = velocity(now);
        x *= gain;
        y *= gain;
        const double speed = std::hypot(x, y);
        if (!speed) return {};
        const double rate = speed * perCount;
        const double response = std::pow(std::min(rate, 1.0), 1.0 / 1.8);
        // Veyra v2.2.2 physicalAxes: halfway between circular and axial
        // deadzone compensation. Zero motion always gives a neutral stick.
        const auto axis = [&](double direction) {
            if (!direction) return 0.0;
            const double start = .13 * (direction + std::copysign(1.0, direction)) * .5;
            return std::lerp(start, direction, response);
        };
        x = axis(x / speed);
        y = axis(y / speed);
        const double scale = 32767.0 / std::max(1.0, std::hypot(x, y));
        return {std::int16_t(std::lround(x * scale)), std::int16_t(std::lround(y * scale)), rate};
    }

private:
    static constexpr HostTime ms = 10'000; // monotonic 100 ns units
    static constexpr HostTime frame = 1'000 * ms / 60; // initial isolated count
    struct Report { HostTime time{}, period{}; double x{}, y{}; };
    mutable std::mutex mutex_;
    std::array<Report, 32> reports_{};
    size_t head_ = 0, size_ = 0;
    HostTime hold_ = 0, end_ = 0;
    double vx_ = 0, vy_ = 0;
};

} // namespace veyra::remoteplay
