// MotionGate — per-channel motion admission gate shared by all inference tasks.
//
// The gate samples a small gray image from the decoded Y plane, maintains a
// lightweight adaptive background model, and decides whether the current frame
// should reach inference. Preview/capture traffic bypasses the gate.

#pragma once

#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

#include "media/VideoFrame.h"

namespace cosmo {

enum class MotionGateMode {
    kRequireMotion,
    kHeartbeat,
    kAlways,
};

enum class MotionGateState {
    kDisabled,
    kWarmup,
    kActive,
    kIdle,
    kBypassed,
};

struct MotionGateConfig {
    bool enabled{false};
    MotionGateMode mode{MotionGateMode::kHeartbeat};
    int sensitivity{60};          // 1..99, larger is more sensitive.
    double minAreaPercent{0.15};  // Largest connected motion region, percent of frame.
    int heartbeatSeconds{15};     // Heartbeat inference while idle; 0 disables it.
    int sampleIntervalFrames{3};  // Analyze at most one in N decoded frames.
    int holdSeconds{2};           // Keep inference active after the last motion.
    int warmupSamples{10};        // Background warmup samples.
    int sampleWidth{320};         // Maximum sampling width (aspect preserved).
    int sampleHeight{180};        // Maximum sampling height (aspect preserved).
};

struct MotionGateResult {
    bool pass{true};
    bool sampled{false};
    bool motion{false};
    MotionGateState state{MotionGateState::kDisabled};
    double motionScore{0.0};
    uint64_t skippedFrames{0};
};

struct MotionGateSnapshot {
    bool enabled{false};
    MotionGateMode mode{MotionGateMode::kHeartbeat};
    MotionGateState state{MotionGateState::kDisabled};
    double motionScore{0.0};
    uint64_t sampledFrames{0};
    uint64_t skippedFrames{0};
    int64_t lastMotionAtMs{0};
    int64_t lastSampleAtMs{0};
};

class MotionGate {
public:
    explicit MotionGate(std::string channelId = {});

    void Configure(const MotionGateConfig& config);
    void Reset();

    [[nodiscard]] bool Enabled() const;
    [[nodiscard]] MotionGateResult Evaluate(const VideoFramePtr& frame, int64_t nowMs, bool bypass);
    [[nodiscard]] MotionGateSnapshot Snapshot() const;

    [[nodiscard]] static const char* ModeName(MotionGateMode mode);
    [[nodiscard]] static const char* StateName(MotionGateState state);

private:
    void ResetLocked();
    bool BuildSample(const VideoFramePtr& frame);
    void UpdateBackground(double alpha);
    double ComputeMotionScore();

    mutable std::mutex mutex_;
    std::string channel_id_;
    MotionGateConfig config_;
    MotionGateState state_{MotionGateState::kDisabled};

    std::vector<uint8_t> sample_;
    std::vector<uint8_t> mask_;
    std::vector<float> mean_;
    std::vector<float> variance_;
    std::vector<uint8_t> block_visited_;
    std::vector<int> block_stack_;

    size_t sample_width_{0};
    size_t sample_height_{0};
    size_t total_pixels_{0};
    uint64_t frame_index_{0};
    uint64_t sampled_frames_{0};
    uint64_t skipped_frames_{0};
    int warmup_remaining_{0};
    bool background_initialized_{false};
    bool bypass_active_{false};
    double motion_score_{0.0};
    int64_t last_motion_at_ms_{0};
    int64_t last_pass_at_ms_{0};
    int64_t last_sample_at_ms_{0};
};

}  // namespace cosmo
