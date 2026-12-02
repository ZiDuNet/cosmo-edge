#pragma once

#ifdef COSMO_NN_USE_ORT_GPU_BACKEND

#include "nn/node/node_creator.h"

namespace cosmo::nn {

class CudaNodeCreator final : public NodeCreator {
public:
    explicit CudaNodeCreator(DeviceType device_type);
    ~CudaNodeCreator() override = default;

    std::unique_ptr<Node> CreateNode(NodeType type) override;
};

}  // namespace cosmo::nn

#endif  // COSMO_NN_USE_ORT_GPU_BACKEND
