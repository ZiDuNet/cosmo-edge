#ifdef COSMO_NN_USE_OPENVINO_BACKEND

#include "nn/device/openvino/openvino_node_creator.h"

#include "nn/device/host/host_node_factory.h"
#include "nn/device/openvino/openvino_net_node.h"

namespace cosmo::nn {

OpenVinoNodeCreator::OpenVinoNodeCreator(DeviceType device_type) : NodeCreator(device_type) {}

std::unique_ptr<Node> OpenVinoNodeCreator::CreateNode(NodeType type) {
    if (type == NODE_NET)
        return std::make_unique<OpenVinoNetNode>();
    return CreateHostNode(type);
}

// Auto-register OpenVINO node creator
NodeCreatorRegister<OpenVinoNodeCreator> g_openvino_node_creator_register(DEVICE_OPENVINO);

}  // namespace cosmo::nn

#endif  // COSMO_NN_USE_OPENVINO_BACKEND
