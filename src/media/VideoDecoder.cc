// VideoDecoder — Video Decoder implementation.

#include "media/VideoDecoder.h"

#include <algorithm>
#include <cctype>
#include <iomanip>
#include <sstream>

#include "util/Log.h"

static constexpr const char* kTag = "[DECODER] ";

namespace cosmo {
namespace media {

    VideoDecoderMode ParseVideoDecoderMode(const std::string& mode, bool* valid) {
        std::string value;
        value.reserve(mode.size());
        for (const char ch : mode) {
            if (!std::isspace(static_cast<unsigned char>(ch))) {
                value.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
            }
        }
        if (value.empty() || value == "auto") {
            if (valid) {
                *valid = true;
            }
            return VideoDecoderMode::kAuto;
        }
        if (value == "software") {
            if (valid) {
                *valid = true;
            }
            return VideoDecoderMode::kSoftware;
        }
        if (value == "nvdec") {
            if (valid) {
                *valid = true;
            }
            return VideoDecoderMode::kNvdec;
        }
        if (value == "vaapi") {
            if (valid) {
                *valid = true;
            }
            return VideoDecoderMode::kVaapi;
        }
        if (value == "mpp") {
            if (valid) {
                *valid = true;
            }
            return VideoDecoderMode::kMpp;
        }
        if (value == "vpu") {
            if (valid) {
                *valid = true;
            }
            return VideoDecoderMode::kVpu;
        }
        if (valid) {
            *valid = false;
        }
        return VideoDecoderMode::kAuto;
    }

    const char* VideoDecoderModeName(VideoDecoderMode mode) {
        switch (mode) {
            case VideoDecoderMode::kAuto:
                return "auto";
            case VideoDecoderMode::kSoftware:
                return "software";
            case VideoDecoderMode::kNvdec:
                return "nvdec";
            case VideoDecoderMode::kVaapi:
                return "vaapi";
            case VideoDecoderMode::kMpp:
                return "mpp";
            case VideoDecoderMode::kVpu:
                return "vpu";
        }
        return "auto";
    }

    std::string NormalizeVideoDecoderMode(const std::string& mode, bool* valid) {
        return VideoDecoderModeName(ParseVideoDecoderMode(mode, valid));
    }

    DecodedVideoFrame::DecodedVideoFrame(VideoFramePtr frame) : frame_(std::move(frame)) {
        if (frame_) {
            frame_index_ = frame_->GetFrameIndex();
            width_       = frame_->GetWidth();
            height_      = frame_->GetHeight();
            format_      = frame_->GetPixelFormat();
        }
    }

    DecodedVideoFrame::DecodedVideoFrame(uint64_t frame_index, size_t width, size_t height,
                                         PixelFormat format, Materializer materializer,
                                         DiscardHandler discard_handler,
                                         NativeBufferExporter native_buffer_exporter)
        : frame_index_(frame_index),
          width_(width),
          height_(height),
          format_(format),
          materializer_(std::move(materializer)),
          discard_handler_(std::move(discard_handler)),
          native_buffer_exporter_(std::move(native_buffer_exporter)) {}

    bool DecodedVideoFrame::HasFrame() const {
        return frame_ != nullptr || static_cast<bool>(materializer_);
    }

    bool DecodedVideoFrame::IsDeferred() const {
        return frame_ == nullptr && static_cast<bool>(materializer_);
    }

    uint64_t DecodedVideoFrame::GetFrameIndex() const {
        return frame_ ? frame_->GetFrameIndex() : frame_index_;
    }

    size_t DecodedVideoFrame::GetWidth() const {
        return frame_ ? frame_->GetWidth() : width_;
    }

    size_t DecodedVideoFrame::GetHeight() const {
        return frame_ ? frame_->GetHeight() : height_;
    }

    PixelFormat DecodedVideoFrame::GetPixelFormat() const {
        return frame_ ? frame_->GetPixelFormat() : format_;
    }

