#ifdef COSMO_NN_USE_CPU_BACKEND

#include "service/system/impl/AcceleratorMetricsProvider.h"

#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <fstream>
#include <limits>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "util/Exec.h"

namespace cosmo::service::detail {
namespace {

    namespace fs = std::filesystem;

    struct GpuTotals {
        double utilization{0.0};
        bool utilization_available{false};
        int64_t total_mb{0};
        int64_t available_mb{0};
        std::vector<std::string> names;
        std::vector<cosmo::MsgGpuDevUsage> devices;
    };

    bool Exists(const std::string& path) {
        return access(path.c_str(), F_OK) == 0;
    }

    std::string ReadText(const fs::path& path) {
        std::ifstream stream(path);
        if (!stream) {
            return {};
        }
        std::string value((std::istreambuf_iterator<char>(stream)),
                          std::istreambuf_iterator<char>());
        while (!value.empty() &&
               std::isspace(static_cast<unsigned char>(value.back())) != 0) {
            value.pop_back();
        }
        const auto first = value.find_first_not_of(" \t\r\n");
        return first == std::string::npos ? std::string{} : value.substr(first);
    }

    bool ReadInt64(const fs::path& path, int64_t* value) {
        if (value == nullptr) {
            return false;
        }
        std::ifstream stream(path);
        int64_t parsed = 0;
        if (!(stream >> parsed)) {
            return false;
        }
        *value = parsed;
        return true;
    }

    std::vector<std::string> SplitCsv(const std::string& line) {
        std::vector<std::string> fields;
        std::stringstream stream(line);
        std::string field;
        while (std::getline(stream, field, ',')) {
            const auto first = field.find_first_not_of(" \t\r\n");
            const auto last  = field.find_last_not_of(" \t\r\n");
            fields.push_back(first == std::string::npos ? std::string{}
                                                        : field.substr(first, last - first + 1));
        }
        return fields;
    }

    bool ParseNumber(const std::string& text, double* value) {
        if (value == nullptr || text.empty() || text == "N/A" || text == "[N/A]") {
            return false;
        }
        try {
            size_t consumed = 0;
            const double parsed = std::stod(text, &consumed);
            if (consumed == 0) {
                return false;
            }
            *value = parsed;
            return true;
        } catch (const std::exception&) {
            return false;
        }
    }

    bool QueryNvidia(GpuTotals* totals, std::string* detail) {
        if (!Exists("/dev/nvidiactl") && !Exists("/dev/nvidia0")) {
            return false;
        }

        std::string output;
        const int status = cosmo::util::ExecWithOutputLimit(
            {"nvidia-smi",
             "--query-gpu=index,name,memory.total,memory.used,memory.free,utilization.gpu",
             "--format=csv,noheader,nounits"},
            output, 64 * 1024);
        if (status != 0) {
            if (detail != nullptr) {
                *detail = "NVIDIA GPU detected, nvidia-smi query failed";
            }
            return true;
        }

        std::stringstream lines(output);
        std::string line;
        double max_utilization = 0.0;
        bool utilization_available = false;
        double device_total_mb = 0.0;
        double device_used_mb  = 0.0;
        double device_free_mb  = 0.0;
        double device_util     = 0.0;
        while (std::getline(lines, line)) {
            const auto fields = SplitCsv(line);
            if (fields.size() < 6 || fields[1].empty()) {
                continue;
            }
            if (!ParseNumber(fields[2], &device_total_mb) ||
                !ParseNumber(fields[4], &device_free_mb)) {
                continue;
            }
            if (!ParseNumber(fields[3], &device_used_mb)) {
                device_used_mb = std::max(0.0, device_total_mb - device_free_mb);
            }
            const bool has_util = ParseNumber(fields[5], &device_util) &&
                                  device_util >= 0.0;
            if (has_util) {
                device_util = std::clamp(device_util, 0.0, 100.0);
                max_utilization = std::max(max_utilization, device_util);
                utilization_available = true;
            }

            const auto total = static_cast<int64_t>(device_total_mb);
            const auto free  = static_cast<int64_t>(device_free_mb);
            const auto used  = static_cast<int64_t>(device_used_mb);
            cosmo::MsgGpuDevUsage device;
            device.gpuusage        = has_util ? device_util / 100.0 : 0.0;
            device.gpumemtotal     = total;
            device.gpumemavailable = std::clamp<int64_t>(free, 0, total);
            device.gpumem          = std::clamp<int64_t>(used, 0, total);
            device.gpumemusage =
                total > 0 ? static_cast<double>(device.gpumem) / static_cast<double>(total) : 0.0;
            totals->devices.push_back(device);
            totals->total_mb += total;
            totals->available_mb += device.gpumemavailable;
            totals->names.push_back(fields[1]);
        }

        if (totals->devices.empty()) {
            return false;
        }
        totals->utilization           = max_utilization / 100.0;
        totals->utilization_available = utilization_available;
        if (detail != nullptr) {
            *detail = "nvidia-smi";
        }
        return true;
    }

