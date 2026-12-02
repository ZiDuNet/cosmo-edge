#ifdef COSMO_NN_USE_CPU_BACKEND

#include "nn/device/cpu/cpu_net_node.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <unordered_map>
#include <utility>

#include "nn/node/node_type_utils.h"
#include "nn/utils/data_type_utils.h"
#include "nn/utils/dims_vector_utils.h"
#include "util/Log.h"

// ORT 1.26 exports this legacy function but omits its declaration from the public headers.
extern "C" {
ORT_API_STATUS(OrtSessionOptionsAppendExecutionProvider_CPU, _In_ OrtSessionOptions* options, int use_arena);
}

namespace cosmo::nn {
namespace {
    constexpr const char* kCpuProvider = "CPUExecutionProvider";
    constexpr const char* kCudaProvider = "CUDAExecutionProvider";
    constexpr const char* kTensorRtProvider = "TensorrtExecutionProvider";
    constexpr const char* kRocmProvider = "ROCMExecutionProvider";
    constexpr const char* kMiGraphXProvider = "MIGraphXExecutionProvider";
    constexpr const char* kVitisAiProvider = "VitisAIExecutionProvider";

    std::string TrimEnvValue(std::string value) {
        const auto begin = value.find_first_not_of(" \t\r\n");
        if (begin == std::string::npos)
            return {};
        const auto end = value.find_last_not_of(" \t\r\n");
        return value.substr(begin, end - begin + 1);
    }

    std::string GetTrimmedEnv(const char* name) {
        const char* raw = std::getenv(name);
        return raw ? TrimEnvValue(raw) : std::string{};
    }

    OrtCudnnConvAlgoSearch ResolveCudnnAlgo() {
        const auto value = GetTrimmedEnv("COSMO_ORT_CUDA_CUDNN_ALGO");
        if (value.empty() || value == "heuristic")
            return OrtCudnnConvAlgoSearchHeuristic;
        if (value == "exhaustive")
            return OrtCudnnConvAlgoSearchExhaustive;
        if (value == "default")
            return OrtCudnnConvAlgoSearchDefault;
        LOG_WARN("[CpuNetNode] Unknown COSMO_ORT_CUDA_CUDNN_ALGO='{}'; using heuristic", value);
        return OrtCudnnConvAlgoSearchHeuristic;
    }

    size_t ResolveCudaMemoryLimitBytes() {
        const auto value = GetTrimmedEnv("COSMO_ORT_CUDA_GPU_MEM_LIMIT_MB");
        if (value.empty())
            return SIZE_MAX;
        char* end      = nullptr;
        errno          = 0;
        const auto mb  = std::strtoull(value.c_str(), &end, 10);
        if (end == value.c_str() || *end != '\0' || errno == ERANGE || mb == 0) {
            LOG_WARN("[CpuNetNode] Invalid COSMO_ORT_CUDA_GPU_MEM_LIMIT_MB='{}'; using unlimited", value);
            return SIZE_MAX;
        }
        return static_cast<size_t>(mb) * 1024ULL * 1024ULL;
    }

    int ResolveArenaExtendStrategy() {
        const auto value = GetTrimmedEnv("COSMO_ORT_CUDA_ARENA_STRATEGY");
        return value == "0" ? 0 : 1;
    }

    int ResolveCopyInDefaultStream() {
        const auto value = GetTrimmedEnv("COSMO_ORT_CUDA_COPY_IN_DEFAULT_STREAM");
        return value == "0" ? 0 : 1;
    }

    std::string JoinNames(const std::vector<std::string>& names) {
        std::string joined;
        for (const auto& name : names) {
            if (!joined.empty())
                joined += ",";
            joined += name;
        }
        return joined.empty() ? "<none>" : joined;
    }

    bool IsSupportedProvider(const std::string& provider) {
        return provider == kCpuProvider || provider == kCudaProvider || provider == kTensorRtProvider ||
               provider == kRocmProvider || provider == kMiGraphXProvider || provider == kVitisAiProvider;
    }