    NativeVideoBufferPtr DecodedVideoFrame::ExportNativeBuffer() {
        if (!native_buffer_ && native_buffer_exporter_) {
            native_buffer_ = native_buffer_exporter_();
        }
        return native_buffer_;
    }

    VideoFramePtr DecodedVideoFrame::Materialize() {
        if (frame_) {
            return frame_;
        }
        if (!materializer_) {
            return nullptr;
        }

        auto materializer = std::move(materializer_);
        discard_handler_  = nullptr;
        frame_            = materializer();
        return frame_;
    }

    void DecodedVideoFrame::Discard() {
        if (IsDeferred() && discard_handler_) {
            discard_handler_();
        }
        frame_.reset();
        materializer_           = nullptr;
        discard_handler_        = nullptr;
        native_buffer_exporter_ = nullptr;
        native_buffer_.reset();
    }

    VideoDecoder::VideoDecoder(size_t name) : idx_name_("atomicDecoder_" + std::to_string(name)) {
        LOG_INFO("{} Construction", idx_name_);
    }

    VideoDecoder::~VideoDecoder() {}

    std::unique_ptr<VideoDecoder> VideoDecoder::Create(size_t name, void* media_handle,
                                                       const std::string& mode) {
        bool valid = true;
        const auto parsed = ParseVideoDecoderMode(mode, &valid);
        if (!valid) {
            LOG_WARN("{} unknown decoder mode '{}'; falling back to auto", kTag, mode);
        }
        return Create(name, media_handle, parsed);
    }

    void VideoDecoder::SetBackendName(const std::string& backend) {
        std::lock_guard<std::mutex> lock(backend_name_mtx_);
        backend_name_ = backend;
    }

    std::string VideoDecoder::GetBackendName() const {
        std::lock_guard<std::mutex> lock(backend_name_mtx_);
        return backend_name_;
    }

    void VideoDecoder::SetCodecType(VideoCodecType type, int valWidth, int valHeight) {
        codec_type_ = type;
        width_      = static_cast<size_t>(valWidth);
        height_     = static_cast<size_t>(valHeight);
    }

    size_t VideoDecoder::GetWidth() const {
        return width_;
    }

    size_t VideoDecoder::GetHeight() const {
        return height_;
    }

    DecodedVideoFrame VideoDecoder::DecodeFrame(const uint8_t* pkt, size_t len, int64_t frame_idx,
                                                bool& result) {
        auto send_result = SendPacket(pkt, len, frame_idx);
        send_pkt_cnt_ += 1;
        if (frame_idx % (25 * 60) == 0) {
            LOG_INFO("{} Decode {} Frames. Total Get Output {} Frames.", idx_name_, send_pkt_cnt_,
                     recv_frame_cnt_);
        }

        if (!send_result) {
            result = false;
            std::ostringstream prefix;
            const size_t prefix_size = pkt == nullptr ? 0 : std::min<size_t>(len, 6);
            for (size_t i = 0; i < prefix_size; ++i) {
                if (i != 0) {
                    prefix << ' ';
                }
                prefix << std::hex << std::setw(2) << std::setfill('0') << static_cast<unsigned int>(pkt[i]);
            }
            LOG_WARN("{}{} Frame Size:{} Decode Failed. frameIndex:{} data:{}", kTag, idx_name_, len,
                     frame_idx, prefix.str());
            return {};
        }

        result = true;

        auto frame = GetDecodedFrame();
        if (frame.HasFrame()) {
            recv_frame_cnt_ += 1;
        }

        return frame;
    }

    VideoFramePtr VideoDecoder::Decode(const uint8_t* pkt, size_t len, int64_t frame_idx, bool& result) {
        auto frame = DecodeFrame(pkt, len, frame_idx, result);
        return frame.Materialize();
    }

    DecodedVideoFrame VideoDecoder::GetDecodedFrame() {
        return DecodedVideoFrame(GetFrame());
    }

}  // namespace media
}  // namespace cosmo
