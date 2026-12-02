// VideoDecoderCpu — Video Decoder Cpu implementation.

#include "media/VideoDecoderCpu.h"

#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>

#ifdef __cplusplus
extern "C" {
#endif
#include "libavutil/hwcontext.h"
#include "libavutil/imgutils.h"
#include "libswscale/swscale.h"
#ifdef __cplusplus
}
#endif

#include "media/PixelFormatUtils.h"
#include "util/Log.h"

namespace cosmo {
namespace media {

    namespace {
        AVCodecID ToAvCodecId(VideoCodecType type) {
            if (type == VideoCodecType::kH264) {
                return AV_CODEC_ID_H264;
            }
            if (type == VideoCodecType::kH265) {
                return AV_CODEC_ID_HEVC;
            }
            return AV_CODEC_ID_NONE;
        }

        bool PathExists(const std::string& path) {
            std::error_code error;
            return std::filesystem::exists(path, error);
        }

        bool NvdecDevicePresent() {
            return PathExists("/dev/nvidiactl") || PathExists("/dev/nvidia0");
        }

        std::string VaapiDevicePath() {
            constexpr const char* kPreferred = "/dev/dri/renderD128";
            if (PathExists(kPreferred)) {
                return kPreferred;
            }
            std::error_code error;
            std::string selected;
            for (const auto& entry : std::filesystem::directory_iterator("/dev/dri", error)) {
                const auto name = entry.path().filename().string();
                if (selected.empty() && name.rfind("renderD", 0) == 0) {
                    selected = entry.path().string();
                }
            }
            return selected;
        }

        bool HwDeviceTypeSupported(AVHWDeviceType type) {
            for (auto current = av_hwdevice_iterate_types(AV_HWDEVICE_TYPE_NONE);
                 current != AV_HWDEVICE_TYPE_NONE; current = av_hwdevice_iterate_types(current)) {
                if (current == type) {
                    return true;
                }
            }
            return false;
        }

        bool CodecSupportsHwDevice(const AVCodec* codec, AVHWDeviceType type) {
            if (codec == nullptr) {
                return false;
            }
            for (int index = 0;; ++index) {
                const AVCodecHWConfig* config = avcodec_get_hw_config(codec, index);
                if (config == nullptr) {
                    break;
                }
                if (config->device_type == type &&
                    (config->methods & AV_CODEC_HW_CONFIG_METHOD_HW_DEVICE_CTX) != 0) {
                    return true;
                }
            }
            return false;
        }

        const char* HwDeviceTypeName(AVHWDeviceType type) {
            const char* name = av_hwdevice_get_type_name(type);
            return name ? name : "unknown";
        }

        // One CUDA context can back every NVDEC decoder in the process. Creating
        // a context per channel costs ~100 MB of VRAM and exhausts an 8 GB GPU
        // long before the channel count target is reached.
        AVBufferRef* AcquireSharedCudaDeviceContext() {
            struct SharedContext {
                std::mutex mutex;
                AVBufferRef* ref{nullptr};

                ~SharedContext() {
                    if (ref) {
                        av_buffer_unref(&ref);
                    }
                }

                AVBufferRef* Acquire() {
                    std::lock_guard<std::mutex> lock(mutex);
                    if (!ref) {
                        const auto create_ret =
                            av_hwdevice_ctx_create(&ref, AV_HWDEVICE_TYPE_CUDA, nullptr, nullptr, 0);
                        if (create_ret < 0) {
                            LOG_WARN("shared NVDEC CUDA context creation failed: {}", create_ret);
                            ref = nullptr;
                            return nullptr;
                        }
                        LOG_INFO("shared NVDEC CUDA context created (refs={})", 1);
                    }
                    return av_buffer_ref(ref);
                }
            };

            static SharedContext shared;
            return shared.Acquire();
        }
    }  // namespace

    VideoDecoderCpu::VideoDecoderCpu(size_t name, VideoDecoderMode mode)
        : VideoDecoder(name), mode_(mode) {}

    VideoDecoderCpu::~VideoDecoderCpu() {
        VideoDecoderCpu::Close();
    }

    bool VideoDecoderCpu::IsOpened() {
        return opened_;
    }

