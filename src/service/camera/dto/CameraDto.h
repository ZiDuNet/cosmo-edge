// Camera DTO definitions (extracted from MessageCameraHandler.h)

#pragma once

#include "util/dto/CameraMsgTypes.h"
#include "util/dto/CameraRuntimeTypes.h"
#include "util/dto/EventMsgTypes.h"
#include "util/dto/ServerMsgTypes.h"

namespace cosmo::camera {
struct MsgUsbCameraDevice {
    int usbDeviceIndex{0};
    std::string devicePath;
    friend void to_json(nlohmann::json& j, const MsgUsbCameraDevice& v);
    friend void from_json(const nlohmann::json& j, MsgUsbCameraDevice& v);
};

struct MsgAddRecv : public MsgRecvHead, public MsgCameraInfo {};

void to_json(nlohmann::json& j, const MsgAddRecv& v);
void from_json(const nlohmann::json& j, MsgAddRecv& v);

// Add camera response.
struct MsgAddSend : public MsgSendHead {
    struct ResData {
        std::string id;
        friend void to_json(nlohmann::json& j, const ResData& v);
        friend void from_json(const nlohmann::json& j, ResData& v);
    } resData;
};

void to_json(nlohmann::json& j, const MsgAddSend& v);
void from_json(const nlohmann::json& j, MsgAddSend& v);

struct MsgAddVideoRecv : public MsgRecvHead {
    std::string contentLength;
    std::string fileName;
    std::string filePath;
    std::string uploadId;
    std::string channelCode;
    std::string channelName;
    std::string decoder{"auto"};
    bool channelCodeConflict{false};
};

void to_json(nlohmann::json& j, const MsgAddVideoRecv& v);
void from_json(const nlohmann::json& j, MsgAddVideoRecv& v);

// Add video camera response.
struct MsgAddVideoSend : public MsgSendHead {
    struct ResData {
        std::string id;
        friend void to_json(nlohmann::json& j, const ResData& v);
        friend void from_json(const nlohmann::json& j, ResData& v);
    } resData;
};

void to_json(nlohmann::json& j, const MsgAddVideoSend& v);
void from_json(const nlohmann::json& j, MsgAddVideoSend& v);

struct MsgUpdateRecv : public MsgRecvHead, public MsgCameraInfo {};

void to_json(nlohmann::json& j, const MsgUpdateRecv& v);
void from_json(const nlohmann::json& j, MsgUpdateRecv& v);

// Update camera response.
struct MsgUpdateSend : public MsgSendHead {};

struct MsgPageRecv : public MsgRecvHead, public MsgConditionPage {
    std::string channelName;
    std::string channelGroup;
    std::string groupId;
    ChannelStatus channelStatus{ChannelStatus::ChannelStatusAll};
};

void to_json(nlohmann::json& j, const MsgPageRecv& v);
void from_json(const nlohmann::json& j, MsgPageRecv& v);

// Paginated camera query response.
struct MsgPageSend : public MsgSendHead {
    struct ResData {
        size_t total{0};
        std::vector<MsgCameraInfo> rows;
        friend void to_json(nlohmann::json& j, const ResData& v);
        friend void from_json(const nlohmann::json& j, ResData& v);
    } resData;
};

void to_json(nlohmann::json& j, const MsgPageSend& v);
void from_json(const nlohmann::json& j, MsgPageSend& v);

// ---- Aggregated per-camera runtime status ----

struct MsgRuntimeStatusRecv : public MsgRecvHead {
    std::string videoChannelId;
};

void to_json(nlohmann::json& j, const MsgRuntimeStatusRecv& v);
void from_json(const nlohmann::json& j, MsgRuntimeStatusRecv& v);

struct MsgRuntimeStatusSend : public MsgSendHead {
    struct ResData {
        CameraRuntimeStatus status;

