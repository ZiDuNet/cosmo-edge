#include "flow/channel/MotionGate.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>

#include "util/Log.h"

namespace cosmo {
namespace {
    constexpr size_t kMotionBlockSize    = 8;
    constexpr double kSceneResetFraction = 0.55;

    size_t AlignEven(size_t value) {
        return std::max<size_t>(2, value + (value & 1U));
    }

    uint8_t PixelLuma(media::PixelFormat format, const uint8_t* data, size_t pixel_index) {
        switch (format) {
            case media::PixelFormat::PIXEL_I420:
            case media::PixelFormat::PIXEL_NV12:
            case media::PixelFormat::PIXEL_NV21:
                return data[pixel_index];
            case media::PixelFormat::PIXEL_YUYV:
            case media::PixelFormat::PIXEL_YVYU:
                return data[(pixel_index & ~size_t{1})];
            case media::PixelFormat::PIXEL_UYVY:
                return data[(pixel_index & ~size_t{1}) + 1];
            case media::PixelFormat::PIXEL_RGB8:
            case media::PixelFormat::PIXEL_RGBA8: {
                const auto* pixel = data + pixel_index * (format == media::PixelFormat::PIXEL_RGBA8 ? 4 : 3);
                return static_cast<uint8_t>((77 * pixel[0] + 150 * pixel[1] + 29 * pixel[2]) >> 8);
            }
            case media::PixelFormat::PIXEL_BGR8:
            case media::PixelFormat::PIXEL_BGRA8: {
                const auto* pixel = data + pixel_index * (format == media::PixelFormat::PIXEL_BGRA8 ? 4 : 3);
                return static_cast<uint8_t>((29 * pixel[0] + 150 * pixel[1] + 77 * pixel[2]) >> 8);
            }
            default:
                return 0;
        }
    }

    bool SupportsLuma(media::PixelFormat format) {
        switch (format) {
            case media::PixelFormat::PIXEL_I420:
            case media::PixelFormat::PIXEL_NV12:
            case media::PixelFormat::PIXEL_NV21:
            case media::PixelFormat::PIXEL_YUYV:
            case media::PixelFormat::PIXEL_YVYU:
            case media::PixelFormat::PIXEL_UYVY:
            case media::PixelFormat::PIXEL_RGB8:
            case media::PixelFormat::PIXEL_RGBA8:
            case media::PixelFormat::PIXEL_BGR8:
            case media::PixelFormat::PIXEL_BGRA8:
                return true;
            default:
                return false;
        }
    }

    double PixelThreshold(int sensitivity) {
        const auto clamped = std::clamp(sensitivity, 1, 99);
        return 6.0 + static_cast<double>(99 - clamped) * 0.30;
    }
}  // namespace

MotionGate::MotionGate(std::string channelId) : channel_id_(std::move(channelId)) {}

void MotionGate::Configure(const MotionGateConfig& config) {
    std::lock_guard<std::mutex> lock(mutex_);
    config_.enabled              = config.enabled;
    config_.mode                 = config.mode;
    config_.sensitivity          = std::clamp(config.sensitivity, 1, 99);
    config_.minAreaPercent       = std::clamp(config.minAreaPercent, 0.01, 20.0);
    config_.heartbeatSeconds     = std::clamp(config.heartbeatSeconds, 0, 3600);
    config_.sampleIntervalFrames = std::clamp(config.sampleIntervalFrames, 1, 30);
    config_.holdSeconds          = std::clamp(config.holdSeconds, 1, 60);
    config_.warmupSamples        = std::clamp(config.warmupSamples, 2, 300);
    config_.sampleWidth          = std::clamp(config.sampleWidth, 32, 640);
    config_.sampleHeight         = std::clamp(config.sampleHeight, 16, 480);
    ResetLocked();
    LOG_INFO(
        "[MotionGate:{}] enabled:{} mode:{} sensitivity:{} minArea:{:.2f}% heartbeat:{}s "
        "sampleEvery:{}f hold:{}s",
        channel_id_, config_.enabled, ModeName(config_.mode), config_.sensitivity, config_.minAreaPercent,
        config_.heartbeatSeconds, config_.sampleIntervalFrames, config_.holdSeconds);
}

void MotionGate::Reset() {
    std::lock_guard<std::mutex> lock(mutex_);
    ResetLocked();
}

void MotionGate::ResetLocked() {
    state_                  = config_.enabled ? MotionGateState::kWarmup : MotionGateState::kDisabled;
    warmup_remaining_       = config_.warmupSamples;
    background_initialized_ = false;
    bypass_active_          = false;
    motion_score_           = 0.0;
    frame_index_            = 0;
    sampled_frames_         = 0;
    skipped_frames_         = 0;
    last_motion_at_ms_      = 0;
    last_pass_at_ms_        = 0;
    last_sample_at_ms_      = 0;
    sample_width_           = 0;
    sample_height_          = 0;
    total_pixels_           = 0;
    mean_.clear();
    variance_.clear();
    sample_.clear();
    mask_.clear();
    block_visited_.clear();
    block_stack_.clear();
}

bool MotionGate::Enabled() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return config_.enabled;
}

