#ifdef COSMO_NN_USE_OPENVINO_BACKEND

#include "nn/device/openvino/openvino_net_node.h"

#include <algorithm>
#include <chrono>
#include <cctype>
#include <climits>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <istream>
#include <map>
#include <streambuf>

#include <openvino/frontend/manager.hpp>

#include "nn/node/node_type_utils.h"
#include "nn/utils/data_type_utils.h"
#include "util/Log.h"

namespace cosmo::nn {
namespace {

// Read-only stream over a caller-owned model buffer. The ONNX Frontend accepts
// std::istream* as an in-memory source, so the model never touches a temp file.
class MemoryStreamBuf : public std::streambuf {
public:
    MemoryStreamBuf(const char* data, size_t size) : data_(data), size_(size) {
        setg(const_cast<char*>(data_), const_cast<char*>(data_), const_cast<char*>(data_) + size_);
    }

protected:
    pos_type seekoff(off_type off, std::ios_base::seekdir dir, std::ios_base::openmode which) override {
        if ((which & std::ios_base::in) == 0)
            return pos_type(off_type(-1));

        off_type base = 0;
        if (dir == std::ios_base::cur)
            base = gptr() - eback();
        else if (dir == std::ios_base::end)
            base = static_cast<off_type>(size_);

        const off_type pos = base + off;
        if (pos < 0 || static_cast<size_t>(pos) > size_)
            return pos_type(off_type(-1));

        setg(const_cast<char*>(data_), const_cast<char*>(data_) + pos, const_cast<char*>(data_) + size_);
        return pos_type(pos);
    }

