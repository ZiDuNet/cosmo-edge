// FpsCtrl — Frame rate control utility.

#include "util/FpsCtrl.h"

#include <algorithm>
#include <cmath>

#include "util/Log.h"
#include "util/VideoInfo.h"

namespace cosmo::util {

FpsCtrl::FpsCtrl(float real_fps, float ctrl_fps) {
    ChangeFps(real_fps, ctrl_fps);
}

void FpsCtrl::ChangeFps(float real_fps, float ctrl_fps) {
    real_fps_ = real_fps;
    ctrl_fps_ = ctrl_fps;

    i_real_fps_ = static_cast<int64_t>(std::round(real_fps_ * kFpsMultiCount));
    i_ctrl_fps_ = static_cast<int64_t>(std::round(ctrl_fps_ * kFpsMultiCount));
    tokens_     = kTokenCapacity;
}

bool FpsCtrl::IsFilter(size_t frame_index) const {
    if (i_real_fps_ <= 0) {
        return true;  // Filter directly if real fps is less than or equal to 0
    }

    if (i_ctrl_fps_ <= 0) {
        return false;  // Do not control if target fps is less than or equal to 0
    }

    if (i_real_fps_ <= i_ctrl_fps_) {
        return false;  // Do not control if real fps is less than target fps
    }

    if ((static_cast<int64_t>(frame_index) * i_ctrl_fps_ % i_real_fps_) < i_ctrl_fps_) {
        return false;
    }

    return true;
}

bool FpsCtrl::IsFilter(size_t frame_index, float ctrl_fps,
                       std::chrono::steady_clock::time_point frame_time_point) {
    static_cast<void>(frame_index);
    if ((ctrl_fps <= 0.0f) || (static_cast<double>(ctrl_fps) >= media::kFpsCtrlMaxFps)) {
        return false;
    }

    // This overload is used on live sources where the measured source FPS is
    // either still unknown or unstable.  A plain interval gate rejects any
    // frame that arrives a few milliseconds early, which systematically
    // starves a 4.8 FPS upstream that is nominally configured for 5 FPS
    // (observed: alternating 2.1 / 4.8 FPS channels on one detector).
    // A token bucket keeps the long-run ceiling at ctrl_fps while absorbing
    // that jitter, so an upstream already at or below the target passes
    // every frame.
    if (!first_frame_processed_) {
        last_distribute_time_point_ = frame_time_point;
        first_frame_processed_      = true;
        tokens_                     = kTokenCapacity - 1.0;
        return false;
    }

    double elapsed = std::chrono::duration<double>(frame_time_point - last_distribute_time_point_).count();
    if (elapsed < 0.0) {
        elapsed = 0.0;
    }
    last_distribute_time_point_ = frame_time_point;

    tokens_ = std::min(kTokenCapacity, tokens_ + elapsed * static_cast<double>(ctrl_fps));
    if (tokens_ < 1.0) {
        return true;
    }

    tokens_ -= 1.0;
    return false;
}

double FpsCtrl::GetRealFps() const {
    return real_fps_;
}

void FpsCtrl::SetRealFps(float real_fps) {
    real_fps_   = real_fps;
    i_real_fps_ = static_cast<int64_t>(std::round(real_fps_ * kFpsMultiCount));
}

}  // namespace cosmo::util
