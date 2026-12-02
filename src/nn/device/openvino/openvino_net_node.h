#pragma once

#ifdef COSMO_NN_USE_OPENVINO_BACKEND

#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include <openvino/openvino.hpp>

#include "nn/node/net_node.h"

namespace cosmo::nn {

/**
 * @brief Network node backed by the OpenVINO Runtime (CPU / Intel GPU / Intel NPU).
 *
 * The ONNX model is parsed from caller-owned memory through the OpenVINO ONNX
 * Frontend and compiled for the device selected by COSMO_OPENVINO_DEVICE.
 * Inputs and outputs stay in host memory (DEVICE_NAIVE), matching the CPU
 * backend contract used by the preprocessing graph.
 */
class OpenVinoNetNode : public NetNode {
public:
    OpenVinoNetNode();
    ~OpenVinoNetNode() override;

    OpenVinoNetNode(const OpenVinoNetNode&)            = delete;
    OpenVinoNetNode& operator=(const OpenVinoNetNode&) = delete;

    DeviceType GetTopBlobDeviceType() override;
    Status InferTopShapes() override;
    Status LoadWeight(const char* data, size_t size) override;
    size_t GetBottomCount() override;
    size_t GetTopCount() override;

    Status Forward(std::vector<std::shared_ptr<Blob>>& bottom_blobs,
                   std::vector<std::shared_ptr<Blob>>& top_blobs) override;

private:
    Status CompileForInputShapes(const std::vector<DimsVector>& shapes);

    ov::Core core_;
    std::shared_ptr<ov::Model> model_;
    ov::CompiledModel compiled_model_;
    std::string device_;

    std::vector<std::string> input_names_;
    std::vector<std::string> output_names_;
    std::vector<size_t> output_capacity_bytes_;

    std::mutex compile_mutex_;
};

}  // namespace cosmo::nn

#endif  // COSMO_NN_USE_OPENVINO_BACKEND
