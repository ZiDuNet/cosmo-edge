#pragma once

#include "nn/node/node.h"

namespace cosmo::nn {

/**
 * @brief Decode node for D-FINE detection heads.
 *
 * D-FINE exports three tensors: labels [B,N] (int64/int32), boxes [B,N,4]
 * (float32, xyxy in original-image pixels) and scores [B,N] (float32).
 * The network already resolves boxes against orig_target_sizes and performs
 * no NMS; this node only filters by confidence, sorts and copies the best
 * rows into the framework's [B,top_k,6] detection layout:
 *   (x1, y1, x2, y2, score, class_id)
 * Coordinates stay in the original image space and must not be resized again.
 */
class DfineDecodeNode : public Node {
public:
    DfineDecodeNode();
    ~DfineDecodeNode() override;

    void LoadParam(Op* op) override;
    Status InferTopShapes() override;
    Status Forward(std::vector<std::shared_ptr<Blob>>& bottom_blobs,
                   std::vector<std::shared_ptr<Blob>>& top_blobs) override;
    size_t GetBottomCount() override;
    size_t GetTopCount() override;

private:
    float base_conf = 0.25f;
    int top_k       = 300;
    bool valid_     = false;
};

}  // namespace cosmo::nn
