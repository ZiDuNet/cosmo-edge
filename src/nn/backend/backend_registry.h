// Runtime inference backend registry.
//
// The build decides which backends are *compiled in*; this registry decides
// which of them are *usable* on the current machine and maps the user-facing
// engine/device names to a DeviceType. It intentionally performs cheap probes
// only (device nodes, provider libraries) and never initialises a runtime.
#pragma once

#include <string>
#include <vector>

#include "nn/core/common.h"

namespace cosmo::nn {

struct BackendStatus {
    DeviceType device;
    std::string name;     // stable id, e.g. "ort-cuda", "openvino", "rknn"
    bool compiled;        // built into this binary
    bool available;       // usable on this host right now
    std::string detail;   // provider/device summary or the reason it is unavailable
    std::string vendor;   // nvidia, amd, intel, rockchip, sophon, any
    bool hardwarePresent{false};
    bool runtimePresent{false};
};

/// Host-side platform facts used by the model UI and backend admission. This
/// deliberately reports hardware separately from runtime availability: an
/// NVIDIA GPU with a missing cuDNN is still an NVIDIA host, but CUDA is not
/// selectable until the provider is usable.
struct HostPlatformStatus {
    std::string architecture;
    std::string os;
    std::string cpuVendor;
    std::string cpuModel;
    bool nvidiaGpu{false};
    bool amdGpu{false};
    bool amdNpu{false};
    bool intelGpu{false};
    bool intelNpu{false};
    bool rockchipNpu{false};
    bool sophonTpu{false};
};

/// All backends compiled into this binary, with a best-effort availability probe.
std::vector<BackendStatus> ListBackends();

/// Best-effort, non-blocking host platform inventory.
HostPlatformStatus GetHostPlatformStatus();

/// True when the backend is compiled in and the host probe succeeds.
bool BackendAvailable(DeviceType device);

/// Resolve "auto", "cpu", "cuda", "tensorrt", "openvino", "rocm", "npu", ...
/// Unknown names return false and leave `device` untouched.
bool DeviceFromName(const std::string& name, DeviceType* device);

/// Stable lower-case id for logs and model config ("cpu", "cuda", "openvino").
const char* DeviceName(DeviceType device);

/// Ordered ONNX Runtime execution providers for a device. The CPU fallback is
/// included for accelerator providers so a model with unsupported nodes still
/// runs instead of failing session creation.
std::vector<std::string> ExecutionProvidersForDevice(DeviceType device);

/// First available backend from an ordered preference list.
DeviceType FirstAvailable(const std::vector<DeviceType>& preference, DeviceType fallback);

/// Emit the complete compiled/available backend table once at startup.
void LogBackendInventory();

/// Resolve `soname_or_path` (a soname such as "libcudnn.so.9" or an absolute
/// path) against the process library search path and verify that every
/// DT_NEEDED entry up to `max_depth` levels can also be located. Returns false
/// when the object itself, or the first unresolved dependency, is missing.
///
/// `missing` receives the unresolved soname and `required_by` the object that
/// referenced it, which makes probe failures actionable in the log.
bool CheckLibraryDependencies(const std::string& soname_or_path, int max_depth,
                              std::string* missing, std::string* required_by);

}  // namespace cosmo::nn