    bool AppendExecutionProvider(Ort::SessionOptions& options, const std::string& provider, int device_id) {
        try {
            if (provider == kCudaProvider) {
                OrtCUDAProviderOptions provider_options{};
                provider_options.device_id              = device_id;
                provider_options.cudnn_conv_algo_search = ResolveCudnnAlgo();
                provider_options.gpu_mem_limit          = ResolveCudaMemoryLimitBytes();
                provider_options.arena_extend_strategy  = ResolveArenaExtendStrategy();
                provider_options.do_copy_in_default_stream = ResolveCopyInDefaultStream();
                options.AppendExecutionProvider_CUDA(provider_options);
            } else if (provider == kTensorRtProvider) {
                OrtTensorRTProviderOptions provider_options{};
                provider_options.device_id = device_id;
                options.AppendExecutionProvider_TensorRT(provider_options);
            } else if (provider == kRocmProvider) {
                OrtROCMProviderOptions provider_options{};
                provider_options.device_id = device_id;
                options.AppendExecutionProvider_ROCM(provider_options);
            } else if (provider == kMiGraphXProvider) {
                OrtMIGraphXProviderOptions provider_options{};
                provider_options.device_id = device_id;
                options.AppendExecutionProvider_MIGraphX(provider_options);
            } else if (provider == kVitisAiProvider) {
#if ORT_API_VERSION >= 18
                const std::unordered_map<std::string, std::string> provider_options;
                options.AppendExecutionProvider_VitisAI(provider_options);
#else
                LOG_WARN("[CpuNetNode] {} is not available in ONNX Runtime headers version {}", provider,
                         ORT_API_VERSION);
                return false;
#endif
            } else if (provider == kCpuProvider) {
                Ort::ThrowOnError(OrtSessionOptionsAppendExecutionProvider_CPU(options, 1));
            } else {
                return false;
            }
            return true;
        } catch (const Ort::Exception& e) {
            LOG_WARN("[CpuNetNode] Failed to append {}: {}; skipping", provider, e.what());
        } catch (const std::exception& e) {
            LOG_WARN("[CpuNetNode] Failed to append {}: {}; skipping", provider, e.what());
        } catch (...) {
            LOG_WARN("[CpuNetNode] Failed to append {}: unknown error; skipping", provider);
        }
        return false;
    }

    void ConfigureSessionOptions(Ort::SessionOptions& options) {
        options.SetIntraOpNumThreads(2);
        options.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);
        // ORT worker threads spin-wait for the next parallel job by default.
        // With one session per detector instance and many sessions per GPU the
        // spinners burn cores that decode and pre-processing need. Blocking
        // waits add microseconds of latency but keep the CPU budget for real
        // work; this is the standard setting for multi-tenant inference hosts.
        try {
            options.AddConfigEntry("session.intra_op.allow_spinning", "0");
            options.AddConfigEntry("session.inter_op.allow_spinning", "0");
        } catch (const Ort::Exception& e) {
            LOG_WARN("[CpuNetNode] cannot disable ORT spinning: {}", e.what());
        }
    }

    size_t CountElements(const DimsVector& dims) {
        if (dims.empty())
            return 0;

        size_t count = 1;
        for (auto dim : dims) {
            if (dim <= 0)
                return 0;
            count *= static_cast<size_t>(dim);
        }
        return count;
    }

    float Float16ToFloat32(uint16_t value) {
        const uint32_t sign = (static_cast<uint32_t>(value & 0x8000)) << 16;
        uint32_t exponent   = (value >> 10) & 0x1f;
        uint32_t mantissa   = value & 0x03ff;
        uint32_t bits       = 0;

        if (exponent == 0) {
            if (mantissa == 0) {
                bits = sign;
            } else {
                exponent = 1;
                while ((mantissa & 0x0400) == 0) {
                    mantissa <<= 1;
                    exponent--;
                }
                mantissa &= 0x03ff;
                bits = sign | ((exponent + 112) << 23) | (mantissa << 13);
            }
        } else if (exponent == 0x1f) {
            bits = sign | 0x7f800000 | (mantissa << 13);
        } else {
            bits = sign | ((exponent + 112) << 23) | (mantissa << 13);
        }

        float result;
        std::memcpy(&result, &bits, sizeof(result));
        return result;
    }

    float BFloat16ToFloat32(uint16_t value) {
        const uint32_t bits = static_cast<uint32_t>(value) << 16;
        float result;
        std::memcpy(&result, &bits, sizeof(result));
        return result;
    }

}  // namespace