MotionGateResult MotionGate::Evaluate(const VideoFramePtr& frame, int64_t nowMs, bool bypass) {
    std::lock_guard<std::mutex> lock(mutex_);
    MotionGateResult result;
    result.state         = state_;
    result.motionScore   = motion_score_;
    result.skippedFrames = skipped_frames_;

    if (!config_.enabled) {
        state_       = MotionGateState::kDisabled;
        result.state = state_;
        result.pass  = true;
        return result;
    }
    if (config_.mode == MotionGateMode::kAlways) {
        state_         = MotionGateState::kBypassed;
        result.state   = state_;
        result.pass    = true;
        result.sampled = false;
        return result;
    }
    if (bypass) {
        if (!bypass_active_) {
            // Preview and capture must not teach the static-scene background.
            ResetLocked();
        }
        bypass_active_ = true;
        state_         = MotionGateState::kBypassed;
        result.state   = state_;
        result.pass    = true;
        return result;
    }
    if (bypass_active_) {
        ResetLocked();
    }

    ++frame_index_;
    const auto interval_due =
        frame_index_ == 1 || frame_index_ % static_cast<uint64_t>(config_.sampleIntervalFrames) == 0;
    const auto heartbeat_ms  = static_cast<int64_t>(config_.heartbeatSeconds) * 1000;
    const bool heartbeat_due = config_.mode == MotionGateMode::kHeartbeat && heartbeat_ms > 0 &&
                               last_pass_at_ms_ > 0 && nowMs - last_pass_at_ms_ >= heartbeat_ms;

    if (warmup_remaining_ > 0 && !interval_due) {
        state_           = MotionGateState::kWarmup;
        last_pass_at_ms_ = nowMs;
        result.state     = state_;
        result.pass      = true;
        return result;
    }
    if (!interval_due && !heartbeat_due) {
        result.pass = state_ == MotionGateState::kActive;
        if (!result.pass) {
            ++skipped_frames_;
        }
        result.skippedFrames = skipped_frames_;
        return result;
    }

    if (!BuildSample(frame)) {
        // Fail open: a transiently unreadable frame must never suppress alarms.
        result.pass      = true;
        result.state     = state_;
        last_pass_at_ms_ = nowMs;
        return result;
    }

    result.sampled     = true;
    result.motionScore = ComputeMotionScore();
    motion_score_      = result.motionScore;
    last_sample_at_ms_ = nowMs;
    ++sampled_frames_;

    const bool warmup = warmup_remaining_ > 0;
    UpdateBackground(warmup ? 0.18 : (result.motionScore > 0.0 ? 0.002 : 0.01));
    background_initialized_ = true;
    if (warmup) {
        --warmup_remaining_;
        state_           = MotionGateState::kWarmup;
        last_pass_at_ms_ = nowMs;
        result.state     = state_;
        result.pass      = true;
        return result;
    }

    // A sudden large-area change is usually lighting, focus, or camera motion.
    // Rebuild the background instead of staying permanently active.
    if (result.motionScore >= kSceneResetFraction) {
        mean_.assign(total_pixels_, 0.0F);
        variance_.assign(total_pixels_, 64.0F);
        background_initialized_ = false;
        warmup_remaining_       = config_.warmupSamples;
        state_                  = MotionGateState::kWarmup;
        last_motion_at_ms_      = nowMs;
        last_pass_at_ms_        = nowMs;
        result.motion           = true;
        result.state            = state_;
        result.pass             = true;
        return result;
    }

    result.motion = result.motionScore >= config_.minAreaPercent / 100.0;
    if (result.motion) {
        last_motion_at_ms_ = nowMs;
        state_             = MotionGateState::kActive;
    } else if (state_ == MotionGateState::kActive &&
               nowMs - last_motion_at_ms_ < static_cast<int64_t>(config_.holdSeconds) * 1000) {
        state_ = MotionGateState::kActive;
    } else {
        state_ = MotionGateState::kIdle;
    }

    result.pass = result.motion || state_ == MotionGateState::kActive;
    if (!result.pass && config_.mode == MotionGateMode::kHeartbeat && heartbeat_due) {
        result.pass = true;
    }
    if (!result.pass) {
        ++skipped_frames_;
    } else {
        last_pass_at_ms_ = nowMs;
    }
    result.state         = state_;
    result.skippedFrames = skipped_frames_;
    return result;
}

