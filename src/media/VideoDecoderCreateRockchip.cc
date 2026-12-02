#include "media/VideoDecoder.h"
#include "media/VideoDecoderCpu.h"
#include "media/VideoDecoderRockchip.h"

namespace cosmo::media {

std::unique_ptr<VideoDecoder> VideoDecoder::Create(size_t name, void* media_handle) {
    return Create(name, media_handle, VideoDecoderMode::kAuto);
}

std::unique_ptr<VideoDecoder> VideoDecoder::Create(size_t name, void* media_handle,
                                                   VideoDecoderMode mode) {
    static_cast<void>(media_handle);
    if (mode == VideoDecoderMode::kSoftware || mode == VideoDecoderMode::kNvdec ||
        mode == VideoDecoderMode::kVaapi || mode == VideoDecoderMode::kVpu) {
        return std::make_unique<VideoDecoderCpu>(name, mode);
    }
    return std::make_unique<VideoDecoderRockchip>(name);
}

VideoDecoderCapability VideoDecoder::Probe(VideoCodecType type) {
    return VideoDecoderRockchip::ProbeCapability(type);
}

}  // namespace cosmo::media
