#ifdef COSMO_NN_USE_ORT_GPU_BACKEND

#include "nn/device/cuda/cuda_node_creator.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdlib>
#include <limits>
#include <sstream>
#include <string>
#include <vector>

#include "nn/backend/backend_registry.h"
#include "nn/device/cpu/cpu_net_node.h"
#include "nn/device/host/host_node_factory.h"
#include "util/Log.h"

namespace cosmo::nn {
namespace {
    constexpr const char* kProviderEnv = "COSMO_ORT_PROVIDERS";
    constexpr const char* kDeviceIdEnv = "COSMO_ORT_DEVICE_ID";

    std::string Trim(std::string value) {
        const auto not_space = [](unsigned char ch) { return !std::isspace(ch); };
        value.erase(value.begin(), std::find_if(value.begin(), value.end(), not_space));
        value.erase(std::find_if(value.rbegin(), value.rend(), not_space).base(), value.end());
        return value;
    }

    std::vector<std::string> ReadProviders(DeviceType device_type) {
        const char* value = std::getenv(kProviderEnv);
        if (value == nullptr)
            return ExecutionProvidersForDevice(device_type);

        std::vector<std::string> providers;
        std::istringstream stream(value);
        std::string provider;
        while (std::getline(stream, provider, ',')) {
            provider = Trim(std::move(provider));
            if (!provider.empty())
                providers.push_back(std::move(provider));
        }
        return providers;
    }

    int ReadProviderDeviceId() {
        const char* value = std::getenv(kDeviceIdEnv);
        if (value == nullptr)
            return 0;

        const std::string text = Trim(value);
        if (text.empty())
            return 0;

        errno             = 0;
        char* end         = nullptr;
        const long parsed = std::strtol(text.c_str(), &end, 10);
        if (errno == ERANGE || end == text.c_str() || *end != '\0' || parsed < 0 ||
            parsed > std::numeric_limits<int>::max()) {
            LOG_WARN("Invalid {} value '{}'; using device 0", kDeviceIdEnv, text);
            return 0;
        }
        return static_cast<int>(parsed);
    }
}  // namespace

CudaNodeCreator::CudaNodeCreator(DeviceType device_type) : NodeCreator(device_type) {}

std::unique_ptr<Node> CudaNodeCreator::CreateNode(NodeType type) {
    if (type == NODE_NET)
        return std::make_unique<CpuNetNode>(ReadProviders(device_type), ReadProviderDeviceId());
    return CreateHostNode(type);
}

NodeCreatorRegister<CudaNodeCreator> g_cuda_node_creator_register(DEVICE_CUDA);
NodeCreatorRegister<CudaNodeCreator> g_tensorrt_node_creator_register(DEVICE_TENSORRT);
NodeCreatorRegister<CudaNodeCreator> g_rocm_node_creator_register(DEVICE_ROCM);
NodeCreatorRegister<CudaNodeCreator> g_migraphx_node_creator_register(DEVICE_MIGRAPHX);
NodeCreatorRegister<CudaNodeCreator> g_vitisai_node_creator_register(DEVICE_VITISAI);

}  // namespace cosmo::nn

#endif  // COSMO_NN_USE_ORT_GPU_BACKEND
