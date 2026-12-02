// Model payload formats understood by the runtime backend registry.
#pragma once

#include <string>
#include <vector>

namespace cosmo::service {

enum class ModelFormat {
    Onnx,
    OpenVinoIr,
    OpenVinoWeights,
    Rknn,
    Bmodel,
    Cenn,
    TorchScript,
    TensorRtEngine,
    Yaml,
    Labels,
    Names,
    Unknown,
};

ModelFormat FormatFromPath(const std::string& path);

/// True for files that are the executable model payload (not sidecars).
bool IsModelPayload(ModelFormat format);

/// True when the format only makes sense as a companion of another file.
bool IsSidecar(ModelFormat format);

/// True for every payload or sidecar extension the product can store, even
/// when the current binary cannot execute that backend yet.
bool IsKnownModelPath(const std::string& path);

/// Extensions this binary can actually execute, derived from the backends that
/// were compiled in. Sidecars (.yaml/.labels/.names/.json/.txt) are always
/// accepted because they never reach a backend.
std::vector<std::string> AcceptedUploadExtensions();

/// Human-readable reason when a format cannot run on this build, or empty.
std::string UnsupportedReason(ModelFormat format);

}  // namespace cosmo::service
