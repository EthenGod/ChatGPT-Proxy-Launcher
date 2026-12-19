// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <algorithm>
#include <chrono>
#include <cmath>

namespace notice {
// Positions are relative to the stable window panel, never the moving scroll view.
struct ThumbBounds {
    double top=0, height=0;
    // A sudden shrink can put both ends below the new panel. Project the old
    // bounds together before interpolating, instead of bouncing off the bottom.
    ThumbBounds Resize(double previous,double next) const noexcept {
        if (previous<=20 || next<=20 || next>=previous || top+height<=next-10) return *this;
        const auto ratio=(next-20)/(previous-20);
        return {10+(top-10)*ratio,std::max(32.0,height*ratio)};
    }
    ThumbBounds Fit(double panelHeight) const noexcept {
        if (panelHeight<=20) return {};
        const auto size=std::min(height,panelHeight-20);
        return {std::clamp(top,10.0,std::max(10.0,panelHeight-10-size)),size};
    }
};
struct ThumbTransition {
    using Clock=std::chrono::steady_clock;
    ThumbBounds from{},target{};
    Clock::time_point start{};
    bool moving=false;

    void Retarget(ThumbBounds current,ThumbBounds next,Clock::time_point now,bool animate) noexcept {
        if (moving && animate && next.top==target.top && next.height==target.height) return;
        from=current;
        target=next;
        start=now;
        moving=animate && from.height>0 &&
            (std::abs(target.top-from.top)>0.5 || std::abs(target.height-from.height)>0.5);
    }
    ThumbBounds Sample(Clock::time_point now) noexcept {
        if (!moving) return target;
        const auto elapsed=std::chrono::duration<double,std::milli>(now-start).count();
        if (elapsed>=150) { moving=false; return target; }
        const auto u=std::max(0.0,elapsed/150.0);
        const auto t=u*(2-u);
        return {from.top+(target.top-from.top)*t,from.height+(target.height-from.height)*t};
    }
};
} // namespace notice
