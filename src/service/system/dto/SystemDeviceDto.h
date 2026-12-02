#pragma once

#include <system_error>

#include "service/system/dto/SystemMsgTypes.h"
#include "util/dto/ServerMsgTypes.h"

namespace cosmo::System {

struct MsgQueryDeviceInfoRecv : public MsgRecvHead {};

struct MsgQueryDeviceInfoSend : public MsgSendHead {
    struct ResData {
        std::vector<DeviceInfo> devInfoList;
        friend void to_json(nlohmann::json& j, const ResData& v);
        friend void from_json(const nlohmann::json& j, ResData& v);
    } resData;
};

void to_json(nlohmann::json& j, const MsgQueryDeviceInfoSend& v);
void from_json(const nlohmann::json& j, MsgQueryDeviceInfoSend& v);

struct MsgQueryHardwareResourceRecv : public MsgRecvHead {};

struct MsgQueryHardwareResourceSend : public MsgSendHead {
    struct Item {
        std::string key;
        std::string name;
        int usedPercent{0};
        std::string usedSize;
        std::string unusedSize;
        int available{0};
        std::string memoryDomain;
        friend void to_json(nlohmann::json& j, const Item& v);
        friend void from_json(const nlohmann::json& j, Item& v);
    };

    struct ResData {
        std::string customScore;
        std::vector<Item> itemList;
        MsgGpuInfo accelerator;
        friend void to_json(nlohmann::json& j, const ResData& v);
        friend void from_json(const nlohmann::json& j, ResData& v);
    } resData;
};

void to_json(nlohmann::json& j, const MsgQueryHardwareResourceSend& v);
void from_json(const nlohmann::json& j, MsgQueryHardwareResourceSend& v);

// Lightweight process-wide counters for the global status bar. Counters are
// monotonic; the client derives rates from consecutive samples.
struct MsgQueryRuntimeMetricsRecv : public MsgRecvHead {};

struct MsgQueryRuntimeMetricsSend : public MsgSendHead {
    struct ResData {
        int64_t sampledAtMs{0};
        uint64_t networkRxBytes{0};
        uint64_t networkTxBytes{0};
        uint64_t decodedFrames{0};
        uint64_t inferenceFrames{0};
        uint64_t processedFrames{0};
        uint64_t activePreviewStreams{0};
        friend void to_json(nlohmann::json& j, const ResData& v);
        friend void from_json(const nlohmann::json& j, ResData& v);
    } resData;
};

void to_json(nlohmann::json& j, const MsgQueryRuntimeMetricsSend& v);
void from_json(const nlohmann::json& j, MsgQueryRuntimeMetricsSend& v);

// Query device info status request
struct MsgQueryDeviceStatusRecv : MsgRecvHead {};

// Query device info status response
struct MsgQueryDeviceStatusSend : public MsgSendHead {
    struct ResData {
        // Linux boot identity lets upgrade clients distinguish the old process
        // from a service that returned after the requested reboot.
        std::string bootId;
        std::string softwareVersion;
        friend void to_json(nlohmann::json& j, const ResData& v);
        friend void from_json(const nlohmann::json& j, ResData& v);
    } resData;
};

void to_json(nlohmann::json& j, const MsgQueryDeviceStatusSend& v);
void from_json(const nlohmann::json& j, MsgQueryDeviceStatusSend& v);

}  // namespace cosmo::System