    VideoDecoderCapability VideoDecoderCpu::ProbeCapability(VideoCodecType type) {
        VideoDecoderCapability capability;
        const auto codec_id = ToAvCodecId(type);
        if (codec_id == AV_CODEC_ID_NONE) {
            capability.detail = "unsupported codec";
            capability.backend = "unsupported";
            return capability;
        }
        const auto* codec = avcodec_find_decoder(codec_id);
        if (codec == nullptr) {
            capability.backend = "ffmpeg-software";
            capability.detail  = "FFmpeg software decoder is unavailable";
            return capability;
        }

        VideoDecoderBackendCapability software;
        software.mode      = "software";
        software.backend   = "ffmpeg-software";
        software.available = true;
        software.detail    = "FFmpeg software decoder is registered";
        capability.backends.push_back(software);

        VideoDecoderBackendCapability nvdec;
        nvdec.mode      = "nvdec";
        nvdec.backend   = "ffmpeg-nvdec";
        nvdec.hardware  = true;
        const bool nvdec_runtime = NvdecDevicePresent() &&
                                   HwDeviceTypeSupported(AV_HWDEVICE_TYPE_CUDA) &&
                                   CodecSupportsHwDevice(codec, AV_HWDEVICE_TYPE_CUDA);
        nvdec.available = nvdec_runtime;
        nvdec.detail    = nvdec_runtime
                              ? "NVDEC/CUDA device nodes and FFmpeg hardware config are available"
                              : (NvdecDevicePresent()
                                     ? "NVIDIA device present, but FFmpeg CUDA/NVDEC support is unavailable"
                                     : "no NVIDIA device node");
        capability.backends.push_back(nvdec);

        VideoDecoderBackendCapability vaapi;
        vaapi.mode      = "vaapi";
        vaapi.backend   = "ffmpeg-vaapi";
        vaapi.hardware  = true;
        const auto vaapi_device = VaapiDevicePath();
        const bool vaapi_runtime = !vaapi_device.empty() &&
                                   HwDeviceTypeSupported(AV_HWDEVICE_TYPE_VAAPI) &&
                                   CodecSupportsHwDevice(codec, AV_HWDEVICE_TYPE_VAAPI);
        vaapi.available = vaapi_runtime;
        vaapi.detail    = vaapi_runtime
                              ? "VA-API render node and FFmpeg hardware config are available"
                              : (vaapi_device.empty()
                                     ? "no /dev/dri render node"
                                     : "render node present, but FFmpeg VA-API support is unavailable");
        capability.backends.push_back(vaapi);

        const auto preferred = nvdec.available ? &nvdec : (vaapi.available ? &vaapi : &software);
        capability.available      = preferred->available;
        capability.backend        = preferred->backend;
        capability.implementation = codec->name;
        capability.detail         = preferred == &software
                                        ? "Auto decoder selected FFmpeg software"
                                        : "Auto decoder selected " + preferred->backend;
        if (capability.available && preferred != &software) {
            capability.detail += "; software fallback is available";
        }
        return capability;
    }

