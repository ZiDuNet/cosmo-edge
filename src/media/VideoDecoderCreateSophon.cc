// VideoDecoderCreateSophon.cc — Sophon backend factory for VideoDecoder.
// Compiled only when COSMO_MEDIA_USE_SOPHON_BACKEND is ON (CMake file-level switching).

#include "media/VideoDecoder.h"
#include "media/VideoDecoderCpu.h"
#include "media/VideoDecoderSophon.h"

namespace cosmo {
namespace media {

    std::unique_ptr<VideoDecoder> VideoDecoder::Create(size_t name, void* mediaHandle) {
        return Create(name, mediaHandle, VideoDecoderMode::kAuto);
    }

    std::unique_ptr<VideoDecoder> VideoDecoder::Create(size_t name, void* mediaHandle,
                                                       VideoDecoderMode mode) {
        if (mode == VideoDecoderMode::kSoftware || mode == VideoDecoderMode::kNvdec ||
            mode == VideoDecoderMode::kVaapi || mode == VideoDecoderMode::kMpp) {
            static_cast<void>(mediaHandle);
            return std::make_unique<VideoDecoderCpu>(name, mode);
        }
        return std::make_unique<VideoDecoderSophon>(name, mediaHandle);
    }

    VideoDecoderCapability VideoDecoder::Probe(VideoCodecType type) {
        return VideoDecoderSophon::Probe(type);
    }

}  // namespace media
}  // namespace cosmo
