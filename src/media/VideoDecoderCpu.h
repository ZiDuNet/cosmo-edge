#pragma once

#include <cstdint>

#ifdef __cplusplus
extern "C" {
#endif
#include "libavcodec/avcodec.h"
#include "libavutil/hwcontext.h"
#ifdef __cplusplus
}
#endif

#include "media/VideoDecoder.h"

namespace cosmo {
namespace media {

    /// CPU-backend video decoder — uses FFmpeg software codec (libavcodec).
    /// Provides the same interface as VideoDecoderSophon but without
    /// any hardware device dependency.
    class VideoDecoderCpu : public VideoDecoder {
    public:
        explicit VideoDecoderCpu(size_t name, VideoDecoderMode mode = VideoDecoderMode::kAuto);

        ~VideoDecoderCpu() override;

        bool Open() override;
        bool Close() override;

        bool IsOpened() override;

        bool SendPacket(const uint8_t* pkt, size_t len, int64_t frame_idx) override;

        VideoFramePtr GetFrame() override;
        DecodedVideoFrame GetDecodedFrame() override;

        static VideoDecoderCapability ProbeCapability(VideoCodecType type);

    private:
        bool OpenSoftware();
        bool OpenHardware(VideoDecoderMode mode);
        bool FallbackToSoftware();
        bool AllocateFrameBuffers();
        static AVPixelFormat GetHwFormat(AVCodecContext* context, const AVPixelFormat* formats);

        /// Copy decoded AVFrame (YUV420P) data into a VideoFrame's host-memory Block.
        bool CopyAVFrameToVideoFrame(AVFrame* src, VideoFramePtr dst);
        VideoFramePtr MaterializeAVFrame(AVFrame* source, bool hardware_frame, uint64_t frame_index);

        VideoDecoderMode mode_{VideoDecoderMode::kAuto};
        VideoDecoderMode active_mode_{VideoDecoderMode::kAuto};
        AVCodecContext* codec_ctx_{nullptr};
        AVFrame* av_frame_{nullptr};
        AVPacket* av_packet_{nullptr};
        AVBufferRef* hw_device_ctx_{nullptr};
        AVPixelFormat hw_pixel_format_{AV_PIX_FMT_NONE};

        bool auto_fallback_available_{false};
        bool opened_{false};
    };

}  // namespace media
}  // namespace cosmo