    bool VideoDecoderCpu::Open() {
        Close();
        const auto codec_id = ToAvCodecId(codec_type_);
        if (codec_id == AV_CODEC_ID_NONE) {
            LOG_WARN("{} OpenDecoder unsupported codec type ({})", idx_name_, static_cast<int>(codec_type_));
            return false;
        }

        const auto* codec = avcodec_find_decoder(codec_id);
        if (!codec) {
            LOG_WARN("{} avcodec_find_decoder failed for codec_id {}", idx_name_, static_cast<int>(codec_id));
            return false;
        }

        if (mode_ == VideoDecoderMode::kAuto) {
            if (NvdecDevicePresent() && HwDeviceTypeSupported(AV_HWDEVICE_TYPE_CUDA)) {
                LOG_INFO("{} auto decoder probing nvdec (CUDA)", idx_name_);
                if (OpenHardware(VideoDecoderMode::kNvdec)) {
                    return true;
                }
                LOG_WARN("{} nvdec probe failed; trying vaapi", idx_name_);
            } else {
                LOG_INFO("{} auto decoder skipped nvdec (device or FFmpeg CUDA support unavailable)",
                         idx_name_);
            }

            const auto vaapi_device = VaapiDevicePath();
            if (!vaapi_device.empty() && HwDeviceTypeSupported(AV_HWDEVICE_TYPE_VAAPI)) {
                LOG_INFO("{} auto decoder probing vaapi on {}", idx_name_, vaapi_device);
                if (OpenHardware(VideoDecoderMode::kVaapi)) {
                    return true;
                }
                LOG_WARN("{} vaapi probe failed; falling back to software", idx_name_);
            } else {
                LOG_INFO("{} auto decoder skipped vaapi (device or FFmpeg VAAPI support unavailable)",
                         idx_name_);
            }

            LOG_WARN("{} auto decoder is using FFmpeg software fallback", idx_name_);
            return OpenSoftware();
        }

        if (mode_ == VideoDecoderMode::kSoftware) {
            return OpenSoftware();
        }

        if (mode_ == VideoDecoderMode::kNvdec || mode_ == VideoDecoderMode::kVaapi) {
            if (OpenHardware(mode_)) {
                return true;
            }
            LOG_WARN("{} requested {} decoder is unavailable; refusing silent software fallback",
                     idx_name_, VideoDecoderModeName(mode_));
            return false;
        }

        LOG_WARN("{} decoder mode '{}' is not available in the CPU media backend", idx_name_,
                 VideoDecoderModeName(mode_));
        return false;
    }

    bool VideoDecoderCpu::OpenSoftware() {
        const auto codec_id = ToAvCodecId(codec_type_);
        auto* codec         = avcodec_find_decoder(codec_id);
        if (!codec) {
            LOG_WARN("{} avcodec_find_decoder failed for codec_id {}", idx_name_, static_cast<int>(codec_id));
            return false;
        }

        codec_ctx_ = avcodec_alloc_context3(codec);
        if (!codec_ctx_) {
            LOG_WARN("{} avcodec_alloc_context3 failed", idx_name_);
            return false;
        }

        // Use single-threaded decoding — simpler and avoids concurrency issues
        codec_ctx_->thread_count = 1;

        if (avcodec_open2(codec_ctx_, codec, nullptr) < 0) {
            LOG_WARN("{} avcodec_open2 failed", idx_name_);
            avcodec_free_context(&codec_ctx_);
            return false;
        }

        if (!AllocateFrameBuffers()) {
            Close();
            return false;
        }

        opened_ = true;
        active_mode_             = VideoDecoderMode::kSoftware;
        auto_fallback_available_ = false;
        SetBackendName("ffmpeg-software");
        LOG_INFO("{} CPU decoder opened (codec_id={}, backend=ffmpeg-software)", idx_name_,
                 static_cast<int>(codec_id));
        return true;
    }