MotionGateSnapshot MotionGate::Snapshot() const {
    std::lock_guard<std::mutex> lock(mutex_);
    MotionGateSnapshot snapshot;
    snapshot.enabled        = config_.enabled;
    snapshot.mode           = config_.mode;
    snapshot.state          = state_;
    snapshot.motionScore    = motion_score_;
    snapshot.sampledFrames  = sampled_frames_;
    snapshot.skippedFrames  = skipped_frames_;
    snapshot.lastMotionAtMs = last_motion_at_ms_;
    snapshot.lastSampleAtMs = last_sample_at_ms_;
    return snapshot;
}

bool MotionGate::BuildSample(const VideoFramePtr& frame) {
    if (!frame || !frame->Active() || !SupportsLuma(frame->GetPixelFormat())) {
        return false;
    }
    const auto source_width  = frame->GetWidth();
    const auto source_height = frame->GetHeight();
    const auto* data         = frame->GetData();
    if (source_width == 0 || source_height == 0 || !data) {
        return false;
    }

    const double scale = std::min({1.0, static_cast<double>(config_.sampleWidth) / source_width,
                                   static_cast<double>(config_.sampleHeight) / source_height});
    const auto out_width =
        std::min(source_width,
                 AlignEven(static_cast<size_t>(std::llround(static_cast<double>(source_width) * scale))));
    const auto out_height =
        std::min(source_height,
                 AlignEven(static_cast<size_t>(std::llround(static_cast<double>(source_height) * scale))));
    if (out_width == 0 || out_height == 0) {
        return false;
    }

    if (out_width != sample_width_ || out_height != sample_height_) {
        sample_width_  = out_width;
        sample_height_ = out_height;
        total_pixels_  = sample_width_ * sample_height_;
        sample_.assign(total_pixels_, 0);
        mask_.assign(total_pixels_, 0);
        mean_.assign(total_pixels_, 0.0F);
        variance_.assign(total_pixels_, 64.0F);
        background_initialized_ = false;
    }

    const auto format = frame->GetPixelFormat();
    for (size_t y = 0; y < sample_height_; ++y) {
        const auto source_y = std::min(source_height - 1, y * source_height / sample_height_);
        for (size_t x = 0; x < sample_width_; ++x) {
            const auto source_x            = std::min(source_width - 1, x * source_width / sample_width_);
            sample_[y * sample_width_ + x] = PixelLuma(format, data, source_y * source_width + source_x);
        }
    }
    return true;
}

void MotionGate::UpdateBackground(double alpha) {
    if (!background_initialized_) {
        for (size_t i = 0; i < total_pixels_; ++i) {
            mean_[i]     = sample_[i];
            variance_[i] = 64.0F;
        }
        return;
    }

    for (size_t i = 0; i < total_pixels_; ++i) {
        const auto value  = static_cast<float>(sample_[i]);
        const auto delta  = value - mean_[i];
        const auto weight = mask_[i] ? std::min(alpha, 0.004) : alpha;
        mean_[i] += static_cast<float>(weight) * delta;
        variance_[i] += static_cast<float>(weight) * (delta * delta - variance_[i]);
        variance_[i] = std::clamp(variance_[i], 1.0F, 3600.0F);
    }
}