CpuNetNode::CpuNetNode(std::vector<std::string> providers, int provider_device_id)
    : NetNode(), providers_(std::move(providers)), provider_device_id_(provider_device_id) {
    name = NodeTypeUtils::NodeTypeToStr(NodeType::NODE_NET).append("_0");

    ConfigureSessionOptions(session_options_);
}

CpuNetNode::~CpuNetNode() = default;

void CpuNetNode::SetProviders(std::vector<std::string> providers, int provider_device_id) {
    providers_          = std::move(providers);
    provider_device_id_ = provider_device_id;
}

std::vector<std::string> CpuNetNode::ConfigureExecutionProviders() {
    std::vector<std::string> configured_providers;
    if (providers_.empty())
        return configured_providers;

    LOG_INFO("[CpuNetNode:{}] Requested execution providers: {}", name, JoinNames(providers_));

    try {
        session_options_.AddConfigEntry("session.record_ep_graph_assignment_info", "1");
    } catch (const std::exception& e) {
        LOG_WARN("[CpuNetNode:{}] Failed to enable execution-provider assignment logging: {}", name, e.what());
    }

    bool availability_known = false;
    std::set<std::string> available_providers;
    try {
        for (const auto& provider : Ort::GetAvailableProviders())
            available_providers.insert(provider);
        availability_known = true;
        const std::vector<std::string> available_list(available_providers.begin(), available_providers.end());
        LOG_INFO("[CpuNetNode:{}] ONNX Runtime available providers: {}", name,
                 JoinNames(available_list));
    } catch (const std::exception& e) {
        LOG_WARN("[CpuNetNode:{}] Failed to query ONNX Runtime providers: {}; using CPU only", name, e.what());
    }

    std::set<std::string> requested_seen;
    bool requested_accelerator = false;
    for (const auto& provider : providers_) {
        if (provider == kCpuProvider)
            continue;

        requested_accelerator = true;
        if (!requested_seen.insert(provider).second) {
            LOG_WARN("[CpuNetNode:{}] Duplicate execution provider {}; skipping", name, provider);
            continue;
        }
        if (!IsSupportedProvider(provider)) {
            LOG_WARN("[CpuNetNode:{}] Unknown execution provider {}; skipping", name, provider);
            continue;
        }
        if (!availability_known || available_providers.count(provider) == 0) {
            if (availability_known)
                LOG_WARN("[CpuNetNode:{}] Execution provider {} is not available in this ONNX Runtime build; "
                         "skipping",
                         name, provider);
            continue;
        }
        if (!AppendExecutionProvider(session_options_, provider, provider_device_id_))
            continue;

        configured_providers.push_back(provider);
        LOG_INFO("[CpuNetNode:{}] Appended execution provider {}", name, provider);
    }

    const bool cpu_configured = AppendExecutionProvider(session_options_, kCpuProvider, provider_device_id_);
    if (cpu_configured) {
        configured_providers.push_back(kCpuProvider);
    } else {
        LOG_ERRO("[CpuNetNode:{}] Failed to append CPUExecutionProvider fallback", name);
    }

    if (requested_accelerator &&
        std::none_of(configured_providers.begin(), configured_providers.end(),
                     [](const std::string& provider) { return provider != kCpuProvider; })) {
        LOG_WARN("[CpuNetNode:{}] No requested acceleration provider is usable; falling back to CPUExecutionProvider",
                 name);
    }
    LOG_INFO("[CpuNetNode:{}] Configured execution providers for device {}: {}", name, provider_device_id_,
             JoinNames(configured_providers));
    return configured_providers;
}

void CpuNetNode::LogSessionExecutionProviders(const std::vector<std::string>& configured_providers) {
    if (providers_.empty())
        return;

    // ORT 1.26 has no Session::GetProviders(); graph assignments report the
    // providers that actually received nodes in this session.
#if ORT_API_VERSION >= 24
    try {
        std::vector<std::string> assigned_providers;
        std::set<std::string> assigned_seen;
        for (const auto& subgraph : session_->GetEpGraphAssignmentInfo()) {
            auto provider = subgraph.GetEpName();
            if (assigned_seen.insert(provider).second)
                assigned_providers.push_back(std::move(provider));
        }
        LOG_INFO("[CpuNetNode:{}] Session effective execution providers: {}", name,
                 JoinNames(assigned_providers.empty() ? configured_providers : assigned_providers));
        return;
    } catch (const std::exception& e) {
        LOG_WARN("[CpuNetNode:{}] Failed to query session execution-provider assignments: {}", name, e.what());
    }
#endif
    LOG_INFO("[CpuNetNode:{}] Session effective execution providers: {}", name, JoinNames(configured_providers));
}