    bool VideoDecoderCpu::OpenHardware(VideoDecoderMode mode) {
        AVHWDeviceType device_type = AV_HWDEVICE_TYPE_NONE;
        std::string device;
        if (mode == VideoDecoderMode::kNvdec) {
            device_type = AV_HWDEVICE_TYPE_CUDA;
        } else if (mode == VideoDecoderMode::kVaapi) {
            device_type = AV_HWDEVICE_TYPE_VAAPI;
            device      = VaapiDevicePath();
            if (device.empty()) {
                LOG_WARN("{} no VAAPI render node is available", idx_name_);
                return false;
            }
        } else {
            return false;
        }

        const auto codec_id = ToAvCodecId(codec_type_);
        AVCodec* codec      = nullptr;
        AVDictionary* decoder_opts = nullptr;
        bool using_cuvid    = false;
        // Optional lower-resolution decode for NVDEC via the legacy cuvid
        // decoders. Full-resolution 1080p surfaces are the dominant per-frame
        // GPU/VRAM cost when many channels share one card; inference only needs
        // a 640-wide letterbox, so decoding 720p keeps detection detail while
        // roughly halving decode work. Opt-in only.
        if (mode == VideoDecoderMode::kNvdec) {
            const char* resize_env   = std::getenv("COSMO_NVDEC_RESIZE");
            const char* decoder_env  = std::getenv("COSMO_NVDEC_DECODER");
            const bool cuvid_enabled = (decoder_env != nullptr && std::strcmp(decoder_env, "cuvid") == 0) ||
                                       (resize_env != nullptr && *resize_env != '\0');
            if (cuvid_enabled) {
                const char* cuvid_name = codec_type_ == VideoCodecType::kH264   ? "h264_cuvid"
                                         : codec_type_ == VideoCodecType::kH265 ? "hevc_cuvid"
                                                                               : nullptr;
                int target_w = 0;
                int target_h = 0;
                std::string resize_spec;
                if (resize_env != nullptr && *resize_env != '\0') {
                    if (std::sscanf(resize_env, "%dx%d", &target_w, &target_h) != 2) {
                        // A single number means "fit inside NxN, preserving the
                        // source aspect ratio". Detection only needs the model's
                        // input scale, so decoding a 1080p stream straight to
                        // 640x360 cuts NVDEC work, PCIe traffic and the host
                        // color-convert pass to roughly a quarter.
                        char* end          = nullptr;
                        const long box     = std::strtol(resize_env, &end, 10);
                        const bool box_ok  = end != resize_env && *end == '\0' && box >= 64 && box <= 8192;
                        if (box_ok && width_ > 0 && height_ > 0) {
                            const double scale = std::min(static_cast<double>(box) / width_,
                                                          static_cast<double>(box) / height_);
                            target_w = std::max(2, static_cast<int>(std::lround(width_ * scale)) & ~1);
                            target_h = std::max(2, static_cast<int>(std::lround(height_ * scale)) & ~1);
                            resize_spec = std::to_string(target_w) + "x" + std::to_string(target_h);
                        } else if (!box_ok) {
                            LOG_WARN("{} invalid COSMO_NVDEC_RESIZE='{}' (expected WxH or fit box)",
                                     idx_name_, resize_env);
                            target_w = target_h = 0;
                        }
                    } else {
                        resize_spec = resize_env;
                    }
                }
                const bool smaller = target_w > 0 && target_h > 0 &&
                                     target_w < static_cast<int>(width_) &&
                                     target_h < static_cast<int>(height_);
                if (cuvid_name != nullptr && (smaller || target_w == 0)) {
                    codec = const_cast<AVCodec*>(avcodec_find_decoder_by_name(cuvid_name));
                    if (codec != nullptr) {
                        using_cuvid = true;
                        if (smaller) {
                            av_dict_set(&decoder_opts, "resize", resize_spec.c_str(), 0);
                        }
                        if (const char* surfaces = std::getenv("COSMO_NVDEC_SURFACES");
                            surfaces != nullptr && *surfaces != '\0') {
                            av_dict_set(&decoder_opts, "surfaces", surfaces, 0);
                        }
                        LOG_INFO("{} cuvid decode selected: {} resize={} surfaces={}", idx_name_, cuvid_name,
                                 smaller ? resize_spec : "source",
                                 std::getenv("COSMO_NVDEC_SURFACES") ? std::getenv("COSMO_NVDEC_SURFACES")
                                                                    : "auto");
                    } else {
                        LOG_WARN("{} cuvid decoder {} unavailable; using nvdec hwaccel", idx_name_, cuvid_name);
                    }
                }
            }
        }
        if (codec == nullptr) {
            codec = avcodec_find_decoder(codec_id);
        }
        if (!codec) {
            LOG_WARN("{} avcodec_find_decoder failed for codec_id {}", idx_name_, static_cast<int>(codec_id));
            return false;
        }

        AVBufferRef* device_ctx = nullptr;
        if (mode == VideoDecoderMode::kNvdec) {
            device_ctx = AcquireSharedCudaDeviceContext();
        } else {
            const auto create_ret = av_hwdevice_ctx_create(
                &device_ctx, device_type, device.empty() ? nullptr : device.c_str(), nullptr, 0);
            if (create_ret < 0) {
                LOG_WARN("{} av_hwdevice_ctx_create({}) failed: {}", idx_name_,
                         HwDeviceTypeName(device_type), create_ret);
                device_ctx = nullptr;
            }
        }
        if (!device_ctx) {
            LOG_WARN("{} hardware device context ({}) is unavailable", idx_name_,
                     HwDeviceTypeName(device_type));
            return false;
        }

        codec_ctx_ = avcodec_alloc_context3(codec);
        if (!codec_ctx_) {
            LOG_WARN("{} avcodec_alloc_context3 failed", idx_name_);
            av_buffer_unref(&device_ctx);
            return false;
        }

        codec_ctx_->thread_count   = 1;
        codec_ctx_->opaque         = this;
        codec_ctx_->get_format     = &VideoDecoderCpu::GetHwFormat;
        codec_ctx_->hw_device_ctx  = av_buffer_ref(device_ctx);
        hw_device_ctx_             = device_ctx;
        hw_pixel_format_ = (device_type == AV_HWDEVICE_TYPE_CUDA) ? AV_PIX_FMT_CUDA : AV_PIX_FMT_VAAPI;
        if (!codec_ctx_->hw_device_ctx) {
            LOG_WARN("{} av_buffer_ref(hw_device_ctx) failed", idx_name_);
            Close();
            return false;
        }

        auto open_ret = avcodec_open2(codec_ctx_, codec, &decoder_opts);
        av_dict_free(&decoder_opts);
        if (open_ret < 0 && using_cuvid) {
            LOG_WARN("{} cuvid decoder open failed ({}); retrying nvdec hwaccel", idx_name_, open_ret);
            avcodec_free_context(&codec_ctx_);
            codec = avcodec_find_decoder(codec_id);
            if (codec == nullptr) {
                av_buffer_unref(&device_ctx);
                Close();
                return false;
            }
            codec_ctx_ = avcodec_alloc_context3(codec);
            if (codec_ctx_ == nullptr) {
                av_buffer_unref(&device_ctx);
                return false;
            }
            codec_ctx_->thread_count  = 1;
            codec_ctx_->opaque        = this;
            codec_ctx_->get_format    = &VideoDecoderCpu::GetHwFormat;
            codec_ctx_->hw_device_ctx = av_buffer_ref(device_ctx);
            hw_pixel_format_ = (device_type == AV_HWDEVICE_TYPE_CUDA) ? AV_PIX_FMT_CUDA : AV_PIX_FMT_VAAPI;
            using_cuvid      = false;
            open_ret         = avcodec_open2(codec_ctx_, codec, nullptr);
        }
        if (open_ret < 0) {
            LOG_WARN("{} avcodec_open2({}) failed: {}", idx_name_, HwDeviceTypeName(device_type), open_ret);
            Close();
            return false;
        }

        if (!AllocateFrameBuffers()) {
            Close();
            return false;
        }

        opened_ = true;
        active_mode_             = mode;
        auto_fallback_available_ = mode_ == VideoDecoderMode::kAuto;
        SetBackendName(device_type != AV_HWDEVICE_TYPE_CUDA
                           ? "ffmpeg-vaapi"
                           : (using_cuvid ? "ffmpeg-nvdec-cuvid" : "ffmpeg-nvdec"));
        LOG_INFO("{} hardware decoder opened (codec_id={}, backend={}, device={})", idx_name_,
                 static_cast<int>(codec_id), GetBackendName(),
                 device.empty() ? "default" : device);
        return true;
    }

