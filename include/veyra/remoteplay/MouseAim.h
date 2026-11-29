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

    // The 100% baseline is 16 cm/s at the reference 1300 DPI. Other devices
    // can use the existing aim slider without changing their desktop DPI.
    static constexpr double fullSpeedCounts = 1300.0 * 16.0 / 2.54;

    void clear() {
        std::lock_guard lock(mutex_);
        size_ = 0;
    }

    void move(int dx, int dy, HostTime now, bool panning = false) {
        if (!dx && !dy) return;
        std::lock_guard lock(mutex_);
        auto& last = reports_[head_];
        if (size_ && now < last.time) return;
        const HostTime gap = size_ ? now - last.time : 0;
        // Forget a genuine pause. A reversal starts contributing on this
        // report, without averaging in the previous camera direction.
        if (gap > 32 * ms || (size_ && dx * vx_ + dy * vy_ < 0.0)) size_ = 0;
        if (size_ && now / ms == last.time / ms) {
            last.x += dx;
            last.y += dy;
        } else {
            const bool single = std::abs(double(dx)) + std::abs(double(dy)) == 1.0;
            const HostTime period = gap && gap <= 32 * ms ? std::max(ms, gap)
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
        if (panning && std::hypot(newest.x, newest.y) <= 3.0) {
            // An integer count can take e.g. 8, 8 and 9 ms at constant
            // speed. Two equal gaps alone cannot predict the next deadline.
            HostTime longest = newest.period, shortest = newest.period;
            for (size_t i = 1; i < std::min<size_t>(size_, 4); ++i) {
                const auto& r = reports_[(head_ + reports_.size() - i) % reports_.size()];
                longest = std::max(longest, r.period);
                shortest = std::min(shortest, r.period);
            }
            if (longest >= 4 * ms) {
                const auto pair = newest.period + previousPeriod;
                window = std::clamp(pair >= 24 * ms ? pair : 3 * longest, 16 * ms, 48 * ms);
                hold_ = std::min(24 * ms, longest + ms);
                end_ = std::min(24 * ms, hold_ + std::min(longest - shortest, 2 * ms));
            }
        }
        double x = 0, y = 0;
        HostTime covered = 0;
        for (size_t i = 0; i < size_ && covered < window; ++i) {
            const auto& r = reports_[(head_ + reports_.size() - i) % reports_.size()];
            const auto span = std::min(window - covered, r.period);
            const double weight = double(span) / r.period;
            x += r.x * weight;
            y += r.y * weight;
            covered += span;
        }
        vx_ = x * 1e7 / covered;
        vy_ = y * 1e7 / covered;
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