DeviceType CpuNetNode::GetTopBlobDeviceType() {
    return DeviceType::DEVICE_NAIVE;
}

size_t CpuNetNode::GetBottomCount() {
    return input_names_.empty() ? 1 : input_names_.size();
}

size_t CpuNetNode::GetTopCount() {
    return output_names_.empty() ? 1 : output_names_.size();
}

Status CpuNetNode::LoadWeight(const char* data, size_t size) {
    if (!data || size == 0)
        return Status(COSMO_NN_ERR_NET, "Empty model data");

    auto configured_providers = ConfigureExecutionProviders();

    try {
        session_ = std::make_unique<Ort::Session>(env_, data, size, session_options_);
    } catch (const Ort::Exception& e) {
        const std::string failure = std::string("ONNX Runtime session creation failed: ") + e.what();
        const bool had_accelerator =
            std::any_of(configured_providers.begin(), configured_providers.end(),
                        [](const std::string& provider) { return provider != kCpuProvider; });
        if (!had_accelerator)
            return Status(COSMO_NN_ERR_NET, failure);

        LOG_WARN("[CpuNetNode:{}] {}; retrying with CPUExecutionProvider only", name, failure);
        Ort::SessionOptions cpu_options;
        ConfigureSessionOptions(cpu_options);
        try {
            cpu_options.AddConfigEntry("session.record_ep_graph_assignment_info", "1");
        } catch (const std::exception& config_error) {
            LOG_WARN("[CpuNetNode:{}] Failed to enable execution-provider assignment logging: {}", name,
                     config_error.what());
        }
        if (!AppendExecutionProvider(cpu_options, kCpuProvider, provider_device_id_))
            LOG_ERRO("[CpuNetNode:{}] Failed to append CPUExecutionProvider fallback", name);
        try {
            session_ = std::make_unique<Ort::Session>(env_, data, size, cpu_options);
            configured_providers = {kCpuProvider};
        } catch (const Ort::Exception& cpu_error) {
            return Status(COSMO_NN_ERR_NET, failure + "; CPU fallback failed: " + cpu_error.what());
        }
    }

    LogSessionExecutionProviders(configured_providers);

    // Extract input info
    size_t num_inputs = session_->GetInputCount();
    input_names_.resize(num_inputs);
    input_shapes_.resize(num_inputs);
    input_types_.resize(num_inputs);

    for (size_t i = 0; i < num_inputs; i++) {
        auto name_ptr   = session_->GetInputNameAllocated(i, allocator_);
        input_names_[i] = name_ptr.get();

        auto type_info   = session_->GetInputTypeInfo(i);
        auto tensor_info = type_info.GetTensorTypeAndShapeInfo();
        input_shapes_[i] = tensor_info.GetShape();
        input_types_[i]  = tensor_info.GetElementType();

        // Replace dynamic dimensions (-1) with 1
        for (auto& dim : input_shapes_[i]) {
            if (dim < 0)
                dim = 1;
        }
    }

    // Extract output info
    size_t num_outputs = session_->GetOutputCount();
    output_names_.resize(num_outputs);
    output_shapes_.resize(num_outputs);
    output_types_.resize(num_outputs);

    for (size_t i = 0; i < num_outputs; i++) {
        auto name_ptr    = session_->GetOutputNameAllocated(i, allocator_);
        output_names_[i] = name_ptr.get();

        auto type_info    = session_->GetOutputTypeInfo(i);
        auto tensor_info  = type_info.GetTensorTypeAndShapeInfo();
        output_shapes_[i] = tensor_info.GetShape();
        output_types_[i]  = tensor_info.GetElementType();

        // Replace dynamic dimensions (-1) with 1
        for (auto& dim : output_shapes_[i]) {
            if (dim < 0)
                dim = 1;
        }
    }

    return Status{COSMO_NN_OK};
}