    bool VideoDecoderCpu::FallbackToSoftware() {
        if (!auto_fallback_available_) {
            return false;
        }
        LOG_WARN("{} hardware decoder failed during stream; falling back to FFmpeg software", idx_name_);
        Close();
        const bool opened = OpenSoftware();
        if (opened) {
            LOG_WARN("{} auto decoder switched to FFmpeg software fallback", idx_name_);
        }
        return opened;
    }

    bool VideoDecoderCpu::AllocateFrameBuffers() {
        av_frame_  = av_frame_alloc();
        av_packet_ = av_packet_alloc();
        if (!av_frame_ || !av_packet_) {
            LOG_WARN("{} av_frame_alloc/av_packet_alloc failed", idx_name_);
            return false;
        }
        return true;
    }

    AVPixelFormat VideoDecoderCpu::GetHwFormat(AVCodecContext* context, const AVPixelFormat* formats) {
        auto* decoder = static_cast<VideoDecoderCpu*>(context->opaque);
        if (!decoder) {
            return AV_PIX_FMT_NONE;
        }
        for (const AVPixelFormat* format = formats; format && *format != AV_PIX_FMT_NONE; ++format) {
            if (*format == decoder->hw_pixel_format_) {
                return *format;
            }
        }
        LOG_WARN("{} hardware decoder did not offer {} output", decoder->idx_name_,
                 decoder->hw_pixel_format_ == AV_PIX_FMT_CUDA ? "CUDA" : "VAAPI");
        return AV_PIX_FMT_NONE;
    }

