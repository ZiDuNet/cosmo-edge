#include "catch_amalgamated.hpp"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <string>
#include <vector>

#include "nn/backend/backend_registry.h"

namespace cosmo::nn {
namespace {

TEST_CASE("Backend registry maps accelerator names to distinct devices", "[nn][backend]") {
    DeviceType device = DEVICE_NAIVE;

    REQUIRE(DeviceFromName("cuda", &device));
    CHECK(device == DEVICE_CUDA);
    REQUIRE(DeviceFromName("gpu", &device));
    CHECK(device == DEVICE_CUDA);
    REQUIRE(DeviceFromName("tensorrt", &device));
    CHECK(device == DEVICE_TENSORRT);
    REQUIRE(DeviceFromName("ort-tensorrt", &device));
    CHECK(device == DEVICE_TENSORRT);
    REQUIRE(DeviceFromName("rocm", &device));
    CHECK(device == DEVICE_ROCM);
    REQUIRE(DeviceFromName("migraphx", &device));
    CHECK(device == DEVICE_MIGRAPHX);
    REQUIRE(DeviceFromName("vitisai", &device));
    CHECK(device == DEVICE_VITISAI);
    REQUIRE(DeviceFromName("openvino", &device));
    CHECK(device == DEVICE_OPENVINO);
}

TEST_CASE("Device names are stable and unique", "[nn][backend]") {
    const std::vector<DeviceType> devices{DEVICE_CPU,      DEVICE_CUDA,   DEVICE_TENSORRT,
                                          DEVICE_ROCM,     DEVICE_MIGRAPHX, DEVICE_VITISAI,
                                          DEVICE_OPENVINO, DEVICE_RKNN,   DEVICE_SOPHON_TPU};
    std::vector<std::string> names;
    for (const auto device : devices) {
        names.emplace_back(DeviceName(device));
        DeviceType round_trip = DEVICE_NAIVE;
        REQUIRE(DeviceFromName(DeviceName(device), &round_trip));
        CHECK(round_trip == device);
    }
    std::sort(names.begin(), names.end());
    CHECK(std::adjacent_find(names.begin(), names.end()) == names.end());
}

TEST_CASE("Execution provider mapping keeps CPU fallback", "[nn][backend]") {
    CHECK(ExecutionProvidersForDevice(DEVICE_CPU) ==
          std::vector<std::string>{"CPUExecutionProvider"});
    CHECK(ExecutionProvidersForDevice(DEVICE_CUDA) ==
          std::vector<std::string>{"CUDAExecutionProvider", "CPUExecutionProvider"});
    const auto tensorrt = ExecutionProvidersForDevice(DEVICE_TENSORRT);
    REQUIRE(tensorrt.size() == 2);
    CHECK(tensorrt[0] == "TensorrtExecutionProvider");
    CHECK(tensorrt[1] == "CPUExecutionProvider");
    CHECK(ExecutionProvidersForDevice(DEVICE_OPENVINO).empty());
}

TEST_CASE("Every compiled backend is reported exactly once", "[nn][backend]") {
    const auto backends = ListBackends();
    std::vector<DeviceType> devices;
    for (const auto& backend : backends) {
        REQUIRE_FALSE(backend.name.empty());
        REQUIRE_FALSE(backend.detail.empty());
        if (!backend.compiled) {
            CHECK_FALSE(backend.available);
        }
        CHECK(std::find(devices.begin(), devices.end(), backend.device) == devices.end());
        devices.push_back(backend.device);
    }
}

TEST_CASE("Backend admission follows the detected accelerator vendor", "[nn][backend]") {
    const auto host = GetHostPlatformStatus();
    const auto backends = ListBackends();
    const auto available = [&backends](DeviceType device) {
        const auto it = std::find_if(
            backends.begin(), backends.end(),
            [device](const BackendStatus& status) { return status.device == device; });
        return it != backends.end() && it->available;
    };

    if (!host.nvidiaGpu) {
        CHECK_FALSE(available(DEVICE_CUDA));
        CHECK_FALSE(available(DEVICE_TENSORRT));
    }
    if (!host.amdGpu) {
        CHECK_FALSE(available(DEVICE_ROCM));
        CHECK_FALSE(available(DEVICE_MIGRAPHX));
    }
    if (!host.amdNpu) {
        CHECK_FALSE(available(DEVICE_VITISAI));
    }
    if (!host.rockchipNpu) {
        CHECK_FALSE(available(DEVICE_RKNN));
    }
    if (!host.sophonTpu) {
        CHECK_FALSE(available(DEVICE_SOPHON_TPU));
    }
}

TEST_CASE("Missing libraries are reported by name", "[nn][backend]") {
    std::string missing;
    std::string required_by;
    CHECK_FALSE(CheckLibraryDependencies("libcosmo-does-not-exist.so.99", 1, &missing,
                                         &required_by));
    CHECK(missing == "libcosmo-does-not-exist.so.99");
}

TEST_CASE("Non-ELF files fail dependency inspection", "[nn][backend]") {
    const std::string path = "/tmp/cosmo_backend_registry_not_elf.bin";
    {
        std::ofstream out(path, std::ios::binary);
        out << "not an elf object";
    }
    std::string missing;
    std::string required_by;
    CHECK_FALSE(CheckLibraryDependencies(path, 1, &missing, &required_by));
    std::remove(path.c_str());
}

TEST_CASE("System libc dependency closure resolves", "[nn][backend]") {
    std::string missing;
    std::string required_by;
    const bool resolved = CheckLibraryDependencies("libc.so.6", 1, &missing, &required_by);
    INFO("missing=" << missing << " required_by=" << required_by);
    CHECK(resolved);
}

}  // namespace
}  // namespace cosmo::nn
