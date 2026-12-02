#pragma once

#ifdef COSMO_NN_USE_CPU_BACKEND

#include <memory>
#include <string>
#include <vector>

#include "nn/node/net_node.h"
#include "onnxruntime_cxx_api.h"

namespace cosmo::nn {

/**
 * @brief ONNX Runtime inference node using host blobs.
 *
 * Loads an ONNX model from memory and runs it with the configured execution
 * providers, always retaining CPU as the fallback. Input/output blobs are in
 * host memory (DEVICE_NAIVE).
 */
class CpuNetNode : public NetNode {
public:
    explicit CpuNetNode(std::vector<std::string> providers = {}, int provider_device_id = 0);
    ~CpuNetNode() override;

    CpuNetNode(const CpuNetNode&)            = delete;
    CpuNetNode& operator=(const CpuNetNode&) = delete;

    void SetProviders(std::vector<std::string> providers, int provider_device_id = 0);

    DeviceType GetTopBlobDeviceType() override;
    Status InferTopShapes() override;
    Status LoadWeight(const char* data, size_t size) override;
    size_t GetBottomCount() override;
    size_t GetTopCount() override;

    Status Forward(std::vector<std::shared_ptr<Blob>>& bottom_blobs,
                   std::vector<std::shared_ptr<Blob>>& top_blobs) override;

private:
    std::vector<std::string> ConfigureExecutionProviders();
    void LogSessionExecutionProviders(const std::vector<std::string>& configured_providers);

    Ort::Env env_{ORT_LOGGING_LEVEL_WARNING, "CpuNetNode"};
    std::unique_ptr<Ort::Session> session_;
    Ort::SessionOptions session_options_;
    Ort::AllocatorWithDefaultOptions allocator_;

    std::vector<std::string> providers_;
    int provider_device_id_ = 0;
    uint64_t run_calls_{0};
    uint64_t run_frames_{0};
    uint64_t run_us_{0};

    std::vector<std::string> input_names_;
    std::vector<std::string> output_names_;
    std::vector<std::vector<int64_t>> input_shapes_;
    std::vector<std::vector<int64_t>> output_shapes_;
    std::vector<ONNXTensorElementDataType> input_types_;
    std::vector<ONNXTensorElementDataType> output_types_;
};

}  // namespace cosmo::nn

#endif  // COSMO_NN_USE_CPU_BACKEND