    bool VideoDecoderCpu::Close() {
        opened_ = false;

        if (av_frame_) {
            av_frame_free(&av_frame_);
        }
        if (av_packet_) {
            av_packet_free(&av_packet_);
        }
        if (codec_ctx_) {
            avcodec_free_context(&codec_ctx_);
        }
        if (hw_device_ctx_) {
            av_buffer_unref(&hw_device_ctx_);
        }
        hw_pixel_format_ = AV_PIX_FMT_NONE;
        active_mode_     = VideoDecoderMode::kAuto;
        auto_fallback_available_ = false;
        SetBackendName("");

        LOG_INFO("{} CPU decoder closed", idx_name_);
        return true;
    }

    bool VideoDecoderCpu::SendPacket(const uint8_t* pkt, size_t len, int64_t frame_idx) {
        if (!opened_ || !codec_ctx_)
            return false;

        av_packet_->data = const_cast<uint8_t*>(pkt);  // FFmpeg C API boundary
        av_packet_->size = static_cast<int>(len);
        av_packet_->dts  = frame_idx;
        av_packet_->pts  = frame_idx;

        int ret = avcodec_send_packet(codec_ctx_, av_packet_);
        if (ret < 0) {
            LOG_WARN("{} avcodec_send_packet failed: {}", idx_name_, ret);
            if (auto_fallback_available_ && active_mode_ != VideoDecoderMode::kSoftware) {
                FallbackToSoftware();
            }
            return false;
        }
        return true;
    }

    VideoFramePtr VideoDecoderCpu::MaterializeAVFrame(AVFrame* source, bool hardware_frame,
                                                      uint64_t frame_index) {
        if (hardware_frame && frame_index < 3) {
            LOG_INFO("{} decoded frame {} size {}x{} format {} (container {}x{})", idx_name_, frame_index,
                     source->width, source->height, static_cast<int>(source->format), width_, height_);
        }
        AVFrame* software_frame = nullptr;
        if (hardware_frame) {
            software_frame = av_frame_alloc();
            if (!software_frame) {
                LOG_WARN("{} av_frame_alloc for hardware transfer failed", idx_name_);
                return nullptr;
            }
            const auto transfer_ret = av_hwframe_transfer_data(software_frame, source, 0);
            if (transfer_ret < 0) {
                LOG_WARN("{} av_hwframe_transfer_data failed: {}", idx_name_, transfer_ret);
                av_frame_free(&software_frame);
                if (auto_fallback_available_ && active_mode_ != VideoDecoderMode::kSoftware) {
                    FallbackToSoftware();
                }
                return nullptr;
            }
            source = software_frame;
        }

        width_  = static_cast<size_t>(source->width);
        height_ = static_cast<size_t>(source->height);

        auto frame = std::make_shared<VideoFrame>(static_cast<int>(width_), static_cast<int>(height_),
                                                  PixelFormat::PIXEL_I420);
        if (!frame || !frame->Active()) {
            LOG_WARN("{} VideoFrame allocation failed", idx_name_);
            if (software_frame) {
                av_frame_free(&software_frame);
            }
            return nullptr;
        }

        if (!CopyAVFrameToVideoFrame(source, frame)) {
            if (software_frame) {
                av_frame_free(&software_frame);
            }
            return nullptr;
        }

        frame->SetFrameIndex(frame_index);
        if (software_frame) {
            av_frame_free(&software_frame);
        }
        return frame;
    }

    DecodedVideoFrame VideoDecoderCpu::GetDecodedFrame() {
        if (!opened_ || !codec_ctx_)
            return {};

        int ret = avcodec_receive_frame(codec_ctx_, av_frame_);
        if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF) {
            return {};
        }
        if (ret < 0) {
            LOG_WARN("{} avcodec_receive_frame failed: {}", idx_name_, ret);
            if (auto_fallback_available_ && active_mode_ != VideoDecoderMode::kSoftware) {
                FallbackToSoftware();
            }
            return {};
        }