        friend void to_json(nlohmann::json& j, const ResData& v);
        friend void from_json(const nlohmann::json& j, ResData& v);
    } resData;
};

void to_json(nlohmann::json& j, const MsgRuntimeStatusSend& v);
void from_json(const nlohmann::json& j, MsgRuntimeStatusSend& v);

struct MsgRuntimeStatusPageRecv : public MsgPageRecv {};

void to_json(nlohmann::json& j, const MsgRuntimeStatusPageRecv& v);
void from_json(const nlohmann::json& j, MsgRuntimeStatusPageRecv& v);

struct MsgRuntimeStatusPageSend : public MsgSendHead {
    struct ResData {
        size_t total{0};
        int64_t sampledAtMs{0};
        std::vector<CameraRuntimeStatus> rows;

        friend void to_json(nlohmann::json& j, const ResData& v);
        friend void from_json(const nlohmann::json& j, ResData& v);
    } resData;
};

void to_json(nlohmann::json& j, const MsgRuntimeStatusPageSend& v);
void from_json(const nlohmann::json& j, MsgRuntimeStatusPageSend& v);

struct MsgSelfCheckRecv : public MsgRecvHead {
    std::string videoChannelId;
    std::string algorithmCode;
    int timeoutMs{8000};
};

void to_json(nlohmann::json& j, const MsgSelfCheckRecv& v);
void from_json(const nlohmann::json& j, MsgSelfCheckRecv& v);

struct MsgSelfCheckSend : public MsgSendHead {
    struct ResData {
        CameraSelfCheckReport report;

