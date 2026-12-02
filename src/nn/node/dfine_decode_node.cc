#include "nn/node/dfine_decode_node.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <vector>

#include "nn/node/node_type_utils.h"
#include "nn/utils/dims_vector_utils.h"
#include "nn/utils/op.h"
#include "util/Log.h"

namespace cosmo::nn {
namespace {

constexpr int kOutputColumns = 6;

bool IsIntegerType(DataType type) {
    return type == DATA_TYPE_INT64 || type == DATA_TYPE_INT32;
}

size_t CountElements(const DimsVector& dims) {
    size_t count = 1;
    for (int dim : dims) {
        if (dim <= 0)
            return 0;
        count *= static_cast<size_t>(dim);
    }
    return count;
}

struct DetectionRow {
    float x1;
    float y1;
    float x2;
    float y2;
    float score;
    float class_id;
};

}  // namespace

DfineDecodeNode::DfineDecodeNode() : Node() {
    node_type     = NodeType::NODE_DFINE_DECODE;
    name          = NodeTypeUtils::NodeTypeToStr(NODE_DFINE_DECODE).append("_0");
    one_blob_only = false;
}

DfineDecodeNode::~DfineDecodeNode() = default;

void DfineDecodeNode::LoadParam(Op* op) {
    valid_ = false;
    auto* post = dynamic_cast<YoloPost*>(op);
    if (!post)
        return;

    base_conf = post->nms_detection_conf;
    top_k     = post->top_k;
    valid_    = top_k > 0 && std::isfinite(base_conf) && base_conf >= 0.f && base_conf <= 1.f;
}

Status DfineDecodeNode::InferTopShapes() {
    if (!valid_ || max_batch <= 0 ||
        static_cast<size_t>(top_k) >
            static_cast<size_t>(std::numeric_limits<int>::max()) / kOutputColumns / max_batch)
        return Status(COSMO_NN_ERR_PARAM, "Invalid D-FINE decoder parameters");

    top_blob_shapes     = {{max_batch, top_k, kOutputColumns}};
    top_blob_data_types = {DATA_TYPE_FLOAT};
    return Status{COSMO_NN_OK};
}

size_t DfineDecodeNode::GetBottomCount() {
    return 3;
}

size_t DfineDecodeNode::GetTopCount() {
    return 1;
}

Status DfineDecodeNode::Forward(std::vector<std::shared_ptr<Blob>>& bottom_blobs,
                                std::vector<std::shared_ptr<Blob>>& top_blobs) {
    if (!valid_ || bottom_blobs.size() != 3 || top_blobs.size() != 1)
        return Status(COSMO_NN_ERR_INVALID_INPUT, "D-FINE decoder expects labels, boxes and scores");
    RETURN_ON_FAIL(CheckNodeInputOutput(bottom_blobs, top_blobs, false));

    const std::shared_ptr<Blob>* labels_blob = nullptr;
    const std::shared_ptr<Blob>* boxes_blob  = nullptr;
    const std::shared_ptr<Blob>* scores_blob = nullptr;

    for (const auto& blob : bottom_blobs) {
        const auto& desc = blob->GetBlobDesc();
        if (!UsesHostMemory(desc.device_type))
            return Status(COSMO_NN_ERR_INVALID_INPUT, "D-FINE decoder requires host-memory outputs");
        if (IsIntegerType(desc.data_type) && desc.dims.size() == 2 && !labels_blob) {
            labels_blob = &blob;
        } else if (desc.data_type == DATA_TYPE_FLOAT && desc.dims.size() == 3 && desc.dims[2] == 4 &&
                   !boxes_blob) {
            boxes_blob = &blob;
        } else if (desc.data_type == DATA_TYPE_FLOAT && !scores_blob) {
            scores_blob = &blob;
        }
    }

    if (!labels_blob || !boxes_blob || !scores_blob)
        return Status(COSMO_NN_ERR_INVALID_INPUT,
                      "D-FINE outputs must be labels[int], boxes[float,B,N,4] and scores[float]");

    const auto& label_desc  = (*labels_blob)->GetBlobDesc();
    const auto& box_desc    = (*boxes_blob)->GetBlobDesc();
    const auto& score_desc  = (*scores_blob)->GetBlobDesc();
    const auto& top_desc    = top_blobs[0]->GetBlobDesc();
    const int batch         = box_desc.dims[0];
    const int candidate_num = box_desc.dims[1];

    if (batch <= 0 || candidate_num <= 0 || top_desc.dims.size() != 3 || top_desc.dims[0] < batch ||
        top_desc.dims[1] < top_k || top_desc.dims[2] != kOutputColumns)
        return Status(COSMO_NN_ERR_INVALID_INPUT, "D-FINE output capacity is insufficient");

    const size_t label_count = CountElements(label_desc.dims);
    const size_t score_count = CountElements(score_desc.dims);
    if (label_count < static_cast<size_t>(batch) * candidate_num ||
        score_count < static_cast<size_t>(batch) * candidate_num)
        return Status(COSMO_NN_ERR_INVALID_INPUT, "D-FINE label/score tensor is smaller than boxes");

    const int top_row = top_desc.dims[1];
    float* top_ptr    = static_cast<float*>(top_blobs[0]->GetHandle().base);
    std::fill(top_ptr, top_ptr + DimsVectorUtils::Count(top_desc.dims), 0.f);

    timer.Start();
    const float* boxes  = static_cast<const float*>((*boxes_blob)->GetHandle().base);
    const float* scores = static_cast<const float*>((*scores_blob)->GetHandle().base);
    const void* labels  = (*labels_blob)->GetHandle().base;

    std::vector<DetectionRow> rows;
    rows.reserve(static_cast<size_t>(candidate_num));

    for (int b = 0; b < batch; ++b) {
        rows.clear();
        const float* batch_boxes  = boxes + static_cast<size_t>(b) * candidate_num * 4;
        const float* batch_scores = scores + static_cast<size_t>(b) * candidate_num;

        for (int i = 0; i < candidate_num; ++i) {
            const size_t index = static_cast<size_t>(b) * candidate_num + i;
            const float score  = batch_scores[i];
            if (!std::isfinite(score) || score < base_conf || score > 1.f)
                continue;

            int64_t class_id = 0;
            if (label_desc.data_type == DATA_TYPE_INT64)
                class_id = static_cast<const int64_t*>(labels)[index];
            else
                class_id = static_cast<const int32_t*>(labels)[index];
            if (class_id < 0 || class_id > std::numeric_limits<int>::max())
                continue;

            const float* box = batch_boxes + static_cast<size_t>(i) * 4;
            if (!std::isfinite(box[0]) || !std::isfinite(box[1]) || !std::isfinite(box[2]) ||
                !std::isfinite(box[3]) || box[2] <= box[0] || box[3] <= box[1])
                continue;

            rows.push_back({box[0], box[1], box[2], box[3], score, static_cast<float>(class_id)});
        }

        if (rows.size() > static_cast<size_t>(top_k)) {
            std::nth_element(rows.begin(), rows.begin() + top_k, rows.end(),
                             [](const DetectionRow& lhs, const DetectionRow& rhs) {
                                 return lhs.score > rhs.score;
                             });
            rows.resize(static_cast<size_t>(top_k));
        }
        std::sort(rows.begin(), rows.end(),
                  [](const DetectionRow& lhs, const DetectionRow& rhs) { return lhs.score > rhs.score; });

        float* dst = top_ptr + static_cast<size_t>(b) * top_row * kOutputColumns;
        for (size_t i = 0; i < rows.size(); ++i) {
            float* row       = dst + i * kOutputColumns;
            row[0]           = rows[i].x1;
            row[1]           = rows[i].y1;
            row[2]           = rows[i].x2;
            row[3]           = rows[i].y2;
            row[4]           = rows[i].score;
            row[5]           = rows[i].class_id;
        }
    }

    timer.Stop();
    return Status{COSMO_NN_OK};
}

}  // namespace cosmo::nn
