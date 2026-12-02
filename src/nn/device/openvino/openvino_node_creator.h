#pragma once

#ifdef COSMO_NN_USE_OPENVINO_BACKEND

#include "nn/node/node_creator.h"

namespace cosmo::nn {

/**
 * @brief OpenVINO device node creator.
 *
 * Creates the OpenVINO network node and delegates preprocessing/postprocessing
 * nodes to the shared host implementation.
 */
class OpenVinoNodeCreator : public NodeCreator {
public:
    explicit OpenVinoNodeCreator(DeviceType device_type);
    ~OpenVinoNodeCreator() override = default;

    std::unique_ptr<Node> CreateNode(NodeType type) override;
};

}  // namespace cosmo::nn

#endif  // COSMO_NN_USE_OPENVINO_BACKEND
