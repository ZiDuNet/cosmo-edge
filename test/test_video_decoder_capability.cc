#include "catch_amalgamated.hpp"
#include "media/VideoDecoder.h"

#include <algorithm>

TEST_CASE("Video decoder capability uses a deterministic backend", "[media][decoder][capability]") {
    const auto h264 = cosmo::media::VideoDecoder::Probe(cosmo::media::VideoCodecType::kH264);
    const auto h265 = cosmo::media::VideoDecoder::Probe(cosmo::media::VideoCodecType::kH265);

    CHECK(h264.available);
    CHECK_FALSE(h264.backend.empty());
    CHECK_FALSE(h264.implementation.empty());
    CHECK_FALSE(h264.detail.empty());
    CHECK_FALSE(h264.backends.empty());
    CHECK(h265.available);
    CHECK_FALSE(h265.backend.empty());
    CHECK_FALSE(h265.implementation.empty());
    CHECK_FALSE(h265.detail.empty());
    CHECK_FALSE(h265.backends.empty());

    const auto software_h264 = std::find_if(
        h264.backends.begin(), h264.backends.end(),
        [](const cosmo::media::VideoDecoderBackendCapability& item) { return item.mode == "software"; });
    REQUIRE(software_h264 != h264.backends.end());
    CHECK(software_h264->available);

#ifdef COSMO_MEDIA_USE_ROCKCHIP_BACKEND
    CHECK(h264.implementation == "rockchip-mpp-vpu");
    CHECK(h265.implementation == "rockchip-mpp-vpu");
    const auto mpp_h264 = std::find_if(
        h264.backends.begin(), h264.backends.end(),
        [](const cosmo::media::VideoDecoderBackendCapability& item) { return item.mode == "mpp"; });
    REQUIRE(mpp_h264 != h264.backends.end());
    CHECK(h264.backend == (mpp_h264->available ? "rockchip-mpp-rga" : "ffmpeg-software-fallback"));
#elif defined(COSMO_MEDIA_USE_SOPHON_BACKEND)
    CHECK(h264.backend == "sophon-vpu");
    CHECK(h265.backend == "sophon-vpu");
    const auto vpu_h264 = std::find_if(
        h264.backends.begin(), h264.backends.end(),
        [](const cosmo::media::VideoDecoderBackendCapability& item) { return item.mode == "vpu"; });
    REQUIRE(vpu_h264 != h264.backends.end());
    CHECK(vpu_h264->available);
#else
    const auto selected = std::find_if(
        h264.backends.begin(), h264.backends.end(),
        [&h264](const cosmo::media::VideoDecoderBackendCapability& item) {
            return item.backend == h264.backend;
        });
    REQUIRE(selected != h264.backends.end());
    CHECK(selected->available);
#endif
}