Status CpuNetNode::InferTopShapes() {
    // Run a shape probe: one dummy inference with correctly-sized zero inputs
    // to resolve dynamic output dimensions (e.g., [-1, 84, -1] → [1, 84, 8400]).
    // Without this, dynamic dims default to 1, causing output blobs to be
    // allocated too small and heap corruption during the real Forward memcpy.
    if (session_ && shared_resource && shared_resource->net_input_h > 0 && shared_resource->net_input_w > 0) {
        try {
            auto mem = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);

            std::vector<Ort::Value> probe_in;
            std::vector<const char*> in_ptrs, out_ptrs;
            std::vector<std::vector<float>> bufs;  // keep data alive during Run

            for (size_t i = 0; i < input_names_.size(); i++) {
                in_ptrs.push_back(input_names_[i].c_str());

                // Build correct input shape: use actual spatial dims from pipeline
                auto shape = input_shapes_[i];
                if (shape.size() == 4) {
                    shape[0] = 1;
                    shape[2] = shared_resource->net_input_h;
                    shape[3] = shared_resource->net_input_w;
                }

                size_t elem = 1;
                for (auto d : shape)
                    elem *= static_cast<size_t>(d > 0 ? d : 1);

                bufs.emplace_back(elem, 0.0f);
                probe_in.emplace_back(Ort::Value::CreateTensor<float>(mem, bufs.back().data(), elem,
                                                                      shape.data(), shape.size()));
            }

            for (auto& n : output_names_)
                out_ptrs.push_back(n.c_str());

            auto probe_out = session_->Run(Ort::RunOptions{nullptr}, in_ptrs.data(), probe_in.data(),
                                           probe_in.size(), out_ptrs.data(), out_ptrs.size());

            // Update stored output shapes with actual resolved values
            for (size_t i = 0; i < probe_out.size() && i < output_shapes_.size(); i++)
                output_shapes_[i] = probe_out[i].GetTensorTypeAndShapeInfo().GetShape();
        } catch (...) {
            if (!input_sizes_.empty())
                return Status(COSMO_NN_ERR_NET, "Selected input size shape probe failed");
            // Probe failed; fall through with original shapes (best-effort)
        }
    }

    // Build top_blob_shapes from (now resolved) output_shapes_
    top_blob_shapes.clear();
    top_blob_data_types.clear();

    for (size_t i = 0; i < output_shapes_.size(); i++) {
        DimsVector dims;
        for (auto d : output_shapes_[i])
            dims.push_back(static_cast<int>(d));
        top_blob_shapes.push_back(dims);

        DataType dt = DATA_TYPE_FLOAT;
        if (output_types_[i] == ONNX_TENSOR_ELEMENT_DATA_TYPE_INT32)
            dt = DATA_TYPE_INT32;
        else if (output_types_[i] == ONNX_TENSOR_ELEMENT_DATA_TYPE_INT8)
            dt = DATA_TYPE_INT8;
        else if (output_types_[i] == ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT8)
            dt = DATA_TYPE_UINT8;
        else if (output_types_[i] == ONNX_TENSOR_ELEMENT_DATA_TYPE_INT64)
            dt = DATA_TYPE_INT64;
        top_blob_data_types.push_back(dt);
    }
    return Status{COSMO_NN_OK};
}

