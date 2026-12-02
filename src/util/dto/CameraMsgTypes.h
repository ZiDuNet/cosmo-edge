// Camera types — MsgCameraAttr, MsgCameraInfo, ChannelStatus, MsgBaseCameraTask.
// Modular DTO header.

#pragma once

#include "util/MsgBaseTypes.h"

namespace cosmo {

struct MsgBaseCameraTask {
    util::String<1, 36> cameraId;
    std::string algorithmCode;  // TaskTypeSize
};

void to_json(nlohmann::json& j, const MsgBaseCameraTask& v);
void from_json(const nlohmann::json& j, MsgBaseCameraTask& v);

enum class ChannelStatus {
    ChannelStatusAll = -1  // Used for query-all filter
    ,
    ChannelStatusOffline             = 0,
    ChannelStatusOnline              = 1,
    ChannelStatusUnauthorized        = 2,
    ChannelStatusResolusionUnSupport = 3
};

struct MsgCameraAttr {
    int width{0};
    int height{0};
    std::string codec;
    float fps{0.0};
    ChannelStatus channelStatus{ChannelStatus::ChannelStatusOffline};  // 0: offline, 1: online, 2: auth error
    int dataStatus{0};         // service::camera::AlgDemuxStatus status
    std::string statusReason;  // Stable diagnostic code; never contains source URLs or credentials.
    // Actual decoder backend reported by the channel runtime (for example
    // "ffmpeg-nvdec", "ffmpeg-vaapi", "ffmpeg-software", "rockchip-mpp",
    // "sophon-vpu"). Empty until a decoder has been opened.
    std::string decoderBackend;
    uint64_t reconnectCount{0};  // Reconnect attempts since the channel started.
    int64_t lastFrameTimeMs{0};  // Epoch milliseconds of the last retrieved packet.
    // Per-channel motion admission runtime snapshot. Configuration lives on
    // MsgCameraInfo; these fields are read-only diagnostics for the channel.
    std::string motionGateState;
    double motionGateScore{0.0};
    uint64_t motionGateSkippedFrames{0};
    // Runtime-only guard. It is intentionally not serialized into the public
    // camera DTO because it only coordinates the demuxer and task monitor.
    bool repeatPending{false};
    friend void to_json(nlohmann::json& j, const MsgCameraAttr& v);
    friend void from_json(const nlohmann::json& j, MsgCameraAttr& v);
};

struct MsgCameraTask {
    std::string taskId;
    std::string algorithmId;
    std::string algorithmName;
    int enable{0};
    std::string scheduleId;  // Schedule template ID
    std::string scheduleName;
    int status{0};  // CameraTaskStatus 1: running, 0: stopped, -1: paused, 2: error
    bool ready{false};
};

void to_json(nlohmann::json& j, const MsgCameraTask& v);
void from_json(const nlohmann::json& j, MsgCameraTask& v);

// Persisted camera group. Groups form a tree through parentId; sortOrder is
// scoped to siblings. channelGroup remains on MsgCameraInfo as a denormalized
// display name for older clients and exports.
struct CameraGroup {
    std::string id;
    std::string parentId;
    std::string name;
    int sortOrder{0};
    int64_t createdAt{0};
    int64_t updatedAt{0};

    friend void to_json(nlohmann::json& j, const CameraGroup& v);
    friend void from_json(const nlohmann::json& j, CameraGroup& v);
};

// Group list row with direct-member counts.
struct CameraGroupNode : CameraGroup {
    int total{0};
    int online{0};
    int offline{0};
};

void to_json(nlohmann::json& j, const CameraGroupNode& v);
void from_json(const nlohmann::json& j, CameraGroupNode& v);

// Counts for cameras that do not belong to any group.
struct CameraGroupUnassignedCounts {
    int total{0};
    int online{0};
    int offline{0};

    friend void to_json(nlohmann::json& j, const CameraGroupUnassignedCounts& v);
    friend void from_json(const nlohmann::json& j, CameraGroupUnassignedCounts& v);
};

enum class MsgCameraType {
    MsgCameraTypeLive = 0  // Live stream
    ,
    MsgCameraTypeVod  // Video on demand
    ,
    MsgCameraTypeOnvif  // Onvif
    ,
    MsgCameraTypeLocalVideo  // Local video file
    ,
    MsgCameraTypeUsb = 6  // USB camera (MJPEG), consistent with old b7a2dcc3
    ,
    MsgCameraTypeGb28181 = 7  // GB/T 28181 device, media is bridged through local SRS
    ,
    MsgCameraTypeGuangtie = 8  // Guangtie platform camera with short-lived preview URL
    ,
    MsgCameraTypeMax  //
};

struct MsgCameraInfo : public MsgCameraAttr {
    std::string videoChannelId;
    std::string channelCode;
    std::string channelName;

    std::string channelPic;  // Channel snapshot image
    std::string url;
    // Per-channel decoder selection: auto/software/nvdec/vaapi/mpp/vpu.
    std::string decoder{"auto"};
    // Per-channel inference admission. Motion skips frames without meaningful
    // scene movement; heartbeat also forces a low-frequency inference pass;
    // always disables skipping for static-presence tasks.
    bool motionGateEnabled{false};
    std::string motionGateMode{"heartbeat"};
    int motionGateSensitivity{60};
    double motionGateMinAreaPercent{0.15};
    int motionGateHeartbeatSec{15};
    int motionGateSampleInterval{3};
    // Runtime-only: true when the incoming JSON explicitly carried "decoder".
    // Update preserves the stored selection when an older client omits it.
    bool decoderSpecified{false};
    // Runtime-only: true when the incoming JSON explicitly carried motion-gate
    // configuration. Older clients therefore cannot reset it on a rename.
    bool motionGateSpecified{false};
    // Runtime-only: true when the incoming JSON explicitly carried "groupId".
    // Lets Update distinguish "leave membership unchanged" from "unassign".
    bool groupSpecified{false};

    MsgCameraType channelType{MsgCameraType::MsgCameraTypeLive};

    // Optional source metadata. Guangtie cameras use these fields to keep the
    // platform identity stable while the short-lived preview URL is renewed.
    std::string channelGroup;
    std::string groupId;
    std::string guangtieIndexCode;
    std::string guangtieRegionIndexCode;
    std::string guangtieRegionName;
    std::string guangtieProtocol;
    std::string guangtieStatusName;
    int guangtieStreamType{1};
    int64_t guangtieTokenExpireAt{0};
    int64_t guangtieLastRefreshAt{0};
    bool guangtieGuardEnabled{false};

    std::vector<MsgCameraTask> taskList;
};

void to_json(nlohmann::json& j, const MsgCameraInfo& v);
void from_json(const nlohmann::json& j, MsgCameraInfo& v);

}  // namespace cosmo