double MotionGate::ComputeMotionScore() {
    const auto pixel_threshold = PixelThreshold(config_.sensitivity);
    size_t moving_pixels       = 0;
    for (size_t i = 0; i < total_pixels_; ++i) {
        if (!background_initialized_) {
            mask_[i] = 0;
            continue;
        }
        const auto delta     = std::abs(static_cast<float>(sample_[i]) - mean_[i]);
        const auto deviation = std::sqrt(variance_[i] + 4.0F);
        const auto threshold = std::max(static_cast<float>(pixel_threshold), deviation * 2.5F);
        mask_[i]             = delta >= threshold ? 1 : 0;
        moving_pixels += mask_[i];
    }
    if (moving_pixels == 0 || total_pixels_ == 0) {
        return 0.0;
    }

    const auto block_width  = (sample_width_ + kMotionBlockSize - 1) / kMotionBlockSize;
    const auto block_height = (sample_height_ + kMotionBlockSize - 1) / kMotionBlockSize;
    const auto block_count  = block_width * block_height;
    std::vector<uint8_t> moving_blocks(block_count, 0);
    for (size_t by = 0; by < block_height; ++by) {
        for (size_t bx = 0; bx < block_width; ++bx) {
            const auto x0       = bx * kMotionBlockSize;
            const auto y0       = by * kMotionBlockSize;
            const auto x1       = std::min(x0 + kMotionBlockSize, sample_width_);
            const auto y1       = std::min(y0 + kMotionBlockSize, sample_height_);
            size_t block_moving = 0;
            for (size_t y = y0; y < y1; ++y) {
                for (size_t x = x0; x < x1; ++x) {
                    block_moving += mask_[y * sample_width_ + x] ? 1 : 0;
                }
            }
            const auto block_pixels = (x1 - x0) * (y1 - y0);
            moving_blocks[by * block_width + bx] =
                block_moving >= std::max<size_t>(2, block_pixels / 6) ? 1 : 0;
        }
    }

    block_visited_.assign(block_count, 0);
    block_stack_.clear();
    double largest_component = 0.0;
    for (size_t by = 0; by < block_height; ++by) {
        for (size_t bx = 0; bx < block_width; ++bx) {
            const auto start = by * block_width + bx;
            if (!moving_blocks[start] || block_visited_[start]) {
                continue;
            }
            block_visited_[start] = 1;
            block_stack_.push_back(static_cast<int>(start));
            size_t component_pixels = 0;
            while (!block_stack_.empty()) {
                const auto current = static_cast<size_t>(block_stack_.back());
                block_stack_.pop_back();
                const auto cy = current / block_width;
                const auto cx = current % block_width;
                const auto x0 = cx * kMotionBlockSize;
                const auto y0 = cy * kMotionBlockSize;
                const auto x1 = std::min(x0 + kMotionBlockSize, sample_width_);
                const auto y1 = std::min(y0 + kMotionBlockSize, sample_height_);
                component_pixels += (x1 - x0) * (y1 - y0);

                for (int dy = -1; dy <= 1; ++dy) {
                    for (int dx = -1; dx <= 1; ++dx) {
                        if (dx == 0 && dy == 0) {
                            continue;
                        }
                        const auto nx = static_cast<int>(cx) + dx;
                        const auto ny = static_cast<int>(cy) + dy;
                        if (nx < 0 || ny < 0 || nx >= static_cast<int>(block_width) ||
                            ny >= static_cast<int>(block_height)) {
                            continue;
                        }
                        const auto next = static_cast<size_t>(ny) * block_width + nx;
                        if (moving_blocks[next] && !block_visited_[next]) {
                            block_visited_[next] = 1;
                            block_stack_.push_back(static_cast<int>(next));
                        }
                    }
                }
            }
            largest_component =
                std::max(largest_component, static_cast<double>(component_pixels) / total_pixels_);
        }
    }
    return largest_component;
}

const char* MotionGate::ModeName(MotionGateMode mode) {
    switch (mode) {
        case MotionGateMode::kRequireMotion:
            return "motion";
        case MotionGateMode::kHeartbeat:
            return "heartbeat";
        case MotionGateMode::kAlways:
            return "always";
    }
    return "heartbeat";
}

const char* MotionGate::StateName(MotionGateState state) {
    switch (state) {
        case MotionGateState::kDisabled:
            return "disabled";
        case MotionGateState::kWarmup:
            return "warmup";
        case MotionGateState::kActive:
            return "active";
        case MotionGateState::kIdle:
            return "idle";
        case MotionGateState::kBypassed:
            return "bypassed";
    }
    return "disabled";
}

}  // namespace cosmo