Status CpuNetNode::Forward(std::vector<std::shared_ptr<Blob>>& bottom_blobs,
                           std::vector<std::shared_ptr<Blob>>& top_blobs) {
    if (!session_)
        return Status(COSMO_NN_ERR_NET, "ONNX session not loaded");

    timer.Start();

    auto memory_info = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);

    // Prepare input tensors
    std::vector<Ort::Value> input_tensors;
    std::vector<const char*> input_name_ptrs;
    std::map<std::string, std::shared_ptr<Blob>> graph_input_blobs;
    for (size_t i = 0; i < network_input_names.size() && i < bottom_blobs.size(); i++) {
        graph_input_blobs[network_input_names[i]] = bottom_blobs[i];
    }

    for (size_t i = 0; i < input_names_.size(); i++) {
        input_name_ptrs.push_back(input_names_[i].c_str());

        auto iter  = graph_input_blobs.find(input_names_[i]);
        auto blob  = (iter != graph_input_blobs.end()) ? iter->second : bottom_blobs.at(i);
        auto desc  = blob->GetBlobDesc();
        void* data = blob->GetHandle().base;

        // Use actual blob dimensions for the tensor shape.
        // input_shapes_ may have had dynamic dims (-1) replaced with 1 during LoadWeight,
        // but the real spatial dims come from the preprocess pipeline (e.g., 640x640).
        std::vector<int64_t> shape;
        for (auto d : desc.dims)
            shape.push_back(static_cast<int64_t>(d));

        size_t element_count = 1;
        for (auto d : shape)
            element_count *= static_cast<size_t>(d);

        if (input_types_[i] == ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT) {
            input_tensors.emplace_back(Ort::Value::CreateTensor<float>(
                memory_info, static_cast<float*>(data), element_count, shape.data(), shape.size()));
            // Skip diagnostic data reads when debug logging is disabled or the tensor is empty.
            if (cosmo::log::GetLogLevel() <= LOG_LEVEL_DEBUG && element_count > 0) {
                auto* fdata = static_cast<float*>(data);
                float fmin = fdata[0], fmax = fdata[0], fsum = 0;
                for (size_t k = 0; k < std::min(element_count, (size_t)100000); k++) {
                    if (fdata[k] < fmin)
                        fmin = fdata[k];
                    if (fdata[k] > fmax)
                        fmax = fdata[k];
                    fsum += fdata[k];
                }
                size_t sample = std::min(element_count, (size_t)100000);
                LOG_DEBUG(
                    "[CpuNetNode] Input[{}:{}] shape=[{},{},{},{}] min={} max={} mean={} "
                    "first5=[{},{},{},{},{}]",
                    i, input_names_[i], shape.size() > 0 ? shape[0] : 0, shape.size() > 1 ? shape[1] : 0,
                    shape.size() > 2 ? shape[2] : 0, shape.size() > 3 ? shape[3] : 0, fmin, fmax,
                    fsum / sample, element_count > 0 ? fdata[0] : 0, element_count > 1 ? fdata[1] : 0,
                    element_count > 2 ? fdata[2] : 0, element_count > 3 ? fdata[3] : 0,
                    element_count > 4 ? fdata[4] : 0);
            }
        } else if (input_types_[i] == ONNX_TENSOR_ELEMENT_DATA_TYPE_INT32) {
            input_tensors.emplace_back(Ort::Value::CreateTensor<int32_t>(
                memory_info, static_cast<int32_t*>(data), element_count, shape.data(), shape.size()));
        } else if (input_types_[i] == ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT8) {
            input_tensors.emplace_back(Ort::Value::CreateTensor<uint8_t>(
                memory_info, static_cast<uint8_t*>(data), element_count, shape.data(), shape.size()));
        } else if (input_types_[i] == ONNX_TENSOR_ELEMENT_DATA_TYPE_INT64) {
            input_tensors.emplace_back(Ort::Value::CreateTensor<int64_t>(
                memory_info, static_cast<int64_t*>(data), element_count, shape.data(), shape.size()));
        } else {
            return Status(COSMO_NN_ERR_NET, "Unsupported input data type");
        }
    }

    // Prepare output names
    std::vector<const char*> output_name_ptrs;
    for (auto& name : output_names_)
        output_name_ptrs.push_back(name.c_str());

    // Run inference
    std::vector<Ort::Value> output_tensors;
    const auto run_started = std::chrono::steady_clock::now();
    try {
        output_tensors =
            session_->Run(Ort::RunOptions{nullptr}, input_name_ptrs.data(), input_tensors.data(),
                          input_tensors.size(), output_name_ptrs.data(), output_name_ptrs.size());
    } catch (const Ort::Exception& e) {
        return Status(COSMO_NN_ERR_NET, std::string("ONNX Runtime inference failed: ") + e.what());
    }

    if (std::getenv("COSMO_NN_NODE_STATS")) {
        const uint64_t elapsed_us = static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() -
                                                                  run_started)
                .count());
        std::vector<int64_t> input_shape;
        if (!input_tensors.empty()) {
            input_shape = input_tensors[0].GetTensorTypeAndShapeInfo().GetShape();
        }
        const uint64_t frames = input_shape.empty() ? 1 : static_cast<uint64_t>(input_shape[0]);
        run_calls_ += 1;
        run_frames_ += frames;
        run_us_ += elapsed_us;
        if (run_calls_ % 200 == 0 && run_frames_ > 0) {
            LOG_INFO(
                "[CpuNetNode:{}] RUNSTATS calls:{} frames:{} avgCallMs:{:.2f} avgFrameMs:{:.2f} "
                "inputBatch:{}",
                name, run_calls_, run_frames_, static_cast<double>(run_us_) / run_calls_ / 1000.0,
                static_cast<double>(run_us_) / run_frames_ / 1000.0, frames);
        }
    }
    std::map<std::string, std::shared_ptr<Blob>> graph_output_blobs;
    for (size_t i = 0; i < network_output_names.size() && i < top_blobs.size(); i++) {
        graph_output_blobs[network_output_names[i]] = top_blobs[i];
    }

    // Copy output data to graph blobs by output name. ONNX Runtime may expose
    // outputs in a different order than config.json.
    for (size_t i = 0; i < output_tensors.size(); i++) {
        auto& tensor  = output_tensors[i];
        auto iter     = graph_output_blobs.find(output_names_[i]);
        auto top_blob = (iter != graph_output_blobs.end()) ? iter->second
                                                           : (i < top_blobs.size() ? top_blobs[i] : nullptr);
        if (!top_blob)
            continue;

        auto tensor_info = tensor.GetTensorTypeAndShapeInfo();
        auto shape       = tensor_info.GetShape();
        size_t count     = tensor_info.GetElementCount();

        const auto data_type = tensor_info.GetElementType();

        // Update top blob shape with actual output shape. Dynamic ONNX outputs
        // may be larger than the best-effort shape inferred during Init.
        auto top_desc          = top_blob->GetBlobDesc();
        const size_t old_count = CountElements(top_desc.dims);
        const size_t old_bytes =
            old_count * static_cast<size_t>(DataTypeUtils::GetBytesSize(top_desc.data_type));
        DimsVector dims;
        for (auto d : shape)
            dims.push_back(static_cast<int>(d));
        top_desc.dims = dims;
        if (data_type == ONNX_TENSOR_ELEMENT_DATA_TYPE_INT32)
            top_desc.data_type = DATA_TYPE_INT32;
        else if (data_type == ONNX_TENSOR_ELEMENT_DATA_TYPE_INT8)
            top_desc.data_type = DATA_TYPE_INT8;
        else if (data_type == ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT8)
            top_desc.data_type = DATA_TYPE_UINT8;
        else if (data_type == ONNX_TENSOR_ELEMENT_DATA_TYPE_INT64)
            top_desc.data_type = DATA_TYPE_INT64;
        else
            top_desc.data_type = DATA_TYPE_FLOAT;
        top_blob->SetBlobDesc(top_desc);

        size_t nbytes = count * DataTypeUtils::GetBytesSize(top_desc.data_type);
        auto handle   = top_blob->GetHandle();
        if (nbytes > old_bytes || !handle.base) {
            if (handle.base) {
                // Forget the store-owned pointer before freeing it so SetHandle
                // below does not free the same allocation a second time.
                top_blob->ClearHandle();
                free(handle.base);
            }
            handle.base = malloc(nbytes);
            if (!handle.base)
                return Status(COSMO_NN_ERR_NET, "Failed to allocate CPU output blob");
            handle.phy = 0;
            top_blob->SetHandle(handle);
        }

        // Copy data
        void* dst = top_blob->GetHandle().base;
        if (data_type == ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT) {
            std::memcpy(dst, tensor.GetTensorData<float>(), nbytes);
        } else if (data_type == ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT16) {
            auto* src = tensor.GetTensorData<uint16_t>();
            auto* out = static_cast<float*>(dst);
            for (size_t j = 0; j < count; j++)
                out[j] = Float16ToFloat32(src[j]);
        } else if (data_type == ONNX_TENSOR_ELEMENT_DATA_TYPE_BFLOAT16) {
            auto* src = tensor.GetTensorData<uint16_t>();
            auto* out = static_cast<float*>(dst);
            for (size_t j = 0; j < count; j++)
                out[j] = BFloat16ToFloat32(src[j]);
        } else if (data_type == ONNX_TENSOR_ELEMENT_DATA_TYPE_INT32) {
            std::memcpy(dst, tensor.GetTensorData<int32_t>(), nbytes);
        } else if (data_type == ONNX_TENSOR_ELEMENT_DATA_TYPE_INT64) {
            std::memcpy(dst, tensor.GetTensorData<int64_t>(), nbytes);
        } else {
            std::memcpy(dst, tensor.GetTensorData<void>(), nbytes);
        }
    }

    timer.Stop();
    return Status{COSMO_NN_OK};
}

}  // namespace cosmo::nn

#endif  // COSMO_NN_USE_CPU_BACKEND