        friend void to_json(nlohmann::json& j, const ResData& v);
        friend void from_json(const nlohmann::json& j, ResData& v);
    } resData;
};

void to_json(nlohmann::json& j, const MsgSelfCheckSend& v);
void from_json(const nlohmann::json& j, MsgSelfCheckSend& v);

struct MsgDeleteRecv : public MsgRecvHead {
    std::string videoChannelId;
};

void to_json(nlohmann::json& j, const MsgDeleteRecv& v);
void from_json(const nlohmann::json& j, MsgDeleteRecv& v);

// Delete camera response.
struct MsgDeleteSend : public MsgSendHead {};

struct MsgBatchDeleteRecv : public MsgRecvHead {
    std::vector<std::string> videoChannelIds;
};

void to_json(nlohmann::json& j, const MsgBatchDeleteRecv& v);
void from_json(const nlohmann::json& j, MsgBatchDeleteRecv& v);

// Batch delete camera response.
struct MsgBatchDeleteSend : public MsgSendHead {
    struct ResData {
        std::vector<MsgResultInfo> failedList;
        friend void to_json(nlohmann::json& j, const ResData& v);
        friend void from_json(const nlohmann::json& j, ResData& v);
    } resData;
};

void to_json(nlohmann::json& j, const MsgBatchDeleteSend& v);
void from_json(const nlohmann::json& j, MsgBatchDeleteSend& v);

struct MsgGetPictureRecv : public MsgRecvHead {
    std::string videoChannelId;
};

void to_json(nlohmann::json& j, const MsgGetPictureRecv& v);
void from_json(const nlohmann::json& j, MsgGetPictureRecv& v);

// Get picture response.
struct MsgGetPictureSend : public MsgSendHead {
    struct ResData {
        std::string url;
        friend void to_json(nlohmann::json& j, const ResData& v);
        friend void from_json(const nlohmann::json& j, ResData& v);
    } resData;
};

void to_json(nlohmann::json& j, const MsgGetPictureSend& v);
void from_json(const nlohmann::json& j, MsgGetPictureSend& v);

struct MsgQueryUsbCameraListRecv : public MsgRecvHead {};

struct MsgQueryUsbCameraListSend : public MsgSendHead {
    struct ResData {
        std::vector<MsgUsbCameraDevice> rows;
        friend void to_json(nlohmann::json& j, const ResData& v);
        friend void from_json(const nlohmann::json& j, ResData& v);
    } resData;
};

void to_json(nlohmann::json& j, const MsgQueryUsbCameraListSend& v);
void from_json(const nlohmann::json& j, MsgQueryUsbCameraListSend& v);

// ---- Guangtie platform catalog and batch import ----

struct MsgGuangtieRegionItem {
    std::string indexCode;
    std::string name;
    std::string parentIndexCode;
    std::vector<MsgGuangtieRegionItem> children;
};

void to_json(nlohmann::json& j, const MsgGuangtieRegionItem& v);
void from_json(const nlohmann::json& j, MsgGuangtieRegionItem& v);

struct MsgGuangtieRegionsRecv : public MsgRecvHead {};

void to_json(nlohmann::json& j, const MsgGuangtieRegionsRecv& v);
void from_json(const nlohmann::json& j, MsgGuangtieRegionsRecv& v);

struct MsgGuangtieRegionsSend : public MsgSendHead {
    struct ResData {
        std::vector<MsgGuangtieRegionItem> regions;
        friend void to_json(nlohmann::json& j, const ResData& v);
        friend void from_json(const nlohmann::json& j, ResData& v);
    } resData;
};

void to_json(nlohmann::json& j, const MsgGuangtieRegionsSend& v);
void from_json(const nlohmann::json& j, MsgGuangtieRegionsSend& v);

struct MsgGuangtieCameraItem {
    std::string indexCode;
    std::string name;
    std::string regionIndexCode;
    std::string regionName;
    int status{0};
    std::string statusName;
    bool online{false};
    std::string installLocation;
    std::string treatyType;
    bool added{false};
};

void to_json(nlohmann::json& j, const MsgGuangtieCameraItem& v);
void from_json(const nlohmann::json& j, MsgGuangtieCameraItem& v);

struct MsgGuangtieCamerasRecv : public MsgRecvHead {
    std::string regionIndexCode;
};

void to_json(nlohmann::json& j, const MsgGuangtieCamerasRecv& v);
void from_json(const nlohmann::json& j, MsgGuangtieCamerasRecv& v);

struct MsgGuangtieCamerasSend : public MsgSendHead {
    struct ResData {
        size_t total{0};
        std::vector<MsgGuangtieCameraItem> list;
        friend void to_json(nlohmann::json& j, const ResData& v);
        friend void from_json(const nlohmann::json& j, ResData& v);
    } resData;
};

void to_json(nlohmann::json& j, const MsgGuangtieCamerasSend& v);
void from_json(const nlohmann::json& j, MsgGuangtieCamerasSend& v);

struct MsgGuangtieAddedItem {
    std::string indexCode;
    std::string name;
    std::string regionName;
    std::string videoChannelId;
    bool streamReady{false};
};

void to_json(nlohmann::json& j, const MsgGuangtieAddedItem& v);
void from_json(const nlohmann::json& j, MsgGuangtieAddedItem& v);

struct MsgGuangtieFailedItem {
    std::string indexCode;
    std::string reason;
};

void to_json(nlohmann::json& j, const MsgGuangtieFailedItem& v);
void from_json(const nlohmann::json& j, MsgGuangtieFailedItem& v);

struct MsgGuangtieImportRecv : public MsgRecvHead {
    std::vector<std::string> indexCodes;
};

void to_json(nlohmann::json& j, const MsgGuangtieImportRecv& v);
void from_json(const nlohmann::json& j, MsgGuangtieImportRecv& v);

struct MsgGuangtieImportSend : public MsgSendHead {
    struct ResData {
        std::vector<MsgGuangtieAddedItem> added;
        std::vector<MsgGuangtieFailedItem> failed;
        friend void to_json(nlohmann::json& j, const ResData& v);
        friend void from_json(const nlohmann::json& j, ResData& v);
    } resData;
};

void to_json(nlohmann::json& j, const MsgGuangtieImportSend& v);
void from_json(const nlohmann::json& j, MsgGuangtieImportSend& v);
}  // namespace cosmo::camera
