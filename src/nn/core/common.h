#pragma once

#include <map>
#include <string>
#include <vector>

#include "nn/core/macros.h"

namespace cosmo::nn {

typedef enum {
    DATA_TYPE_FLOAT = 0,
    DATA_TYPE_INT32,
    DATA_TYPE_HALF,
    DATA_TYPE_BFP16,
    DATA_TYPE_UINT8,
    DATA_TYPE_INT8,
    DATA_TYPE_INT64,
} DataType;

typedef enum {
    DATA_FORMAT_NCHW = 0,
    DATA_FORMAT_NHWC,
    DATA_FORMAT_NC4HW4,
} DataFormat;

typedef enum {
    DEVICE_NAIVE      = 0x0000,
    DEVICE_SOPHON_TPU = 0x0007,
    DEVICE_CPU        = 0x0010,
    DEVICE_RKNN       = 0x0011,
    // Host-memory inference backends that share the CPU preprocessing graph.
    DEVICE_CUDA       = 0x0012,
    DEVICE_OPENVINO   = 0x0013,
    // Host-memory ONNX Runtime execution providers. They share the CPU
    // preprocessing graph but select a different device-specific EP.
    DEVICE_ROCM       = 0x0014,
    DEVICE_MIGRAPHX   = 0x0015,
    DEVICE_VITISAI    = 0x0016,
    // TensorRT is a distinct ONNX Runtime execution provider. It must not be
    // folded into CUDA: the two providers have different capabilities and
    // different provider libraries.
    DEVICE_TENSORRT   = 0x0017,
} DeviceType;

// Centralizes the graph's memory-boundary decision. New backends that consume
// and produce host buffers extend this capability without duplicating CPU
// checks throughout graph wiring and inference adapters.
inline bool UsesHostMemory(DeviceType device_type) {
    return device_type == DEVICE_NAIVE || device_type == DEVICE_CPU || device_type == DEVICE_RKNN ||
           device_type == DEVICE_CUDA || device_type == DEVICE_OPENVINO ||
           device_type == DEVICE_ROCM || device_type == DEVICE_MIGRAPHX ||
           device_type == DEVICE_VITISAI || device_type == DEVICE_TENSORRT;
}

struct PUBLIC BackendConfig {
    DeviceType device_type = DEVICE_SOPHON_TPU;
    int device_id          = 0;
    DataFormat data_format = DATA_FORMAT_NCHW;
};

using DimsVector = std::vector<int>;
using ShapesMap  = std::map<std::string, DimsVector>;

}  // namespace cosmo::nn
