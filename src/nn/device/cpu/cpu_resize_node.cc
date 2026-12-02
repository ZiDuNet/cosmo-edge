#ifdef COSMO_NN_USE_HOST_BACKEND

#include "nn/device/cpu/cpu_resize_node.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <vector>

#ifdef __cplusplus
extern "C" {
#endif
#include "libswscale/swscale.h"
#ifdef __cplusplus
}
#endif

#include "nn/node/node_type_utils.h"
#include "nn/utils/dims_vector_utils.h"
#include "nn/utils/op.h"
#include "media/I420PackedCpu.h"
#include "util/Log.h"

namespace cosmo::nn {

CpuResizeNode::CpuResizeNode() : Node() {
    node_type     = NodeType::NODE_RESIZE;
    name          = NodeTypeUtils::NodeTypeToStr(NODE_RESIZE).append("_0");
    one_blob_only = true;
}

CpuResizeNode::~CpuResizeNode() {
    if (sws_ctx_) {
        sws_freeContext(sws_ctx_);
        sws_ctx_ = nullptr;
    }
}

void CpuResizeNode::LoadParam(Op* op) {
    if (!op)
        return;
    auto resize = dynamic_cast<Resize*>(op);
    if (!resize)
        return;
    if (resize->dsize.size() >= 2) {
        out_h_ = resize->dsize[0];
        out_w_ = resize->dsize[1];
    }
    gravity_ = resize->gravity;
    if (!resize->color.empty())
        pad_ = static_cast<uint8_t>(resize->color[0]);
}

DeviceType CpuResizeNode::GetTopBlobDeviceType() {
    return DeviceType::DEVICE_NAIVE;
}

Status CpuResizeNode::InferTopShapes() {
    shared_resource->net_input_w = out_w_;
    shared_resource->net_input_h = out_h_;

    top_blob_shapes     = {{max_batch, out_h_, out_w_, 3}};  // NHWC
    top_blob_data_types = {DataType::DATA_TYPE_UINT8};
    return Status{COSMO_NN_OK};
}

size_t CpuResizeNode::GetBottomCount() {
    return 1;
}
size_t CpuResizeNode::GetTopCount() {
    return 1;
}

// ─── Bilinear interpolation (hand-written, no OpenCV) ────────────────

bool CpuResizeNode::ResizeWithSws(const uint8_t* src, int src_w, int src_h, ImageFormat format,
                                  uint8_t* dst, int dst_w, int dst_h, int dst_stride) {
    if (!src || !dst || src_w <= 0 || src_h <= 0 || dst_w <= 0 || dst_h <= 0) {
        return false;
    }

    AVPixelFormat src_pixel_format = AV_PIX_FMT_NONE;
    AVPixelFormat dst_pixel_format = AV_PIX_FMT_BGR24;
    switch (format) {
        case ImageFormat::IMAGE_BGR:
        case ImageFormat::IMAGE_BGRA:
            src_pixel_format = format == ImageFormat::IMAGE_BGRA ? AV_PIX_FMT_BGRA : AV_PIX_FMT_BGR24;
            break;
        case ImageFormat::IMAGE_RGB:
        case ImageFormat::IMAGE_RGBA:
            src_pixel_format = format == ImageFormat::IMAGE_RGBA ? AV_PIX_FMT_RGBA : AV_PIX_FMT_RGB24;
            dst_pixel_format = AV_PIX_FMT_RGB24;
            break;
        case ImageFormat::IMAGE_I420:
            src_pixel_format = AV_PIX_FMT_YUV420P;
            break;
        case ImageFormat::IMAGE_NV12:
            src_pixel_format = AV_PIX_FMT_NV12;
            break;
        default:
            return false;
    }
    if (src_pixel_format == AV_PIX_FMT_NONE) {
        return false;
    }

    if (!sws_ctx_ || sws_src_w_ != src_w || sws_src_h_ != src_h || sws_dst_w_ != dst_w ||
        sws_dst_h_ != dst_h || sws_fmt_ != format) {
        if (sws_ctx_) {
            sws_freeContext(sws_ctx_);
            sws_ctx_ = nullptr;
        }
        sws_ctx_ = sws_getContext(src_w, src_h, src_pixel_format, dst_w, dst_h, dst_pixel_format,
                                  SWS_FAST_BILINEAR, nullptr, nullptr, nullptr);
        if (!sws_ctx_) {
            sws_src_w_ = sws_src_h_ = sws_dst_w_ = sws_dst_h_ = 0;
            return false;
        }
        sws_src_w_ = src_w;
        sws_src_h_ = src_h;
        sws_dst_w_ = dst_w;
        sws_dst_h_ = dst_h;
        sws_fmt_   = format;
    }

    const uint8_t* src_planes[3] = {src, nullptr, nullptr};
    int src_strides[3]           = {src_w * 3, 0, 0};
    if (format == ImageFormat::IMAGE_I420) {
        src_planes[1]  = src + static_cast<size_t>(src_w) * src_h;
        src_planes[2]  = src_planes[1] + static_cast<size_t>(src_w / 2) * (src_h / 2);
        src_strides[0] = src_w;
        src_strides[1] = src_w / 2;
        src_strides[2] = src_w / 2;
    } else if (format == ImageFormat::IMAGE_NV12) {
        src_planes[1]  = src + static_cast<size_t>(src_w) * src_h;
        src_strides[0] = src_w;
        src_strides[1] = src_w;
    } else if (format == ImageFormat::IMAGE_BGRA || format == ImageFormat::IMAGE_RGBA) {
        src_strides[0] = src_w * 4;
    }
    uint8_t* dst_planes[1]       = {dst};
    int dst_strides[1]           = {dst_stride};
    return sws_scale(sws_ctx_, src_planes, src_strides, 0, src_h, dst_planes, dst_strides) == dst_h;
}

void CpuResizeNode::BilinearResize(const uint8_t* src, int src_w, int src_h, int channels, uint8_t* dst,
                                   int dst_w, int dst_h) {
    const float x_ratio = static_cast<float>(src_w) / dst_w;
    const float y_ratio = static_cast<float>(src_h) / dst_h;

    // Horizontal samples do not depend on the destination row. Precomputing
    // them removes repeated clamp/index work from the per-pixel inner loop
    // while preserving the exact integer/float interpolation semantics.
    std::vector<int> sample_x0(static_cast<size_t>(dst_w));
    std::vector<int> sample_x1(static_cast<size_t>(dst_w));
    std::vector<float> sample_frac(static_cast<size_t>(dst_w));
    for (int dx = 0; dx < dst_w; dx++) {
        const float fx = std::clamp((dx + 0.5f) * x_ratio - 0.5f, 0.0f, static_cast<float>(src_w - 1));
        const int sx   = static_cast<int>(fx);
        sample_x0[dx]     = std::max(0, std::min(sx, src_w - 1));
        sample_x1[dx]     = std::min(sx + 1, src_w - 1);
        sample_frac[dx]   = fx - static_cast<float>(sx);
    }

    for (int dy = 0; dy < dst_h; dy++) {
        float fy     = std::clamp((dy + 0.5f) * y_ratio - 0.5f, 0.0f, static_cast<float>(src_h - 1));
        int sy       = static_cast<int>(fy);
        float frac_y = fy - sy;
        sy           = std::max(0, std::min(sy, src_h - 1));
        int sy1      = std::min(sy + 1, src_h - 1);

        for (int dx = 0; dx < dst_w; dx++) {
            const int sx       = sample_x0[dx];
            const int sx1      = sample_x1[dx];
            const float frac_x = sample_frac[dx];

            for (int c = 0; c < channels; c++) {
                float v00 = src[(sy * src_w + sx) * channels + c];
                float v01 = src[(sy * src_w + sx1) * channels + c];
                float v10 = src[(sy1 * src_w + sx) * channels + c];
                float v11 = src[(sy1 * src_w + sx1) * channels + c];

                float val = v00 * (1 - frac_x) * (1 - frac_y) + v01 * frac_x * (1 - frac_y) +
                            v10 * (1 - frac_x) * frac_y + v11 * frac_x * frac_y;

                dst[(dy * dst_w + dx) * channels + c] =
                    static_cast<uint8_t>(std::min(255.0f, std::max(0.0f, val + 0.5f)));
            }
        }
    }
}

Status CpuResizeNode::ResizeSingle(std::shared_ptr<Blob>& bottom, std::shared_ptr<Blob>& top) {
    auto bottom_dim = bottom->GetBlobDesc().dims;

    int src_h    = bottom_dim.at(1);
    int src_w    = bottom_dim.at(2);
    int channels = (bottom_dim.size() > 3) ? bottom_dim.at(3) : 3;

    auto* src_data = static_cast<const uint8_t*>(bottom->GetHandle().base);
    auto* dst_data = static_cast<uint8_t*>(top->GetHandle().base);
    const auto format = bottom->GetBlobDesc().image_format;

    auto convert_yuv_to_packed = [&](std::vector<uint8_t>& packed) -> bool {
        if (format != ImageFormat::IMAGE_I420) {
            return false;
        }
        packed.resize(static_cast<size_t>(src_w) * src_h * 3);
        return media::detail::I420ToPacked<true>(src_data, packed.data(), src_w, src_h);
    };

    if (gravity_ == 0) {
        // Stretch to target size. Packed BGR/RGB uses the SIMD sws path;
        // other layouts keep the scalar fallback.
        if (!ResizeWithSws(src_data, src_w, src_h, format, dst_data, out_w_, out_h_, out_w_ * 3)) {
            if (ImageFormatIsYUV(format)) {
                std::vector<uint8_t> packed;
                if (!convert_yuv_to_packed(packed)) {
                    return Status{COSMO_NN_ERR_INVALID_INPUT, "YUV source resize fallback failed"};
                }
                BilinearResize(packed.data(), src_w, src_h, 3, dst_data, out_w_, out_h_);
            } else {
                BilinearResize(src_data, src_w, src_h, channels, dst_data, out_w_, out_h_);
            }
        }
    } else {
        // Letterbox: keep aspect ratio
        float scale = std::min(static_cast<float>(out_w_) / src_w, static_cast<float>(out_h_) / src_h);
        int new_w   = std::max(1, static_cast<int>(src_w * scale));
        int new_h   = std::max(1, static_cast<int>(src_h * scale));

        // Fill with pad color
        std::memset(dst_data, pad_, out_w_ * out_h_ * channels);

        // Calculate offset
        int pad_x = 0, pad_y = 0;
        if (gravity_ == 1) {
            // Center
            pad_x = (out_w_ - new_w) / 2;
            pad_y = (out_h_ - new_h) / 2;
        }
        // gravity_ == 2: top-left align, pad_x = 0, pad_y = 0

        auto* region = dst_data + (static_cast<size_t>(pad_y) * out_w_ + pad_x) * channels;
        if (!ResizeWithSws(src_data, src_w, src_h, format, region, new_w, new_h, out_w_ * 3)) {
            // Resize to intermediate buffer
            std::vector<uint8_t> tmp(static_cast<size_t>(new_w) * new_h * channels);
            if (ImageFormatIsYUV(format)) {
                std::vector<uint8_t> packed;
                if (!convert_yuv_to_packed(packed)) {
                    return Status{COSMO_NN_ERR_INVALID_INPUT, "YUV source resize fallback failed"};
                }
                BilinearResize(packed.data(), src_w, src_h, 3, tmp.data(), new_w, new_h);
            } else {
                BilinearResize(src_data, src_w, src_h, channels, tmp.data(), new_w, new_h);
            }

            // Copy resized data into padded output
            for (int y = 0; y < new_h; y++) {
                std::memcpy(dst_data + ((pad_y + y) * out_w_ + pad_x) * channels,
                            tmp.data() + y * new_w * channels, new_w * channels);
            }
        }
    }

    return Status{COSMO_NN_OK};
}

Status CpuResizeNode::Forward(std::vector<std::shared_ptr<Blob>>& bottom_blobs,
                              std::vector<std::shared_ptr<Blob>>& top_blobs) {
    timer.Start();
    const auto stats_started = std::chrono::steady_clock::now();
    RETURN_ON_FAIL(CheckNodeInputOutput(bottom_blobs, top_blobs, false));

    auto top_blob = top_blobs.at(0);

    // Propagate image_format so downstream nodes (e.g., CpuNormalizeNode)
    // know the channel order and can apply correct BGR↔RGB swap.
    {
        auto td            = top_blob->GetBlobDesc();
        const auto src_fmt = bottom_blobs.at(0)->GetBlobDesc().image_format;
        if (ImageFormatIsYUV(src_fmt)) {
            // sws_scale always writes packed BGR24 for YUV planar sources.
            td.image_format = ImageFormat::IMAGE_BGR;
        } else if (src_fmt == ImageFormat::IMAGE_BGRA) {
            td.image_format = ImageFormat::IMAGE_BGR;
        } else if (src_fmt == ImageFormat::IMAGE_RGBA) {
            td.image_format = ImageFormat::IMAGE_RGB;
        } else {
            td.image_format = src_fmt;
        }
        top_blob->SetBlobDesc(td);
    }

    const int batch = static_cast<int>(bottom_blobs.size());
    if (first_calculate_node && batch > 0) {
        if (batch > max_batch)
            return Status(COSMO_NN_ERR_INVALID_INPUT, "batch size too large");
        SetCurrentBatch(top_blob, static_cast<size_t>(batch));
    }

    if (first_calculate_node && batch > 1) {
        // Multi-image batch: process one by one into top blob
        auto top_desc = top_blob->GetBlobDesc();

        int single_size = out_h_ * out_w_ * 3;
        for (int i = 0; i < batch; i++) {
            // Create a temporary blob view for the i-th slice of the output
            BlobDesc slice_desc   = top_desc;
            slice_desc.dims.at(0) = 1;
            BlobHandle handle;
            handle.base = static_cast<uint8_t*>(top_blob->GetHandle().base) + i * single_size;
            auto slice_blob = std::make_shared<Blob>(slice_desc, handle);

            RETURN_ON_FAIL(ResizeSingle(bottom_blobs[i], slice_blob));
        }
    } else {
        auto bottom_blob = bottom_blobs.at(0);
        RETURN_ON_FAIL(ResizeSingle(bottom_blob, top_blob));
    }

    timer.Stop();
    if (std::getenv("COSMO_NN_NODE_STATS")) {
        const uint64_t elapsed_us = static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() -
                                                                  stats_started)
                .count());
        stats_calls_ += 1;
        stats_frames_ += bottom_blobs.size();
        stats_us_ += elapsed_us;
        if (stats_calls_ % 500 == 0 && stats_frames_ > 0) {
            LOG_INFO("[CpuResizeNode:{}] STATS calls:{} frames:{} avgCallMs:{:.2f} avgFrameMs:{:.2f}",
                     name, stats_calls_, stats_frames_,
                     static_cast<double>(stats_us_) / stats_calls_ / 1000.0,
                     static_cast<double>(stats_us_) / stats_frames_ / 1000.0);
        }
    }
    return Status{COSMO_NN_OK};
}

}  // namespace cosmo::nn

#endif  // COSMO_NN_USE_HOST_BACKEND