        const auto best_effort_timestamp = av_frame_->best_effort_timestamp;
        const auto packet_dts            = av_frame_->pkt_dts;
        const bool hardware_frame =
            av_frame_->hw_frames_ctx != nullptr ||
            (hw_pixel_format_ != AV_PIX_FMT_NONE && av_frame_->format == hw_pixel_format_);
        const int64_t frame_ts = best_effort_timestamp >= 0 ? best_effort_timestamp : packet_dts;
        const auto frame_index = static_cast<uint64_t>(frame_ts >= 0 ? frame_ts : 0);
        const auto width       = static_cast<size_t>(av_frame_->width);
        const auto height      = static_cast<size_t>(av_frame_->height);
        auto* retained         = av_frame_clone(av_frame_);
        av_frame_unref(av_frame_);
        if (!retained) {
            LOG_WARN("{} av_frame_clone failed", idx_name_);
            return {};
        }
        auto held = std::shared_ptr<AVFrame>(retained, [](AVFrame* frame) {
            if (frame) {
                av_frame_free(&frame);
            }
        });
        auto materializer = [this, held = std::move(held), hardware_frame,
                             frame_index]() -> VideoFramePtr {
            return MaterializeAVFrame(held.get(), hardware_frame, frame_index);
        };
        return DecodedVideoFrame(frame_index, width, height, PixelFormat::PIXEL_I420,
                                 std::move(materializer), {});
    }

    VideoFramePtr VideoDecoderCpu::GetFrame() {
        return GetDecodedFrame().Materialize();
    }

    bool VideoDecoderCpu::CopyAVFrameToVideoFrame(AVFrame* src, VideoFramePtr dst) {
        auto* dst_data = dst->GetData();
        if (!dst_data) {
            LOG_WARN("{} VideoFrame has no backing memory", idx_name_);
            return false;
        }

        auto w = dst->GetWidth();
        auto h = dst->GetHeight();

        // If AVFrame is already YUV420P, direct copy
        if (src->format == AV_PIX_FMT_YUV420P) {
            // Y plane
            for (size_t row = 0; row < h; ++row) {
                std::memcpy(dst_data + row * w, src->data[0] + row * src->linesize[0], w);
            }
            // U plane
            size_t half_w = w / 2;
            size_t half_h = h / 2;
            auto* u_dst   = dst_data + w * h;
            for (size_t row = 0; row < half_h; ++row) {
                std::memcpy(u_dst + row * half_w, src->data[1] + row * src->linesize[1], half_w);
            }
            // V plane
            auto* v_dst = u_dst + half_w * half_h;
            for (size_t row = 0; row < half_h; ++row) {
                std::memcpy(v_dst + row * half_w, src->data[2] + row * src->linesize[2], half_w);
            }
        } else {
            // Convert to YUV420P via sws_scale
            auto* sws_ctx = sws_getContext(static_cast<int>(w), static_cast<int>(h),
                                           static_cast<AVPixelFormat>(src->format), static_cast<int>(w),
                                           static_cast<int>(h), AV_PIX_FMT_YUV420P, SWS_BILINEAR, nullptr,
                                           nullptr, nullptr);
            if (!sws_ctx) {
                LOG_WARN("{} sws_getContext failed for format {}", idx_name_, src->format);
                return false;
            }

            uint8_t* dst_planes[3];
            int dst_strides[3];
            dst_planes[0]  = dst_data;
            dst_planes[1]  = dst_data + w * h;
            dst_planes[2]  = dst_planes[1] + w * h / 4;
            dst_strides[0] = static_cast<int>(w);
            dst_strides[1] = static_cast<int>(w / 2);
            dst_strides[2] = static_cast<int>(w / 2);

            sws_scale(sws_ctx, src->data, src->linesize, 0, static_cast<int>(h), dst_planes, dst_strides);
            sws_freeContext(sws_ctx);
        }
        return true;
    }

}  // namespace media
}  // namespace cosmo
