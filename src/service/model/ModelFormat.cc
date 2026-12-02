#include "service/model/ModelFormat.h"

#include <algorithm>
#include <cctype>

namespace cosmo::service {
namespace {

std::string LowerExtension(const std::string& path) {
    const auto dot = path.find_last_of('.');
    if (dot == std::string::npos) {
        return {};
    }
    std::string extension = path.substr(dot);
    std::transform(extension.begin(), extension.end(), extension.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return extension;
}

}  // namespace

ModelFormat FormatFromPath(const std::string& path) {
    const auto extension = LowerExtension(path);
    if (extension == ".onnx") {
        return ModelFormat::Onnx;
    }
    if (extension == ".xml") {
        return ModelFormat::OpenVinoIr;
    }
    if (extension == ".bin") {
        return ModelFormat::OpenVinoWeights;
    }
    if (extension == ".rknn") {
        return ModelFormat::Rknn;
    }
    if (extension == ".bmodel") {
        return ModelFormat::Bmodel;
    }
    if (extension == ".nn") {
        return ModelFormat::Cenn;
    }
    if (extension == ".pt" || extension == ".pth" || extension == ".torchscript") {
        return ModelFormat::TorchScript;
    }
    if (extension == ".engine" || extension == ".plan") {
        return ModelFormat::TensorRtEngine;
    }
    if (extension == ".yaml" || extension == ".yml") {
        return ModelFormat::Yaml;
    }
    if (extension == ".labels") {
        return ModelFormat::Labels;
    }
    if (extension == ".names") {
        return ModelFormat::Names;
    }
    return ModelFormat::Unknown;
}

bool IsModelPayload(ModelFormat format) {
    switch (format) {
        case ModelFormat::Onnx:
        case ModelFormat::OpenVinoIr:
        case ModelFormat::Rknn:
        case ModelFormat::Bmodel:
        case ModelFormat::Cenn:
        case ModelFormat::TorchScript:
        case ModelFormat::TensorRtEngine:
            return true;
        default:
            return false;
    }
}

bool IsSidecar(ModelFormat format) {
    switch (format) {
        case ModelFormat::OpenVinoWeights:
        case ModelFormat::Yaml:
        case ModelFormat::Labels:
        case ModelFormat::Names:
            return true;
        default:
            return false;
    }
}

std::vector<std::string> AcceptedUploadExtensions() {
    // Upload/import is intentionally broader than execution: operators can
    // stage models for a target build (RKNN/Sophon/TensorRT) on this host.
    // UnsupportedReason() is the authoritative execution-time answer.
    return {".onnx", ".xml", ".bin", ".rknn", ".bmodel", ".nn", ".rkllm", ".pt", ".pth",
            ".torchscript", ".engine", ".plan", ".txt", ".json", ".yaml", ".yml", ".labels",
            ".names", ".csv"};
}

bool IsKnownModelPath(const std::string& path) {
    const auto extension = LowerExtension(path);
    const auto accepted  = AcceptedUploadExtensions();
    return std::find(accepted.begin(), accepted.end(), extension) != accepted.end();
}

std::string UnsupportedReason(ModelFormat format) {
    switch (format) {
        case ModelFormat::Onnx:
#if defined(COSMO_NN_USE_CPU_BACKEND) || defined(COSMO_NN_USE_CUDA_BACKEND)
            return {};
#else
            return "this build has no ONNX Runtime backend";
#endif
        case ModelFormat::OpenVinoIr:
#if defined(COSMO_NN_USE_OPENVINO_BACKEND)
            return {};
#else
            return "OpenVINO backend is not compiled in";
#endif
        case ModelFormat::Rknn:
#if defined(COSMO_NN_USE_RKNN_BACKEND)
            return {};
#else
            return "RKNN backend is not compiled in";
#endif
        case ModelFormat::Bmodel:
        case ModelFormat::Cenn:
#if defined(COSMO_NN_USE_SOPHON_BACKEND)
            return {};
#else
            return "Sophon BMRT backend is not compiled in";
#endif
        case ModelFormat::TorchScript:
#if defined(COSMO_NN_USE_TORCH_BACKEND)
            return {};
#else
            return "LibTorch backend is not compiled in";
#endif
        case ModelFormat::TensorRtEngine:
#if defined(COSMO_NN_USE_TENSORRT_RUNTIME)
            return {};
#else
            return "TensorRT runtime is not compiled in";
#endif
        case ModelFormat::OpenVinoWeights:
            return "OpenVINO .bin must be uploaded together with its .xml";
        default:
            return {};
    }
}

}  // namespace cosmo::service
