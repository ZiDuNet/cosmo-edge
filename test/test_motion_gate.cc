#include <cstdint>
#include <memory>

#include "catch_amalgamated.hpp"
#include "flow/channel/MotionGate.h"
#include "support/ScopedFrameMemoryPool.h"

namespace media = cosmo::media;
using cosmo::MotionGate;
using cosmo::MotionGateConfig;
using cosmo::MotionGateMode;
using cosmo::MotionGateState;
using cosmo::media::VideoFrame;

namespace {

VideoFramePtr MakeI420Frame(int width, int height, uint8_t background, int rect_x = -1, int rect_y = -1,
                            int rect_width = 0, int rect_height = 0) {
    auto frame = std::make_shared<VideoFrame>(width, height, media::PixelFormat::PIXEL_I420);
    REQUIRE(frame->Active());
    auto* data = frame->GetData();
    REQUIRE(data != nullptr);
    const auto y_size = static_cast<size_t>(width) * height;
    for (size_t i = 0; i < y_size; ++i) {
        data[i] = background;
    }
    for (size_t i = y_size; i < y_size + y_size / 2; ++i) {
        data[i] = 128;
    }
    if (rect_x >= 0 && rect_y >= 0 && rect_width > 0 && rect_height > 0) {
        for (int y = rect_y; y < rect_y + rect_height; ++y) {
            for (int x = rect_x; x < rect_x + rect_width; ++x) {
                data[static_cast<size_t>(y) * width + x] = 210;
            }
        }
    }
    return frame;
}

MotionGateConfig TestConfig() {
    MotionGateConfig config;
    config.enabled              = true;
    config.mode                 = MotionGateMode::kHeartbeat;
    config.sensitivity          = 60;
    config.minAreaPercent       = 1.0;
    config.heartbeatSeconds     = 0;
    config.sampleIntervalFrames = 1;
    config.holdSeconds          = 2;
    config.warmupSamples        = 2;
    config.sampleWidth          = 320;
    config.sampleHeight         = 180;
    return config;
}

}  // namespace

TEST_CASE("MotionGate warms up and skips a static scene", "[motion-gate]") {
    cosmo::test::ScopedFrameMemoryPool memory_pool;
    MotionGate gate("static");
    gate.Configure(TestConfig());
    const auto static_frame = MakeI420Frame(32, 32, 50);

    auto first = gate.Evaluate(static_frame, 0, false);
    REQUIRE(first.pass);
    REQUIRE(first.sampled);
    REQUIRE(first.state == MotionGateState::kWarmup);

    auto second = gate.Evaluate(static_frame, 40, false);
    REQUIRE(second.pass);
    REQUIRE(second.sampled);

    auto idle = gate.Evaluate(static_frame, 80, false);
    REQUIRE_FALSE(idle.pass);
    REQUIRE(idle.state == MotionGateState::kIdle);
    REQUIRE(gate.Snapshot().skippedFrames == 1);
}

TEST_CASE("MotionGate reopens immediately for a moving region", "[motion-gate]") {
    cosmo::test::ScopedFrameMemoryPool memory_pool;
    MotionGate gate("motion");
    gate.Configure(TestConfig());
    const auto static_frame = MakeI420Frame(32, 32, 50);
    const auto moving_frame = MakeI420Frame(32, 32, 50, 8, 8, 12, 12);

    REQUIRE(gate.Evaluate(static_frame, 0, false).pass);
    REQUIRE(gate.Evaluate(static_frame, 40, false).pass);
    REQUIRE_FALSE(gate.Evaluate(static_frame, 80, false).pass);

    auto motion = gate.Evaluate(moving_frame, 120, false);
    REQUIRE(motion.pass);
    REQUIRE(motion.motion);
    REQUIRE(motion.state == MotionGateState::kActive);
    REQUIRE(motion.motionScore >= 0.01);

    // Motion hold keeps inference open without re-detecting every frame.
    REQUIRE(gate.Evaluate(static_frame, 160, false).pass);
}

TEST_CASE("MotionGate heartbeat still performs low-frequency inference", "[motion-gate]") {
    cosmo::test::ScopedFrameMemoryPool memory_pool;
    auto config             = TestConfig();
    config.heartbeatSeconds = 2;
    MotionGate gate("heartbeat");
    gate.Configure(config);
    const auto static_frame = MakeI420Frame(32, 32, 50);

    REQUIRE(gate.Evaluate(static_frame, 0, false).pass);
    REQUIRE(gate.Evaluate(static_frame, 40, false).pass);
    REQUIRE_FALSE(gate.Evaluate(static_frame, 80, false).pass);

    auto heartbeat = gate.Evaluate(static_frame, 3000, false);
    REQUIRE(heartbeat.pass);
    REQUIRE(heartbeat.sampled);
    REQUIRE_FALSE(heartbeat.motion);
}

TEST_CASE("MotionGate always and preview bypass never suppress frames", "[motion-gate]") {
    cosmo::test::ScopedFrameMemoryPool memory_pool;
    auto always_config = TestConfig();
    always_config.mode = MotionGateMode::kAlways;
    MotionGate always("always");
    always.Configure(always_config);
    const auto static_frame = MakeI420Frame(32, 32, 50);
    for (int i = 0; i < 10; ++i) {
        REQUIRE(always.Evaluate(static_frame, i * 40, false).pass);
    }

    MotionGate preview("preview");
    preview.Configure(TestConfig());
    REQUIRE(preview.Evaluate(static_frame, 0, false).pass);
    REQUIRE(preview.Evaluate(static_frame, 40, false).pass);
    REQUIRE_FALSE(preview.Evaluate(static_frame, 80, false).pass);
    REQUIRE(preview.Evaluate(static_frame, 120, true).pass);
    REQUIRE(preview.Evaluate(static_frame, 160, true).pass);
    // Returning from preview resets background, so the next frame warms up and passes.
    auto resumed = preview.Evaluate(static_frame, 200, false);
    REQUIRE(resumed.pass);
    REQUIRE(resumed.state == MotionGateState::kWarmup);
}

TEST_CASE("Disabled MotionGate is transparent", "[motion-gate]") {
    cosmo::test::ScopedFrameMemoryPool memory_pool;
    MotionGate gate("disabled");
    auto config    = TestConfig();
    config.enabled = false;
    gate.Configure(config);
    const auto frame = MakeI420Frame(32, 32, 50);
    auto result      = gate.Evaluate(frame, 0, false);
    REQUIRE(result.pass);
    REQUIRE_FALSE(result.sampled);
    REQUIRE(result.state == MotionGateState::kDisabled);
}