    pos_type seekpos(pos_type pos, std::ios_base::openmode which) override {
        return seekoff(off_type(pos), std::ios_base::beg, which);
    }

private:
    const char* data_;
    size_t size_;
};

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

bool DimsToShape(const DimsVector& dims, ov::Shape& shape) {
    shape.clear();
    shape.reserve(dims.size());
    for (auto dim : dims) {
        if (dim <= 0)
            return false;
        shape.push_back(static_cast<size_t>(dim));
    }
    return !shape.empty();
}

bool ShapeToDims(const ov::Shape& shape, DimsVector& dims) {
    dims.clear();
    dims.reserve(shape.size());
    for (auto dim : shape) {
        if (dim > static_cast<size_t>(INT_MAX))
            return false;
        dims.push_back(static_cast<int>(dim));
    }
    return !dims.empty();
}

std::vector<std::string> PortNames(const ov::Output<const ov::Node>& port) {
    std::vector<std::string> names;
    const auto& port_names = port.get_names();
    names.assign(port_names.begin(), port_names.end());
    std::sort(names.begin(), names.end());
    return names;
}

std::string PortName(const ov::Output<const ov::Node>& port) {
    auto names = PortNames(port);
    return names.empty() ? std::string() : names.front();
}

std::string ToUpper(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(),
                   [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    return value;
}

std::string Trim(const std::string& value) {
    const auto begin = value.find_first_not_of(" \t\r\n");
    if (begin == std::string::npos)
        return "";
    const auto end = value.find_last_not_of(" \t\r\n");
    return value.substr(begin, end - begin + 1);
}

std::string ResolveDevice() {
    const char* env = std::getenv("COSMO_OPENVINO_DEVICE");
    std::string device = ToUpper(Trim(env ? env : ""));
    if (device.empty())
        return "CPU";

    if (device == "INTEL-CPU")
        return "CPU";
    if (device == "INTEL-GPU")
        return "GPU";
    if (device == "INTEL-NPU")
        return "NPU";

    static const char* kSupportedPrefixes[] = {"CPU", "GPU", "NPU", "AUTO", "MULTI:", "HETERO:"};
    for (const char* prefix : kSupportedPrefixes) {
        if (device.rfind(prefix, 0) == 0)
            return device;
    }

    LOG_WARN("[OpenVinoNetNode] Unsupported COSMO_OPENVINO_DEVICE='{}', falling back to CPU", device);
    return "CPU";
}

std::string DeviceBaseName(const std::string& device) {
    const auto dot = device.find('.');
    const auto colon = device.find(':');
    return device.substr(0, std::min(dot, colon));
}

bool DeviceIsListed(const std::vector<std::string>& available, const std::string& device) {
    if (std::find(available.begin(), available.end(), device) != available.end())
        return true;

    const std::string base = DeviceBaseName(device);
    for (const auto& item : available) {
        if (item == base || item.rfind(base + ".", 0) == 0)
            return true;
    }
    return false;
}

bool IsOutputElementTypeSupported(const ov::element::Type& type) {
    return type == ov::element::f32 || type == ov::element::f16 || type == ov::element::bf16 ||
           type == ov::element::i32 || type == ov::element::i64 || type == ov::element::i8 ||
           type == ov::element::u8;
}

DataType OutputDataType(const ov::element::Type& type) {
    if (type == ov::element::i32)
        return DATA_TYPE_INT32;
    if (type == ov::element::i64)
        return DATA_TYPE_INT64;
    if (type == ov::element::i8)
        return DATA_TYPE_INT8;
    if (type == ov::element::u8)
        return DATA_TYPE_UINT8;
    return DATA_TYPE_FLOAT;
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

uint16_t Float32ToFloat16(float value) {
    uint32_t bits;
    std::memcpy(&bits, &value, sizeof(bits));

    const uint32_t sign = (bits >> 16) & 0x8000;
    int32_t exponent    = static_cast<int32_t>((bits >> 23) & 0xff) - 127 + 15;
    uint32_t mantissa   = bits & 0x007fffff;

    if (exponent <= 0) {
        if (exponent < -10)
            return static_cast<uint16_t>(sign);
        mantissa |= 0x00800000;
        const uint32_t shift = static_cast<uint32_t>(14 - exponent);
        const uint32_t half  = (mantissa + (1u << (shift - 1))) >> shift;
        return static_cast<uint16_t>(sign | half);
    }
    if (exponent >= 0x1f) {
        if ((bits & 0x7fffffff) > 0x7f800000)
            return static_cast<uint16_t>(sign | 0x7c00 | (mantissa >> 13) | (mantissa ? 1 : 0));
        return static_cast<uint16_t>(sign | 0x7c00);
    }

    const uint32_t rounded = (mantissa + 0x00001000) >> 13;
    if (rounded == 0x0400) {
        exponent++;
        if (exponent >= 0x1f)
            return static_cast<uint16_t>(sign | 0x7c00);
        return static_cast<uint16_t>(sign | (static_cast<uint32_t>(exponent) << 10));
    }
    return static_cast<uint16_t>(sign | (static_cast<uint32_t>(exponent) << 10) | rounded);
}

float BFloat16ToFloat32(uint16_t value) {
    const uint32_t bits = static_cast<uint32_t>(value) << 16;
    float result;
    std::memcpy(&result, &bits, sizeof(result));
    return result;
}

uint16_t Float32ToBFloat16(float value) {
    uint32_t bits;
    std::memcpy(&bits, &value, sizeof(bits));
    bits += 0x00008000u;
    return static_cast<uint16_t>(bits >> 16);
}

Status FillInputTensor(ov::Tensor& tensor, const BlobDesc& desc, const void* data) {
    const size_t count = CountElements(desc.dims);
    if (count == 0 || data == nullptr)
        return Status(COSMO_NN_ERR_INVALID_INPUT, "OpenVINO input blob is empty");
    if (tensor.get_size() != count)
        return Status(COSMO_NN_ERR_INVALID_INPUT, "OpenVINO input tensor size mismatch");

    const auto type = tensor.get_element_type();

    if (type == ov::element::f32) {
        auto* dst = tensor.data<float>();
        if (desc.data_type == DATA_TYPE_FLOAT) {
            std::memcpy(dst, data, count * sizeof(float));
        } else if (desc.data_type == DATA_TYPE_HALF) {
            const auto* src = static_cast<const uint16_t*>(data);
            for (size_t i = 0; i < count; i++)
                dst[i] = Float16ToFloat32(src[i]);
        } else if (desc.data_type == DATA_TYPE_BFP16) {
            const auto* src = static_cast<const uint16_t*>(data);
            for (size_t i = 0; i < count; i++)
                dst[i] = BFloat16ToFloat32(src[i]);
        } else {
            return Status(COSMO_NN_ERR_INVALID_INPUT,
                          "OpenVINO f32 input requires a float/half/bfloat16 blob");
        }
        return Status{COSMO_NN_OK};
    }

    if (type == ov::element::f16) {
        if (desc.data_type != DATA_TYPE_FLOAT && desc.data_type != DATA_TYPE_HALF)
            return Status(COSMO_NN_ERR_INVALID_INPUT, "OpenVINO f16 input requires a float/half blob");
        auto* dst = static_cast<uint16_t*>(tensor.data());
        if (desc.data_type == DATA_TYPE_FLOAT) {
            const auto* src = static_cast<const float*>(data);
            for (size_t i = 0; i < count; i++)
                dst[i] = Float32ToFloat16(src[i]);
        } else {
            std::memcpy(dst, data, count * sizeof(uint16_t));
        }
        return Status{COSMO_NN_OK};
    }

    if (type == ov::element::bf16) {
        if (desc.data_type != DATA_TYPE_FLOAT && desc.data_type != DATA_TYPE_BFP16)
            return Status(COSMO_NN_ERR_INVALID_INPUT, "OpenVINO bf16 input requires a float/bfloat16 blob");
        auto* dst = static_cast<uint16_t*>(tensor.data());
        if (desc.data_type == DATA_TYPE_FLOAT) {
            const auto* src = static_cast<const float*>(data);
            for (size_t i = 0; i < count; i++)
                dst[i] = Float32ToBFloat16(src[i]);
        } else {
            std::memcpy(dst, data, count * sizeof(uint16_t));
        }
        return Status{COSMO_NN_OK};
    }

    if (type == ov::element::i32) {
        if (desc.data_type != DATA_TYPE_INT32)
            return Status(COSMO_NN_ERR_INVALID_INPUT, "OpenVINO i32 input requires an int32 blob");
        std::memcpy(tensor.data(), data, count * sizeof(int32_t));
        return Status{COSMO_NN_OK};
    }

    if (type == ov::element::i64) {
        if (desc.data_type != DATA_TYPE_INT64)
            return Status(COSMO_NN_ERR_INVALID_INPUT, "OpenVINO i64 input requires an int64 blob");
        std::memcpy(tensor.data(), data, count * sizeof(int64_t));
        return Status{COSMO_NN_OK};
    }

    if (type == ov::element::u8) {
        if (desc.data_type != DATA_TYPE_UINT8)
            return Status(COSMO_NN_ERR_INVALID_INPUT, "OpenVINO u8 input requires a uint8 blob");
        std::memcpy(tensor.data(), data, count * sizeof(uint8_t));
        return Status{COSMO_NN_OK};
    }

    if (type == ov::element::i8) {
        if (desc.data_type != DATA_TYPE_INT8)
            return Status(COSMO_NN_ERR_INVALID_INPUT, "OpenVINO i8 input requires an int8 blob");
        std::memcpy(tensor.data(), data, count * sizeof(int8_t));
        return Status{COSMO_NN_OK};
    }

    return Status(COSMO_NN_ERR_INVALID_INPUT,
                  "Unsupported OpenVINO input element type: " + type.get_type_name());
}

Status CopyOutputTensor(const ov::Tensor& tensor, const std::shared_ptr<Blob>& top_blob, size_t& capacity) {
    if (!top_blob)
        return Status(COSMO_NN_ERR_INVALID_INPUT, "OpenVINO output blob is null");
    if (!IsOutputElementTypeSupported(tensor.get_element_type()))
        return Status(COSMO_NN_ERR_INVALID_INPUT, "Unsupported OpenVINO output element type: " +
                                                      tensor.get_element_type().get_type_name());

    DimsVector dims;
    if (!ShapeToDims(tensor.get_shape(), dims))
        return Status(COSMO_NN_ERR_INVALID_INPUT, "Invalid OpenVINO output shape");

    const size_t count = tensor.get_size();
    if (count == 0)
        return Status(COSMO_NN_ERR_INVALID_INPUT, "Empty OpenVINO output tensor");

    auto desc         = top_blob->GetBlobDesc();
    desc.dims         = dims;
    desc.data_type    = OutputDataType(tensor.get_element_type());
    top_blob->SetBlobDesc(desc);

    const size_t nbytes = count * static_cast<size_t>(DataTypeUtils::GetBytesSize(desc.data_type));
    auto handle         = top_blob->GetHandle();
    if (!handle.base || nbytes > capacity) {
        void* buffer = std::malloc(nbytes);
        if (!buffer)
            return Status(COSMO_NN_ERR_OUT_OF_MEMORY, "Failed to allocate OpenVINO output blob");

        if (handle.base)
            std::free(handle.base);
        top_blob->ClearHandle();

        BlobHandle new_handle;
        new_handle.base = buffer;
        new_handle.phy  = 0;
        top_blob->SetHandle(new_handle);
        capacity = nbytes;
    }

    void* dst = top_blob->GetHandle().base;
    if (!dst)
        return Status(COSMO_NN_ERR_OUT_OF_MEMORY, "OpenVINO output blob was not allocated");

    const auto type = tensor.get_element_type();
    if (type == ov::element::f32) {
        std::memcpy(dst, tensor.data(), nbytes);
    } else if (type == ov::element::f16) {
        const auto* src = static_cast<const uint16_t*>(tensor.data());
        auto* out       = static_cast<float*>(dst);
        for (size_t i = 0; i < count; i++)
            out[i] = Float16ToFloat32(src[i]);
    } else if (type == ov::element::bf16) {
        const auto* src = static_cast<const uint16_t*>(tensor.data());
        auto* out       = static_cast<float*>(dst);
        for (size_t i = 0; i < count; i++)
            out[i] = BFloat16ToFloat32(src[i]);
    } else {
        std::memcpy(dst, tensor.data(), nbytes);
    }
    return Status{COSMO_NN_OK};
}

}  // namespace

OpenVinoNetNode::OpenVinoNetNode() : NetNode() {
    name = NodeTypeUtils::NodeTypeToStr(NodeType::NODE_NET).append("_0");
}

OpenVinoNetNode::~OpenVinoNetNode() = default;

DeviceType OpenVinoNetNode::GetTopBlobDeviceType() {
    return DeviceType::DEVICE_NAIVE;
}

size_t OpenVinoNetNode::GetBottomCount() {
    return input_names_.empty() ? 1 : input_names_.size();
}

size_t OpenVinoNetNode::GetTopCount() {
    return output_names_.empty() ? 1 : output_names_.size();
}

Status OpenVinoNetNode::LoadWeight(const char* data, size_t size) {
    if (!data || size == 0)
        return Status(COSMO_NN_ERR_NET, "Empty model data");

    device_ = ResolveDevice();
    LOG_INFO("[OpenVinoNetNode] loading ONNX model from memory, device={}, bytes={}", device_, size);

    const auto start = std::chrono::steady_clock::now();
    try {
        const auto available = core_.get_available_devices();
        std::string available_text;
        for (const auto& item : available)
            available_text.append(available_text.empty() ? "" : ",").append(item);
        LOG_INFO("[OpenVinoNetNode] OpenVINO {} available devices: {}",
                 ov::get_openvino_version().buildNumber, available_text);

        const std::string base = DeviceBaseName(device_);
        if (base != "AUTO" && base != "MULTI" && base != "HETERO" &&
            !DeviceIsListed(available, device_)) {
            return Status(COSMO_NN_ERR_DEVICE_NOT_SUPPORT,
                          "OpenVINO device '" + device_ + "' is not available (available: " +
                              available_text + ")");
        }

        ov::frontend::FrontEndManager manager;
        auto frontend = manager.load_by_framework("onnx");
        if (!frontend)
            return Status(COSMO_NN_ERR_LOAD_MODEL, "OpenVINO ONNX frontend is not available");

        MemoryStreamBuf stream_buffer(data, size);
        std::istream stream(&stream_buffer);
        if (!frontend->supported(&stream))
            return Status(COSMO_NN_ERR_LOAD_MODEL,
                          "OpenVINO ONNX frontend did not recognize the model buffer");

        stream.clear();
        stream.seekg(0, std::ios::beg);
        auto input_model = frontend->load(&stream);
        if (!input_model)
            return Status(COSMO_NN_ERR_LOAD_MODEL, "OpenVINO ONNX frontend returned an empty input model");

        model_ = frontend->convert(input_model);
        if (!model_)
            return Status(COSMO_NN_ERR_LOAD_MODEL, "OpenVINO ONNX conversion returned an empty model");

        compiled_model_ = core_.compile_model(model_, device_);

        input_names_.clear();
        output_names_.clear();
        for (const auto& port : compiled_model_.inputs())
            input_names_.push_back(PortName(port));
        for (const auto& port : compiled_model_.outputs())
            output_names_.push_back(PortName(port));

        output_capacity_bytes_.assign(output_names_.size(), 0);
    } catch (const ov::Exception& e) {
        LOG_ERRO("[OpenVinoNetNode] OpenVINO load failed: {}", e.what());
        return Status(COSMO_NN_ERR_LOAD_MODEL, std::string("OpenVINO load failed: ") + e.what());
    } catch (const std::exception& e) {
        LOG_ERRO("[OpenVinoNetNode] model load failed: {}", e.what());
        return Status(COSMO_NN_ERR_LOAD_MODEL, std::string("OpenVINO model load failed: ") + e.what());
    } catch (...) {
        LOG_ERRO("[OpenVinoNetNode] model load failed with an unknown error");
        return Status(COSMO_NN_ERR_LOAD_MODEL, "OpenVINO model load failed with an unknown error");
    }

    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                             std::chrono::steady_clock::now() - start)
                             .count();
    LOG_INFO("[OpenVinoNetNode] model ready on {}, inputs={}, outputs={}, load+compile={} ms", device_,
             input_names_.size(), output_names_.size(), elapsed);
    return Status{COSMO_NN_OK};
}

Status OpenVinoNetNode::InferTopShapes() {
    if (!compiled_model_)
        return Status(COSMO_NN_ERR_NET, "OpenVINO model is not loaded");

    try {
        top_blob_shapes.clear();
        top_blob_data_types.clear();
        output_capacity_bytes_.clear();

        for (const auto& port : compiled_model_.outputs()) {
            const auto partial_shape = port.get_partial_shape();
            if (partial_shape.rank().is_dynamic())
                return Status(COSMO_NN_ERR_NET, "OpenVINO output has a dynamic rank");

            DimsVector dims;
            dims.reserve(partial_shape.size());
            for (size_t i = 0; i < partial_shape.size(); i++) {
                if (partial_shape[i].is_static()) {
                    const auto length = partial_shape[i].get_length();
                    if (length > static_cast<size_t>(INT_MAX))
                        return Status(COSMO_NN_ERR_NET, "OpenVINO output dimension exceeds int range");
                    dims.push_back(static_cast<int>(length));
                } else {
                    dims.push_back(1);
                }
            }

            if (!IsOutputElementTypeSupported(port.get_element_type()))
                return Status(COSMO_NN_ERR_NET, "Unsupported OpenVINO output element type: " +
                                                    port.get_element_type().get_type_name());

            top_blob_shapes.push_back(dims);
            top_blob_data_types.push_back(OutputDataType(port.get_element_type()));
            output_capacity_bytes_.push_back(CountElements(dims) *
                                             static_cast<size_t>(DataTypeUtils::GetBytesSize(OutputDataType(
                                                 port.get_element_type()))));
        }
    } catch (const ov::Exception& e) {
        LOG_ERRO("[OpenVinoNetNode] output shape inference failed: {}", e.what());
        return Status(COSMO_NN_ERR_NET, std::string("OpenVINO output shape inference failed: ") + e.what());
    } catch (const std::exception& e) {
        LOG_ERRO("[OpenVinoNetNode] output shape inference failed: {}", e.what());
        return Status(COSMO_NN_ERR_NET, std::string("OpenVINO output shape inference failed: ") + e.what());
    } catch (...) {
        LOG_ERRO("[OpenVinoNetNode] output shape inference failed with an unknown error");
        return Status(COSMO_NN_ERR_NET, "OpenVINO output shape inference failed with an unknown error");
    }
    return Status{COSMO_NN_OK};
}

Status OpenVinoNetNode::CompileForInputShapes(const std::vector<DimsVector>& shapes) {
    if (!model_)
        return Status(COSMO_NN_ERR_NET, "OpenVINO model is not loaded");
    if (shapes.size() != model_->inputs().size())
        return Status(COSMO_NN_ERR_INVALID_INPUT, "OpenVINO input shape count mismatch");

    try {
        auto reshaped = model_->clone();
        std::map<size_t, ov::PartialShape> partial_shapes;
        for (size_t i = 0; i < shapes.size(); i++) {
            ov::Shape shape;
            if (!DimsToShape(shapes[i], shape))
                return Status(COSMO_NN_ERR_INVALID_INPUT, "Invalid OpenVINO input shape");
            partial_shapes[i] = ov::PartialShape(shape);
        }
        reshaped->reshape(partial_shapes);

        const auto start = std::chrono::steady_clock::now();
        auto compiled = core_.compile_model(reshaped, device_);
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                                 std::chrono::steady_clock::now() - start)
                                 .count();

        model_          = std::move(reshaped);
        compiled_model_ = std::move(compiled);
        output_capacity_bytes_.assign(compiled_model_.outputs().size(), 0);
        LOG_INFO("[OpenVinoNetNode] recompiled model for runtime input shapes on {} in {} ms", device_,
                 elapsed);
        return Status{COSMO_NN_OK};
    } catch (const ov::Exception& e) {
        LOG_ERRO("[OpenVinoNetNode] recompile for input shapes failed: {}", e.what());
        return Status(COSMO_NN_ERR_NET, std::string("OpenVINO recompile failed: ") + e.what());
    } catch (const std::exception& e) {
        LOG_ERRO("[OpenVinoNetNode] recompile for input shapes failed: {}", e.what());
        return Status(COSMO_NN_ERR_NET, std::string("OpenVINO recompile failed: ") + e.what());
    } catch (...) {
        LOG_ERRO("[OpenVinoNetNode] recompile for input shapes failed with an unknown error");
        return Status(COSMO_NN_ERR_NET, "OpenVINO recompile failed with an unknown error");
    }
}

Status OpenVinoNetNode::Forward(std::vector<std::shared_ptr<Blob>>& bottom_blobs,
                                std::vector<std::shared_ptr<Blob>>& top_blobs) {
    if (!compiled_model_ || !model_)
        return Status(COSMO_NN_ERR_NET, "OpenVINO model is not loaded");
    if (bottom_blobs.size() < input_names_.size())
        return Status(COSMO_NN_ERR_INVALID_INPUT, "OpenVINO input blob count mismatch");

    timer.Start();

    try {
        std::map<std::string, std::shared_ptr<Blob>> graph_input_blobs;
        for (size_t i = 0; i < network_input_names.size() && i < bottom_blobs.size(); i++)
            graph_input_blobs[network_input_names[i]] = bottom_blobs[i];

        std::vector<std::shared_ptr<Blob>> input_blobs;
        input_blobs.reserve(input_names_.size());
        for (size_t i = 0; i < input_names_.size(); i++) {
            std::shared_ptr<Blob> blob;
            const auto& port_names = compiled_model_.input(i).get_names();
            for (const auto& name : port_names) {
                auto iter = graph_input_blobs.find(name);
                if (iter != graph_input_blobs.end()) {
                    blob = iter->second;
                    break;
                }
            }
            if (!blob && i < bottom_blobs.size())
                blob = bottom_blobs[i];
            if (!blob)
                return Status(COSMO_NN_ERR_INVALID_INPUT, "Missing OpenVINO input blob");
            input_blobs.push_back(blob);
        }

        std::vector<DimsVector> input_shapes;
        input_shapes.reserve(input_blobs.size());
        for (size_t i = 0; i < input_blobs.size(); i++) {
            const auto desc = input_blobs[i]->GetBlobDesc();
            if (CountElements(desc.dims) == 0)
                return Status(COSMO_NN_ERR_INVALID_INPUT, "OpenVINO input blob has an invalid shape");
            input_shapes.push_back(desc.dims);
        }

        ov::CompiledModel active_model;
        {
            std::lock_guard<std::mutex> lock(compile_mutex_);
            bool needs_recompile = false;
            for (size_t i = 0; i < input_shapes.size(); i++) {
                const auto partial_shape = compiled_model_.input(i).get_partial_shape();
                if (!partial_shape.rank().is_static())
                    continue;
                if (partial_shape.size() != input_shapes[i].size())
                    return Status(COSMO_NN_ERR_INVALID_INPUT, "OpenVINO input rank mismatch");
                for (size_t d = 0; d < input_shapes[i].size(); d++) {
                    if (partial_shape[d].is_static() &&
                        partial_shape[d].get_length() != static_cast<size_t>(input_shapes[i][d])) {
                        needs_recompile = true;
                        break;
                    }
                }
                if (needs_recompile)
                    break;
            }

            if (needs_recompile) {
                auto status = CompileForInputShapes(input_shapes);
                if (status != COSMO_NN_OK)
                    return status;
            }
            active_model = compiled_model_;
        }

        auto request = active_model.create_infer_request();

        std::vector<ov::Tensor> input_tensors;
        input_tensors.reserve(input_blobs.size());
        for (size_t i = 0; i < input_blobs.size(); i++) {
            const auto port = active_model.input(i);
            const auto desc = input_blobs[i]->GetBlobDesc();

            ov::Shape shape;
            if (!DimsToShape(desc.dims, shape))
                return Status(COSMO_NN_ERR_INVALID_INPUT, "Invalid OpenVINO input shape");

            auto element_type = port.get_element_type();
            if (element_type == ov::element::dynamic)
                element_type = ov::element::f32;

            ov::Tensor tensor(element_type, shape);
            auto status = FillInputTensor(tensor, desc, input_blobs[i]->GetHandle().base);
            if (status != COSMO_NN_OK)
                return status;

            request.set_tensor(port, tensor);
            input_tensors.push_back(std::move(tensor));
        }

        request.infer();

        std::map<std::string, std::shared_ptr<Blob>> graph_output_blobs;
        for (size_t i = 0; i < network_output_names.size() && i < top_blobs.size(); i++)
            graph_output_blobs[network_output_names[i]] = top_blobs[i];

        if (output_capacity_bytes_.size() < active_model.outputs().size())
            output_capacity_bytes_.resize(active_model.outputs().size(), 0);

        for (size_t i = 0; i < active_model.outputs().size(); i++) {
            std::shared_ptr<Blob> top_blob;
            const auto port        = active_model.output(i);
            const auto& port_names = port.get_names();
            for (const auto& name : port_names) {
                auto iter = graph_output_blobs.find(name);
                if (iter != graph_output_blobs.end()) {
                    top_blob = iter->second;
                    break;
                }
            }
            if (!top_blob && i < top_blobs.size())
                top_blob = top_blobs[i];
            if (!top_blob)
                continue;

            auto status = CopyOutputTensor(request.get_output_tensor(i), top_blob, output_capacity_bytes_[i]);
            if (status != COSMO_NN_OK)
                return status;
        }
    } catch (const ov::Exception& e) {
        LOG_ERRO("[OpenVinoNetNode] inference failed: {}", e.what());
        return Status(COSMO_NN_ERR_NET, std::string("OpenVINO inference failed: ") + e.what());
    } catch (const std::exception& e) {
        LOG_ERRO("[OpenVinoNetNode] inference failed: {}", e.what());
        return Status(COSMO_NN_ERR_NET, std::string("OpenVINO inference failed: ") + e.what());
    } catch (...) {
        LOG_ERRO("[OpenVinoNetNode] inference failed with an unknown error");
        return Status(COSMO_NN_ERR_NET, "OpenVINO inference failed with an unknown error");
    }

    timer.Stop();
    LOG_DEBUG("[OpenVinoNetNode] inference done on {} in {} us", device_, timer.GetTime());
    return Status{COSMO_NN_OK};
}

}  // namespace cosmo::nn

#endif  // COSMO_NN_USE_OPENVINO_BACKEND