    bool VendorIdForCard(const fs::path& card, long* vendor) {
        if (vendor == nullptr) {
            return false;
        }
        std::ifstream stream(card / "device" / "vendor");
        std::string value;
        if (!(stream >> value)) {
            return false;
        }
        try {
            *vendor = std::stol(value, nullptr, 0);
        } catch (const std::exception&) {
            return false;
        }
        return true;
    }

    bool QueryAmd(GpuTotals* totals, std::string* detail) {
        long card_vendor = 0;
        std::error_code error;
        for (const auto& entry : fs::directory_iterator("/sys/class/drm", error)) {
            if (error) {
                break;
            }
            const std::string filename = entry.path().filename().string();
            if (filename.rfind("card", 0) != 0 ||
                filename.size() <= 4 ||
                !std::all_of(filename.begin() + 4, filename.end(), [](unsigned char ch) {
                    return std::isdigit(ch) != 0;
                })) {
                continue;
            }
            if (!VendorIdForCard(entry.path(), &card_vendor) || card_vendor != 0x1002) {
                continue;
            }

            const auto device_dir = entry.path() / "device";
            int64_t vram_total = 0;
            int64_t vram_used  = 0;
            int64_t gtt_total  = 0;
            int64_t gtt_used   = 0;
            ReadInt64(device_dir / "mem_info_vram_total", &vram_total);
            ReadInt64(device_dir / "mem_info_vram_used", &vram_used);
            ReadInt64(device_dir / "mem_info_gtt_total", &gtt_total);
            ReadInt64(device_dir / "mem_info_gtt_used", &gtt_used);

            int64_t total_bytes = vram_total;
            int64_t used_bytes  = vram_used;
            if (gtt_total > vram_total) {
                total_bytes = gtt_total;
                used_bytes  = gtt_used;
            }
            int64_t busy = 0;
            const bool has_busy = ReadInt64(device_dir / "gpu_busy_percent", &busy);

            std::string name = ReadText(device_dir / "product_name");
            if (name.empty()) {
                name = "AMD GPU";
            }

            constexpr int64_t kMebibyte = 1024 * 1024;
            const auto total_mb = total_bytes > 0 ? total_bytes / kMebibyte : 0;
            const auto used_mb  = used_bytes > 0 ? used_bytes / kMebibyte : 0;
            const auto free_mb  = std::max<int64_t>(0, total_mb - used_mb);
            cosmo::MsgGpuDevUsage gpu;
            gpu.gpumemtotal     = total_mb;
            gpu.gpumemavailable = free_mb;
            gpu.gpumem          = std::clamp<int64_t>(used_mb, 0, total_mb);
            gpu.gpumemusage =
                total_mb > 0 ? static_cast<double>(gpu.gpumem) / static_cast<double>(total_mb) : 0.0;
            if (has_busy) {
                gpu.gpuusage = static_cast<double>(std::clamp<int64_t>(busy, 0, 100)) / 100.0;
                totals->utilization_available = true;
                totals->utilization = std::max(totals->utilization, gpu.gpuusage);
            }
            totals->devices.push_back(gpu);
            totals->names.push_back(std::move(name));
            totals->total_mb += total_mb;
            totals->available_mb += free_mb;
            if (detail != nullptr) {
                *detail = "amdgpu sysfs";
            }
        }
        return !totals->devices.empty();
    }

