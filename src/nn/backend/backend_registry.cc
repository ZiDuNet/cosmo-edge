#include "nn/backend/backend_registry.h"

#include <elf.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <fstream>
#include <mutex>
#include <set>
#include <string>
#include <sys/utsname.h>
#include <vector>

#include "util/Log.h"

namespace cosmo::nn {
namespace {

bool Exists(const char* path) {
    return access(path, F_OK) == 0;
}

std::string Lower(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return value;
}

long ReadPciVendor(const std::string& path) {
    std::ifstream vendor(path);
    std::string value;
    if (!(vendor >> value))
        return -1;
    char* end = nullptr;
    const long id = std::strtol(value.c_str(), &end, 16);
    return end != value.c_str() ? id : -1;
}

bool DrmVendorPresent(long vendor_id) {
    // Render node numbering is not stable: a discrete NVIDIA card can be
    // renderD128 while an AMD/Intel GPU is renderD129, or the reverse.
    for (int index = 128; index < 140; ++index) {
        const std::string path = "/sys/class/drm/renderD" + std::to_string(index) +
                                 "/device/vendor";
        if (ReadPciVendor(path) == vendor_id)
            return true;
    }
    return false;
}

bool AcceleratorVendorPresent(long vendor_id) {
    for (int index = 0; index < 8; ++index) {
        const std::string path =
            "/sys/class/accel/accel" + std::to_string(index) + "/device/vendor";
        if (ReadPciVendor(path) == vendor_id)
            return true;
    }
    return false;
}

bool NvidiaDevicePresent() {
    return Exists("/dev/nvidiactl") || Exists("/dev/nvidia0") || DrmVendorPresent(0x10de);
}

bool AmdGpuPresent() {
    return Exists("/dev/kfd") && DrmVendorPresent(0x1002);
}

bool IntelGpuPresent() {
    return DrmVendorPresent(0x8086);
}

bool AmdNpuPresent() {
    return AcceleratorVendorPresent(0x1022);
}

bool IntelNpuPresent() {
    return AcceleratorVendorPresent(0x8086);
}

bool RockchipNpuPresent() {
    return Exists("/dev/rknpu") || Exists("/dev/rknpu0");
}

bool SophonTpuPresent() {
    return Exists("/dev/bmdev-ctl");
}

std::string Trim(std::string value) {
    const auto not_space = [](unsigned char ch) { return std::isspace(ch) == 0; };
    value.erase(value.begin(), std::find_if(value.begin(), value.end(), not_space));
    value.erase(std::find_if(value.rbegin(), value.rend(), not_space).base(), value.end());
    return value;
}

HostPlatformStatus ProbeHostPlatform() {
    HostPlatformStatus host;
    struct utsname system_info {};
    if (uname(&system_info) == 0) {
        host.architecture = system_info.machine;
        host.os           = system_info.sysname;
    }

    std::ifstream cpuinfo("/proc/cpuinfo");
    std::string line;
    std::string cpu_implementer;
    while (std::getline(cpuinfo, line)) {
        const auto colon = line.find(':');
        if (colon == std::string::npos) {
            continue;
        }
        const std::string key   = Trim(line.substr(0, colon));
        const std::string value = Trim(line.substr(colon + 1));
        if (key == "vendor_id" && host.cpuVendor.empty()) {
            host.cpuVendor = Lower(value);
        } else if (key == "model name" && host.cpuModel.empty()) {
            host.cpuModel = value;
        } else if (key == "Hardware" && host.cpuModel.empty()) {
            host.cpuModel = value;
        } else if (key == "CPU implementer" && cpu_implementer.empty()) {
            cpu_implementer = Lower(value);
        }
    }
    if (host.cpuVendor.empty()) {
        if (cpu_implementer == "0x41") {
            host.cpuVendor = "arm";
        } else if (cpu_implementer == "0x48") {
            host.cpuVendor = "hisilicon";
        } else if (cpu_implementer == "0x4e") {
            host.cpuVendor = "nvidia";
        } else if (host.cpuModel.find("Rockchip") != std::string::npos ||
                   host.cpuModel.find("rk") != std::string::npos) {
            host.cpuVendor = "rockchip";
        } else {
            host.cpuVendor = "unknown";
        }
    }

    host.nvidiaGpu    = NvidiaDevicePresent();
    host.amdGpu       = AmdGpuPresent();
    host.amdNpu       = AmdNpuPresent();
    host.intelGpu     = IntelGpuPresent();
    host.intelNpu     = IntelNpuPresent();
    host.rockchipNpu  = RockchipNpuPresent();
    host.sophonTpu    = SophonTpuPresent();
    return host;
}

const std::vector<std::string>& LibrarySearchPaths() {
    static const std::vector<std::string> dirs = [] {
        std::vector<std::string> result;
        const auto append = [&result](const std::string& dir) {
            if (dir.empty()) {
                return;
            }
            if (std::find(result.begin(), result.end(), dir) == result.end()) {
                result.push_back(dir);
            }
        };

        if (const char* ld_path = std::getenv("LD_LIBRARY_PATH")) {
            std::string value(ld_path);
            size_t start = 0;
            while (start <= value.size()) {
                const size_t end = value.find(':', start);
                append(value.substr(start, end == std::string::npos ? std::string::npos
                                                                    : end - start));
                if (end == std::string::npos) {
                    break;
                }
                start = end + 1;
            }
        }

        char exe_path[4096] = {0};
        const ssize_t exe_len = readlink("/proc/self/exe", exe_path, sizeof(exe_path) - 1);
        if (exe_len > 0) {
            std::string exe_dir(exe_path, static_cast<size_t>(exe_len));
            const size_t slash = exe_dir.rfind('/');
            if (slash != std::string::npos) {
                exe_dir.resize(slash);
            }
            append(exe_dir);
            append(exe_dir + "/../lib");
        }

        // Common accelerator runtime locations. Library presence is still
        // verified through the ELF dependency closure below, so adding a path
        // here only widens the search, it does not imply availability.
        append("/usr/local/cuda/lib64");
        append("/usr/local/cuda/targets/x86_64-linux/lib");
        append("/usr/local/cuda/targets/aarch64-linux/lib");
        append("/opt/rocm/lib");
        append("/opt/intel/openvino/runtime/lib/intel64");
        append("/usr/lib/x86_64-linux-gnu");
        append("/lib/x86_64-linux-gnu");
        append("/usr/lib/aarch64-linux-gnu");
        append("/lib/aarch64-linux-gnu");
        append("/usr/lib64");
        append("/lib64");
        append("/usr/lib");
        append("/lib");
        return result;
    }();
    return dirs;
}

std::string FindLibraryFile(const std::string& soname) {
    if (soname.empty()) {
        return {};
    }
    if (soname.front() == '/') {
        return Exists(soname.c_str()) ? soname : std::string{};
    }
    for (const auto& dir : LibrarySearchPaths()) {
        const std::string candidate = dir + "/" + soname;
        if (Exists(candidate.c_str())) {
            return candidate;
        }
    }
    return {};
}

bool LibraryFilePresent(const char* soname) {
    return !FindLibraryFile(soname).empty();
}

struct ElfLoadSegment {
    uint64_t vaddr  = 0;
    uint64_t offset = 0;
    uint64_t filesz = 0;
};

template <typename EhdrT, typename PhdrT, typename DynT>
bool ParseElfNeeded(std::ifstream& stream, std::vector<std::string>* needed) {
    EhdrT ehdr{};
    stream.seekg(0, std::ios::beg);
    if (!stream.read(reinterpret_cast<char*>(&ehdr), sizeof(ehdr))) {
        return false;
    }
    if (ehdr.e_phnum == 0 || ehdr.e_phnum > 512 || ehdr.e_phentsize != sizeof(PhdrT)) {
        return false;
    }

    std::vector<PhdrT> phdrs(ehdr.e_phnum);
    stream.seekg(static_cast<std::streamoff>(ehdr.e_phoff), std::ios::beg);
    if (!stream.read(reinterpret_cast<char*>(phdrs.data()),
                     static_cast<std::streamsize>(phdrs.size() * sizeof(PhdrT)))) {
        return false;
    }

    std::vector<ElfLoadSegment> loads;
    const PhdrT* dynamic = nullptr;
    for (const auto& phdr : phdrs) {
        if (phdr.p_type == PT_LOAD) {
            loads.push_back({static_cast<uint64_t>(phdr.p_vaddr),
                             static_cast<uint64_t>(phdr.p_offset),
                             static_cast<uint64_t>(phdr.p_filesz)});
        } else if (phdr.p_type == PT_DYNAMIC) {
            dynamic = &phdr;
        }
    }
    // A static loader or a stripped object may legitimately carry no dynamic
    // section at all. It then has no runtime dependencies to resolve.
    if (dynamic == nullptr) {
        return true;
    }
    if (loads.empty()) {
        return false;
    }

    std::vector<DynT> entries;
    const size_t entry_count = dynamic->p_filesz / sizeof(DynT);
    if (entry_count == 0 || entry_count > 8192) {
        return false;
    }
    entries.resize(entry_count);
    stream.seekg(static_cast<std::streamoff>(dynamic->p_offset), std::ios::beg);
    if (!stream.read(reinterpret_cast<char*>(entries.data()),
                     static_cast<std::streamsize>(entries.size() * sizeof(DynT)))) {
        return false;
    }

    uint64_t strtab_vaddr = 0;
    uint64_t strtab_size  = 0;
    std::vector<uint64_t> needed_offsets;
    for (const auto& entry : entries) {
        if (entry.d_tag == DT_STRTAB) {
            strtab_vaddr = static_cast<uint64_t>(entry.d_un.d_val);
        } else if (entry.d_tag == DT_STRSZ) {
            strtab_size = static_cast<uint64_t>(entry.d_un.d_val);
        } else if (entry.d_tag == DT_NEEDED) {
            needed_offsets.push_back(static_cast<uint64_t>(entry.d_un.d_val));
        } else if (entry.d_tag == DT_NULL) {
            break;
        }
    }
    if (needed_offsets.empty()) {
        return true;
    }
    if (strtab_vaddr == 0 || strtab_size == 0) {
        return false;
    }

    uint64_t strtab_offset = 0;
    bool mapped            = false;
    for (const auto& load : loads) {
        if (strtab_vaddr >= load.vaddr && strtab_vaddr + strtab_size <= load.vaddr + load.filesz) {
            strtab_offset = load.offset + (strtab_vaddr - load.vaddr);
            mapped        = true;
            break;
        }
    }
    if (!mapped) {
        return false;
    }

    std::string strtab(static_cast<size_t>(strtab_size), '\0');
    stream.seekg(static_cast<std::streamoff>(strtab_offset), std::ios::beg);
    if (!stream.read(strtab.data(), static_cast<std::streamsize>(strtab.size()))) {
        return false;
    }

    for (const auto offset : needed_offsets) {
        if (offset >= strtab.size()) {
            continue;
        }
        const char* begin = strtab.data() + offset;
        const size_t max_len = strtab.size() - static_cast<size_t>(offset);
        const size_t len     = strnlen(begin, max_len);
        if (len > 0 && len < max_len) {
            needed->emplace_back(begin, len);
        }
    }
    return true;
}

bool ReadElfNeeded(const std::string& path, std::vector<std::string>* needed) {
    std::ifstream stream(path, std::ios::binary);
    if (!stream) {
        return false;
    }

    unsigned char ident[EI_NIDENT] = {0};
    stream.read(reinterpret_cast<char*>(ident), sizeof(ident));
    if (!stream || std::memcmp(ident, ELFMAG, SELFMAG) != 0) {
        return false;
    }
    stream.seekg(0, std::ios::beg);

    if (ident[EI_CLASS] == ELFCLASS64) {
        return ParseElfNeeded<Elf64_Ehdr, Elf64_Phdr, Elf64_Dyn>(stream, needed);
    }
    if (ident[EI_CLASS] == ELFCLASS32) {
        return ParseElfNeeded<Elf32_Ehdr, Elf32_Phdr, Elf32_Dyn>(stream, needed);
    }
    return false;
}

bool OpenVinoPluginPresent(const char* plugin) {
    return LibraryFilePresent(plugin);
}

std::vector<std::string> JoinOpenVinoCapabilities(bool cpu, bool gpu, bool npu) {
    std::vector<std::string> capabilities;
    if (cpu)
        capabilities.emplace_back("CPU");
    if (gpu)
        capabilities.emplace_back("GPU");
    if (npu)
        capabilities.emplace_back("NPU");
    return capabilities;
}

std::string Join(const std::vector<std::string>& values, const char* separator) {
    std::string joined;
    for (const auto& value : values) {
        if (!joined.empty())
            joined += separator;
        joined += value;
    }
    return joined;
}

// ONNX Runtime provider DSOs cannot be dlopened standalone: the CUDA provider
// references Provider_GetHost from libonnxruntime_providers_shared.so, which
// ORT loads first. Resolve the ELF dependency closure instead, so a provider
// whose runtime libraries (TensorRT, cuDNN, ROCm, ...) are absent is reported
// as unavailable instead of failing silently at session creation.
bool ProbeProvider(const char* dso, const char* label, std::string* detail) {
    const std::string path = FindLibraryFile(dso);
    if (path.empty()) {
        *detail = std::string("missing ") + dso;
        return false;
    }

    std::string missing;
    std::string required_by;
    if (!CheckLibraryDependencies(dso, 2, &missing, &required_by)) {
        *detail = std::string("unusable: missing ") + missing + " (needed by " + required_by + ")";
        return false;
    }
    *detail = label;
    return true;
}

}  // namespace

bool CheckLibraryDependencies(const std::string& soname_or_path, int max_depth,
                              std::string* missing, std::string* required_by) {
    if (missing != nullptr) {
        missing->clear();
    }
    if (required_by != nullptr) {
        required_by->clear();
    }

    const std::string root = FindLibraryFile(soname_or_path);
    if (root.empty()) {
        if (missing != nullptr) {
            *missing = soname_or_path;
        }
        if (required_by != nullptr) {
            *required_by = soname_or_path;
        }
        return false;
    }

    if (max_depth < 1) {
        max_depth = 1;
    }

    struct Pending {
        std::string path;
        std::string soname;
        int depth = 0;
    };

    std::deque<Pending> queue;
    std::set<std::string> visited;
    queue.push_back({root, soname_or_path, 0});

    while (!queue.empty()) {
        const Pending current = queue.front();
        queue.pop_front();

        if (!visited.insert(current.path).second) {
            continue;
        }
        if (visited.size() > 256) {
            break;
        }

        std::vector<std::string> needed;
        if (!ReadElfNeeded(current.path, &needed)) {
            if (missing != nullptr) {
                *missing = current.soname;
            }
            if (required_by != nullptr) {
                *required_by = current.soname;
            }
            return false;
        }
        if (current.depth >= max_depth) {
            continue;
        }

        for (const auto& dependency : needed) {
            const std::string resolved = FindLibraryFile(dependency);
            if (resolved.empty()) {
                if (missing != nullptr) {
                    *missing = dependency;
                }
                if (required_by != nullptr) {
                    *required_by = current.soname;
                }
                return false;
            }
            queue.push_back({resolved, dependency, current.depth + 1});
        }
    }
    return true;
}

std::vector<BackendStatus> ListBackends() {
    std::vector<BackendStatus> result;
    const auto host = ProbeHostPlatform();

#if defined(COSMO_NN_USE_CPU_BACKEND)
    result.push_back({DEVICE_CPU, "ort-cpu", true, true, "ONNX Runtime CPUExecutionProvider",
                      "any", true, true});
#else
    result.push_back({DEVICE_CPU, "ort-cpu", false, false, "not compiled in this build",
                      "any", true, false});
#endif

#if defined(COSMO_NN_USE_CUDA_BACKEND)
    constexpr bool cuda_compiled = true;
#else
    constexpr bool cuda_compiled = false;
#endif
    {
        BackendStatus status{DEVICE_CUDA, "ort-cuda", cuda_compiled, false,
                             cuda_compiled ? "no NVIDIA device"
                                           : "not compiled in this build"};
        status.vendor           = "nvidia";
        status.hardwarePresent  = host.nvidiaGpu;
        if (cuda_compiled) {
            status.available = ProbeProvider("libonnxruntime_providers_cuda.so",
                                             "CUDAExecutionProvider", &status.detail);
            status.runtimePresent = status.available;
            if (!status.hardwarePresent) {
                status.available = false;
                status.detail    = "no NVIDIA GPU device node";
            }
        }
        result.push_back(std::move(status));
    }
    {
        BackendStatus status{DEVICE_TENSORRT, "ort-tensorrt", cuda_compiled, false,
                             cuda_compiled ? "no NVIDIA device"
                                           : "not compiled in this build"};
        status.vendor           = "nvidia";
        status.hardwarePresent  = host.nvidiaGpu;
        if (cuda_compiled) {
            status.available = ProbeProvider("libonnxruntime_providers_tensorrt.so",
                                             "TensorrtExecutionProvider", &status.detail);
            status.runtimePresent = status.available;
            if (!status.hardwarePresent) {
                status.available = false;
                status.detail    = "no NVIDIA GPU device node";
            }
        }
        result.push_back(std::move(status));
    }

#if defined(COSMO_NN_USE_ORT_GPU_BACKEND)
    constexpr bool gpu_vendor_compiled = true;
#else
    constexpr bool gpu_vendor_compiled = false;
#endif
    {
        BackendStatus status{DEVICE_ROCM, "ort-rocm", gpu_vendor_compiled, false,
                             gpu_vendor_compiled ? "no AMD GPU device"
                                                 : "not compiled in this build"};
        status.vendor           = "amd";
        status.hardwarePresent  = host.amdGpu;
        if (gpu_vendor_compiled) {
            status.available = ProbeProvider("libonnxruntime_providers_rocm.so",
                                             "ROCMExecutionProvider", &status.detail);
            status.runtimePresent = status.available;
            if (!status.hardwarePresent) {
                status.available = false;
                status.detail    = "no AMD GPU (/dev/kfd + render node)";
            }
        }
        result.push_back(std::move(status));
    }
    {
        BackendStatus status{DEVICE_MIGRAPHX, "ort-migraphx", gpu_vendor_compiled, false,
                             gpu_vendor_compiled ? "no AMD GPU device"
                                                 : "not compiled in this build"};
        status.vendor           = "amd";
        status.hardwarePresent  = host.amdGpu;
        if (gpu_vendor_compiled) {
            status.available = ProbeProvider("libonnxruntime_providers_migraphx.so",
                                             "MIGraphXExecutionProvider", &status.detail);
            status.runtimePresent = status.available;
            if (!status.hardwarePresent) {
                status.available = false;
                status.detail    = "no AMD GPU (/dev/kfd + render node)";
            }
        }
        result.push_back(std::move(status));
    }
    {
        BackendStatus status{DEVICE_VITISAI, "ort-vitisai", gpu_vendor_compiled, false,
                             gpu_vendor_compiled ? "no AMD NPU device"
                                                 : "not compiled in this build"};
        status.vendor           = "amd";
        status.hardwarePresent  = host.amdNpu;
        if (gpu_vendor_compiled) {
            status.available = ProbeProvider("libonnxruntime_providers_vitisai.so",
                                             "VitisAIExecutionProvider (Ryzen AI NPU)",
                                             &status.detail);
            status.runtimePresent = status.available;
            if (!status.hardwarePresent) {
                status.available = false;
                status.detail    = "no AMD XDNA NPU device";
            }
        }
        result.push_back(std::move(status));
    }

#if defined(COSMO_NN_USE_OPENVINO_BACKEND)
    constexpr bool openvino_compiled = true;
#else
    constexpr bool openvino_compiled = false;
#endif
    {
        if (!openvino_compiled) {
            result.push_back(
                {DEVICE_OPENVINO, "openvino", false, false, "not compiled in this build",
                 "intel", false, false});
        } else {
            const bool cpu_plugin = OpenVinoPluginPresent("libopenvino_intel_cpu_plugin.so");
            const bool gpu_plugin = OpenVinoPluginPresent("libopenvino_intel_gpu_plugin.so") &&
                                    IntelGpuPresent();
            const bool npu_plugin =
                OpenVinoPluginPresent("libopenvino_intel_npu_plugin.so") && IntelNpuPresent();
            const auto capabilities = JoinOpenVinoCapabilities(cpu_plugin, gpu_plugin, npu_plugin);
            BackendStatus status{DEVICE_OPENVINO, "openvino", true, !capabilities.empty(),
                                 capabilities.empty() ? "no OpenVINO device plugin found"
                                                      : Join(capabilities, "/") + " plugin"};
            status.vendor          = "intel";
            // OpenVINO CPU is a usable runtime on any supported x86 CPU. GPU
            // and NPU capability is true only when both the plugin and the
            // corresponding hardware node are present.
            status.hardwarePresent = host.intelGpu || host.intelNpu || cpu_plugin;
            status.runtimePresent  = !capabilities.empty();
            if (status.available && (gpu_plugin || npu_plugin)) {
                status.detail += " (device nodes present)";
            }
            result.push_back(std::move(status));
        }
    }

#if defined(COSMO_NN_USE_RKNN_BACKEND)
    {
        const bool npu_present = host.rockchipNpu;
        result.push_back({DEVICE_RKNN, "rknn", true, npu_present,
                          npu_present ? "Rockchip RKNN NPU" : "no Rockchip NPU device",
                          "rockchip", npu_present, true});
    }
#else
    result.push_back({DEVICE_RKNN, "rknn", false, false, "not compiled in this build",
                      "rockchip", host.rockchipNpu, false});
#endif

#if defined(COSMO_NN_USE_SOPHON_BACKEND)
    {
        const bool tpu_present = host.sophonTpu;
        result.push_back({DEVICE_SOPHON_TPU, "bmrt", true, tpu_present,
                          tpu_present ? "Sophon TPU" : "no Sophon TPU device",
                          "sophon", tpu_present, true});
    }
#else
    result.push_back({DEVICE_SOPHON_TPU, "bmrt", false, false, "not compiled in this build",
                      "sophon", host.sophonTpu, false});
#endif

    return result;
}

HostPlatformStatus GetHostPlatformStatus() {
    return ProbeHostPlatform();
}

bool BackendAvailable(DeviceType device) {
    const auto backends = ListBackends();
    const auto it = std::find_if(backends.begin(), backends.end(),
                                 [device](const BackendStatus& s) { return s.device == device; });
    return it != backends.end() && it->available;
}

bool DeviceFromName(const std::string& name, DeviceType* device) {
    if (device == nullptr) {
        return false;
    }
    const auto key = Lower(name);

    if (key == "cpu" || key == "ort-cpu") {
        *device = DEVICE_CPU;
        return true;
    }
    if (key == "cuda" || key == "gpu" || key == "ort-cuda") {
        *device = DEVICE_CUDA;
        return true;
    }
    if (key == "tensorrt" || key == "trt" || key == "ort-tensorrt") {
        *device = DEVICE_TENSORRT;
        return true;
    }
    if (key == "rocm" || key == "ort-rocm" || key == "amd-gpu") {
        *device = DEVICE_ROCM;
        return true;
    }
    if (key == "migraphx" || key == "ort-migraphx") {
        *device = DEVICE_MIGRAPHX;
        return true;
    }
    if (key == "vitisai" || key == "ort-vitisai" || key == "ryzenai" || key == "amd-npu" ||
        key == "npu") {
        *device = DEVICE_VITISAI;
        return true;
    }
    if (key == "openvino" || key == "intel" || key == "intel-gpu") {
        *device = DEVICE_OPENVINO;
        return true;
    }
    if (key == "rknn" || key == "rockchip") {
        *device = DEVICE_RKNN;
        return true;
    }
    if (key == "bmrt" || key == "sophon") {
        *device = DEVICE_SOPHON_TPU;
        return true;
    }
    return false;
}

const char* DeviceName(DeviceType device) {
    switch (device) {
        case DEVICE_CPU:
            return "cpu";
        case DEVICE_CUDA:
            return "cuda";
        case DEVICE_TENSORRT:
            return "tensorrt";
        case DEVICE_ROCM:
            return "rocm";
        case DEVICE_MIGRAPHX:
            return "migraphx";
        case DEVICE_VITISAI:
            return "vitisai";
        case DEVICE_OPENVINO:
            return "openvino";
        case DEVICE_RKNN:
            return "rknn";
        case DEVICE_SOPHON_TPU:
            return "bmrt";
        default:
            return "unknown";
    }
}

std::vector<std::string> ExecutionProvidersForDevice(DeviceType device) {
    switch (device) {
        case DEVICE_CPU:
            return {"CPUExecutionProvider"};
        case DEVICE_CUDA:
            return {"CUDAExecutionProvider", "CPUExecutionProvider"};
        case DEVICE_TENSORRT:
            return {"TensorrtExecutionProvider", "CPUExecutionProvider"};
        case DEVICE_ROCM:
            return {"ROCMExecutionProvider", "CPUExecutionProvider"};
        case DEVICE_MIGRAPHX:
            return {"MIGraphXExecutionProvider", "CPUExecutionProvider"};
        case DEVICE_VITISAI:
            return {"VitisAIExecutionProvider", "CPUExecutionProvider"};
        default:
            return {};
    }
}

DeviceType FirstAvailable(const std::vector<DeviceType>& preference, DeviceType fallback) {
    for (const auto device : preference) {
        if (BackendAvailable(device)) {
            return device;
        }
    }
    return fallback;
}

void LogBackendInventory() {
    static std::once_flag logged;
    std::call_once(logged, []() {
        const auto backends = ListBackends();
        const auto compiled = std::count_if(backends.begin(), backends.end(),
                                            [](const BackendStatus& status) {
                                                return status.compiled;
                                            });
        LOG_INFO("[BackendRegistry] {} backend entries, {} compiled in this build",
                 backends.size(), compiled);
        for (const auto& backend : backends) {
            LOG_INFO("[BackendRegistry] {:<14} device={:<10} compiled={} available={} detail={}",
                     backend.name, DeviceName(backend.device), backend.compiled, backend.available,
                     backend.detail);
        }
    });
}

}  // namespace cosmo::nn
