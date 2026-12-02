#ifdef COSMO_NN_USE_HOST_BACKEND

#include "nn/device/cpu/cpu_normalize_node.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>

#include "nn/node/node_type_utils.h"
#include "nn/utils/dims_vector_utils.h"
#include "nn/utils/op.h"
#include "util/Log.h"

namespace cosmo::nn {

CpuNormalizeNode::CpuNormalizeNode() : Node() {
    node_type     = NodeType::NODE_NORMALIZE;
    name          = NodeTypeUtils::NodeTypeToStr(NODE_NORMALIZE).append("_0");
    one_blob_only = true;
}

void CpuNormalizeNode::LoadParam(Op* op) {
    if (!op)
        return;
    auto norm = dynamic_cast<Normalize*>(op);
    if (!norm)
        return;

    is_bgr_ = norm->is_bgr;
    mean_   = norm->mean;

    if (norm->std.empty()) {
        // Use uniform scale
        scale_.assign(mean_.size(), norm->scale);
    } else {
        // scale = 1.0 / std
        scale_.resize(norm->std.size());
        std::transform(norm->std.begin(), norm->std.end(), scale_.begin(), [](float v) { return 1.0f / v; });
    }
}

bool CpuNormalizeNode::NeedBottomShapesInfered() {
    return true;
}

Status CpuNormalizeNode::InferTopShapesWithBottoms(std::vector<DimsVector> dims,
                                                   std::vector<DataType> types) {
    auto bottom_shape = dims.at(0);

    // Input is NHWC, output is NCHW
    bottom_shape.at(1) = shared_resource->net_input_h;
    bottom_shape.at(2) = shared_resource->net_input_w;

    top_blob_shapes     = {DimsVectorUtils::NHWC2NCHW(bottom_shape)};
    top_blob_data_types = {DataType::DATA_TYPE_FLOAT};
    return Status{COSMO_NN_OK};
}

size_t CpuNormalizeNode::GetBottomCount() {
    return 1;
}
size_t CpuNormalizeNode::GetTopCount() {
    return 1;
}

DeviceType CpuNormalizeNode::GetTopBlobDeviceType() {
    return DeviceType::DEVICE_NAIVE;
}

bool CpuNormalizeNode::NeedSwapRB(ImageFormat fmt) {
    if (fmt == ImageFormat::IMAGE_BGR || fmt == ImageFormat::IMAGE_BGRA)
        return !is_bgr_;
    if (fmt == ImageFormat::IMAGE_RGB || fmt == ImageFormat::IMAGE_RGBA)
        return is_bgr_;
    return false;
}

Status CpuNormalizeNode::Forward(std::vector<std::shared_ptr<Blob>>& bottom_blobs,
                                 std::vector<std::shared_ptr<Blob>>& top_blobs) {
    timer.Start();
    const auto stats_started = std::chrono::steady_clock::now();

    auto bottom_blob = bottom_blobs.at(0);
    auto top_blob    = top_blobs.at(0);
    RETURN_ON_FAIL(CheckNodeInputOutput(bottom_blob, top_blob, true));

    auto bottom_desc = bottom_blob->GetBlobDesc();
    auto bottom_dim  = bottom_desc.dims;

    int batch = bottom_dim.at(0);
    if (batch > max_batch)
        return Status(COSMO_NN_ERR_INVALID_INPUT, "batch size too large");

    if (mean_.size() < 3 || scale_.size() < 3)
        return Status(COSMO_NN_ERR_INVALID_INPUT, "mean/scale size must be >= 3");

    // Set top blob batch
    SetCurrentBatch(top_blob, batch);

    auto top_desc    = top_blob->GetBlobDesc();
    auto top_dim     = top_desc.dims;
    int dst_c        = top_dim.at(1);
    int dst_h        = top_dim.at(2);
    int dst_w        = top_dim.at(3);
    int src_h        = bottom_dim.at(1);
    int src_w        = bottom_dim.at(2);
    int src_channels = (bottom_dim.size() > 3) ? bottom_dim.at(3) : 3;

    bool swap_rb = NeedSwapRB(bottom_desc.image_format);
    auto* src    = static_cast<const uint8_t*>(bottom_blob->GetHandle().base);
    auto* dst    = static_cast<float*>(top_blob->GetHandle().base);

    int hw = dst_h * dst_w;

    // Per-channel lookup tables turn (v - mean) * scale into one table read per
    // pixel. The previous scalar loop ran three float conversions and three
    // multiply-adds per pixel and interleaved writes across the three NCHW
    // planes; this version reads one byte per pixel and writes each plane
    // sequentially, which the prefetcher handles far better.
    float lut[3][256];
    for (int c = 0; c < 3; c++) {
        for (int v = 0; v < 256; v++)
            lut[c][v] = (static_cast<float>(v) - mean_[c]) * scale_[c];
    }
    int channel_map[3] = {swap_rb ? 2 : 0, 1, swap_rb ? 0 : 2};

    for (int b = 0; b < batch; b++) {
        const uint8_t* src_batch = src + b * src_h * src_w * src_channels;
        float* dst_batch         = dst + b * dst_c * hw;

        for (int c = 0; c < 3 && c < dst_c; c++) {
            const float* lut_c = lut[c];
            float* plane       = dst_batch + c * hw;
            const int src_ch   = channel_map[c];
            for (int h = 0; h < dst_h; h++) {
                const uint8_t* row = src_batch + (static_cast<size_t>(h) * src_w) * src_channels + src_ch;
                float* out_row     = plane + static_cast<size_t>(h) * dst_w;
                for (int w = 0; w < dst_w; w++) {
                    out_row[w] = lut_c[row[0]];
                    row += src_channels;
                }
            }
        }
    }

    timer.Stop();
    if (std::getenv("COSMO_NN_NODE_STATS")) {
        const uint64_t elapsed_us = static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() -
                                                                  stats_started)
                .count());
        stats_calls_ += 1;
        stats_frames_ += static_cast<uint64_t>(batch);
        stats_us_ += elapsed_us;
        if (stats_calls_ % 500 == 0 && stats_frames_ > 0) {
            LOG_INFO("[CpuNormalizeNode:{}] STATS calls:{} frames:{} avgCallMs:{:.2f} avgFrameMs:{:.2f}",
                     name, stats_calls_, stats_frames_,
                     static_cast<double>(stats_us_) / stats_calls_ / 1000.0,
                     static_cast<double>(stats_us_) / stats_frames_ / 1000.0);
        }
    }
    return Status{COSMO_NN_OK};
}

}  // namespace cosmo::nn

#endif  // COSMO_NN_USE_HOST_BACKEND