    bool IntelGpuPresent() {
        long card_vendor = 0;
        std::error_code error;
        for (const auto& entry : fs::directory_iterator("/sys/class/drm", error)) {
            if (error) {
                break;
            }
            const std::string filename = entry.path().filename().string();
            if (filename.rfind("card", 0) == 0 &&
                VendorIdForCard(entry.path(), &card_vendor) && card_vendor == 0x8086) {
                return true;
            }
        }
        return false;
    }

}  // namespace

class HostAcceleratorMetricsProvider final : public AcceleratorMetricsProvider {
public:
    cosmo::MsgGpuInfo QueryUtilization() override {
        GpuTotals totals;
        std::string detail;
        bool nvidia = false;
        bool amd    = false;
        try {
            nvidia = QueryNvidia(&totals, &detail);
        } catch (const std::exception&) {
            nvidia = false;
        }
        if (!nvidia) {
            try {
                amd = QueryAmd(&totals, &detail);
            } catch (const std::exception&) {
                amd = false;
            }
        }

        cosmo::MsgGpuInfo result;
        result.acceleratorType   = "none";
        result.acceleratorVendor = "none";
        result.memoryDomain      = "none";
        if (!totals.devices.empty()) {
            result.acceleratorType   = "gpu";
            result.acceleratorVendor = nvidia ? "nvidia" : (amd ? "amd" : "unknown");
            result.utilizationMetric = detail;
            result.acceleratorName   = totals.names.size() == 1
                                           ? totals.names.front()
                                           : std::to_string(totals.names.size()) + " GPUs";
            result.gpuCapacity       = result.acceleratorName;
            result.gpudevusage       = std::move(totals.devices);
            result.gpumemtotal       = totals.total_mb;
            result.gpumemavailable   = totals.available_mb;
            result.gpumemusage =
                totals.total_mb > 0
                    ? static_cast<double>(totals.total_mb - totals.available_mb) /
                          static_cast<double>(totals.total_mb)
                    : 0.0;
            result.gpuusage          = totals.utilization;
            result.gpuusageAvailable = totals.utilization_available;
            result.utilizationDetail = detail;
            result.memoryDomain =
                totals.total_mb > 0 ? "dedicated-accelerator" : "none";
        } else if (nvidia) {
            result.acceleratorType   = "gpu";
            result.acceleratorVendor = "nvidia";
            result.acceleratorName   = "NVIDIA GPU";
            result.gpuCapacity       = "NVIDIA GPU";
            result.gpuusageAvailable = false;
            result.utilizationDetail = detail.empty() ? "nvidia-smi query failed" : detail;
        } else if (IntelGpuPresent()) {
            result.acceleratorType   = "gpu";
            result.acceleratorVendor = "intel";
            result.acceleratorName   = "Intel GPU";
            result.gpuCapacity       = "Intel GPU";
            result.gpuusageAvailable = false;
            result.utilizationDetail =
                "Intel GPU detected; no portable utilization source (install intel_gpu_top)";
        }
        return result;
    }

    int64_t QueryAvailableMemoryMB() override {
        const auto info = QueryUtilization();
        return info.acceleratorType == "gpu" ? info.gpumemavailable : 0;
    }
};

std::unique_ptr<AcceleratorMetricsProvider> CreateAcceleratorMetricsProvider() {
    return std::make_unique<HostAcceleratorMetricsProvider>();
}

}  // namespace cosmo::service::detail

#endif  // COSMO_NN_USE_CPU_BACKEND
