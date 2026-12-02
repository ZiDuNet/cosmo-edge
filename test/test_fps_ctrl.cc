#include "catch_amalgamated.hpp"
/*
 * test_fps_ctrl.cc — FpsCtrl unit tests
 *
 * Tests frame rate control logic: IsFilter behavior with different
 * real/ctrl fps combinations.
 */
#include "util/FpsCtrl.h"

using namespace cosmo::util;

TEST_CASE("FpsCtrl: zero real fps filters everything", "[fps-ctrl]") {
    FpsCtrl ctrl(0.0f, 10.0f);

    SECTION("Frame 0 is filtered") {
        REQUIRE(ctrl.IsFilter(0) == true);
    }

    SECTION("Frame 100 is filtered") {
        REQUIRE(ctrl.IsFilter(100) == true);
    }
}

TEST_CASE("FpsCtrl: zero ctrl fps does not filter", "[fps-ctrl]") {
    FpsCtrl ctrl(25.0f, 0.0f);

    SECTION("Frame 0 passes") {
        REQUIRE(ctrl.IsFilter(0) == false);
    }

    SECTION("Frame 10 passes") {
        REQUIRE(ctrl.IsFilter(10) == false);
    }
}

TEST_CASE("FpsCtrl: real fps <= ctrl fps does not filter", "[fps-ctrl]") {
    FpsCtrl ctrl(25.0f, 30.0f);

    REQUIRE(ctrl.IsFilter(0) == false);
    REQUIRE(ctrl.IsFilter(5) == false);
    REQUIRE(ctrl.IsFilter(24) == false);
}

TEST_CASE("FpsCtrl: downsampling from 25fps to 5fps", "[fps-ctrl]") {
    FpsCtrl ctrl(25.0f, 5.0f);

    // Count how many frames pass out of 25
    int pass_count = 0;
    for (size_t i = 0; i < 25; ++i) {
        if (!ctrl.IsFilter(i)) {
            ++pass_count;
        }
    }

    SECTION("Approximately 5 frames pass per 25") {
        REQUIRE(pass_count == 5);
    }
}

TEST_CASE("FpsCtrl: downsampling from 30fps to 10fps", "[fps-ctrl]") {
    FpsCtrl ctrl(30.0f, 10.0f);

    int pass_count = 0;
    for (size_t i = 0; i < 30; ++i) {
        if (!ctrl.IsFilter(i)) {
            ++pass_count;
        }
    }

    REQUIRE(pass_count == 10);
}

TEST_CASE("FpsCtrl: ChangeFps", "[fps-ctrl]") {
    FpsCtrl ctrl(25.0f, 25.0f);
    // Initially no filtering
    REQUIRE(ctrl.IsFilter(0) == false);

    // Change to downsample
    ctrl.ChangeFps(25.0f, 5.0f);
    int pass_count = 0;
    for (size_t i = 0; i < 25; ++i) {
        if (!ctrl.IsFilter(i)) {
            ++pass_count;
        }
    }
    REQUIRE(pass_count == 5);
}

TEST_CASE("FpsCtrl: GetRealFps and SetRealFps", "[fps-ctrl]") {
    FpsCtrl ctrl(25.0f, 10.0f);
    REQUIRE(ctrl.GetRealFps() == Catch::Approx(25.0));

    ctrl.SetRealFps(30.0f);
    REQUIRE(ctrl.GetRealFps() == Catch::Approx(30.0));
}

TEST_CASE("FpsCtrl: time gate admits a source already at the target rate", "[fps-ctrl]") {
    FpsCtrl ctrl(0.0f, 5.0f);
    const auto start = std::chrono::steady_clock::time_point{};

    int admitted = 0;
    // 4.8-5.3 FPS: nominal 200 ms period with +/-10 ms scheduler jitter.
    int ms = 0;
    for (int i = 0; i < 25; ++i) {
        ms += (i % 2 == 0) ? 190 : 210;
        if (!ctrl.IsFilter(0, 5.0f, start + std::chrono::milliseconds(ms))) {
            ++admitted;
        }
    }

    // A source that is already at (or below) the configured rate must not be
    // starved by jitter; every frame is admitted.
    REQUIRE(admitted == 25);
}

TEST_CASE("FpsCtrl: time gate limits a faster source to the target rate", "[fps-ctrl]") {
    FpsCtrl ctrl(0.0f, 5.0f);
    const auto start = std::chrono::steady_clock::time_point{};

    int admitted = 0;
    for (int ms = 0; ms <= 2000; ms += 40) {
        if (!ctrl.IsFilter(0, 5.0f, start + std::chrono::milliseconds(ms))) {
            ++admitted;
        }
    }

    // 25 FPS input, 5 FPS ceiling: the initial 1.5-frame burst plus ~5/s
    // steady state.
    REQUIRE(admitted >= 10);
    REQUIRE(admitted <= 12);
}

TEST_CASE("FpsCtrl: time gate does not replay a backlog after a stall", "[fps-ctrl]") {
    FpsCtrl ctrl(0.0f, 5.0f);
    const auto start = std::chrono::steady_clock::time_point{};

    REQUIRE_FALSE(ctrl.IsFilter(0, 5.0f, start));
    REQUIRE(ctrl.IsFilter(0, 5.0f, start + std::chrono::milliseconds(40)));
    // A 3 s stall refills the bucket to its 1.5-frame capacity, so one frame
    // passes immediately.
    REQUIRE_FALSE(ctrl.IsFilter(0, 5.0f, start + std::chrono::seconds(3)));
    // The remaining half token must not admit a second frame immediately.
    REQUIRE(ctrl.IsFilter(0, 5.0f, start + std::chrono::milliseconds(3040)));
    REQUIRE_FALSE(ctrl.IsFilter(0, 5.0f, start + std::chrono::milliseconds(3240)));
    REQUIRE(ctrl.IsFilter(0, 5.0f, start + std::chrono::milliseconds(3280)));
}
