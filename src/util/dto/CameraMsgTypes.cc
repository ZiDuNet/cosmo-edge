// CameraMsgTypes — Camera types — MsgCameraAttr, MsgCameraInfo, ChannelStatus, MsgBaseCameraTask.

#include "CameraMsgTypes.h"

#include <nlohmann/json.hpp>

#include "util/JsonFieldOpt.h"
#include "util/LimitedTypeJson.h"

// Auto-generated JSON serialization
namespace cosmo {
void to_json(nlohmann::json& j, const MsgBaseCameraTask& v) {
    j["cameraId"]      = v.cameraId;
    j["algorithmCode"] = v.algorithmCode;
}

void from_json(const nlohmann::json& j, MsgBaseCameraTask& v) {
    j.at("cameraId").get_to(v.cameraId);
    j.at("algorithmCode").get_to(v.algorithmCode);
}

void to_json(nlohmann::json& j, const MsgCameraTask& v) {
    j["taskId"]        = v.taskId;
    j["algorithmId"]   = v.algorithmId;
    j["algorithmName"] = v.algorithmName;
    j["scheduleId"]    = v.scheduleId;
    j["scheduleName"]  = v.scheduleName;
    j["status"]        = v.status;
    j["ready"]         = v.ready;
    j["enableStatus"]  = v.enable;
}

void from_json(const nlohmann::json& j, MsgCameraTask& v) {
    JSON_OPT(j, v, taskId);
    JSON_OPT(j, v, algorithmId);
    JSON_OPT(j, v, algorithmName);
    JSON_OPT(j, v, scheduleId);
    JSON_OPT(j, v, scheduleName);
    JSON_OPT(j, v, status);
    JSON_OPT(j, v, ready);
    JSON_OPT_KEY(j, v, "enableStatus", enable);
}

void to_json(nlohmann::json& j, const CameraGroup& v) {
    j["id"]        = v.id;
    j["parentId"]  = v.parentId;
    j["name"]      = v.name;
    j["sortOrder"] = v.sortOrder;
    j["createdAt"] = v.createdAt;
    j["updatedAt"] = v.updatedAt;
}

void from_json(const nlohmann::json& j, CameraGroup& v) {
    JSON_OPT(j, v, id);
    JSON_OPT(j, v, parentId);
    JSON_OPT(j, v, name);
    JSON_OPT(j, v, sortOrder);
    JSON_OPT(j, v, createdAt);
    JSON_OPT(j, v, updatedAt);
}

void to_json(nlohmann::json& j, const CameraGroupNode& v) {
    to_json(j, static_cast<const CameraGroup&>(v));
    j["total"]   = v.total;
    j["online"]  = v.online;
    j["offline"] = v.offline;
}

void from_json(const nlohmann::json& j, CameraGroupNode& v) {
    from_json(j, static_cast<CameraGroup&>(v));
    JSON_OPT(j, v, total);
    JSON_OPT(j, v, online);
    JSON_OPT(j, v, offline);
}

void to_json(nlohmann::json& j, const CameraGroupUnassignedCounts& v) {
    j["total"]   = v.total;
    j["online"]  = v.online;
    j["offline"] = v.offline;
}

void from_json(const nlohmann::json& j, CameraGroupUnassignedCounts& v) {
    JSON_OPT(j, v, total);
    JSON_OPT(j, v, online);
    JSON_OPT(j, v, offline);
}

void to_json(nlohmann::json& j, const MsgCameraInfo& v) {
    to_json(j, static_cast<const MsgCameraAttr&>(v));
    j["videoChannelId"] = v.videoChannelId;
    j["channelCode"]    = v.channelCode;
    j["channelType"]    = v.channelType;
    j["url"]            = v.url;
    j["decoder"]        = v.decoder;
    j["motionGateEnabled"]       = v.motionGateEnabled;
    j["motionGateMode"]          = v.motionGateMode;
    j["motionGateSensitivity"]   = v.motionGateSensitivity;
    j["motionGateMinAreaPercent"] = v.motionGateMinAreaPercent;
    j["motionGateHeartbeatSec"]  = v.motionGateHeartbeatSec;
    j["motionGateSampleInterval"] = v.motionGateSampleInterval;
    j["channelName"]    = v.channelName;
    j["channelPic"]     = v.channelPic;
    j["taskList"]       = v.taskList;
    j["channelGroup"]            = v.channelGroup;
    j["groupId"]                 = v.groupId;
    j["guangtieIndexCode"]       = v.guangtieIndexCode;
    j["guangtieRegionIndexCode"] = v.guangtieRegionIndexCode;
    j["guangtieRegionName"]      = v.guangtieRegionName;
    j["guangtieProtocol"]        = v.guangtieProtocol;
    j["guangtieStatusName"]      = v.guangtieStatusName;
    j["guangtieStreamType"]      = v.guangtieStreamType;
    j["guangtieTokenExpireAt"]   = v.guangtieTokenExpireAt;
    j["guangtieLastRefreshAt"]   = v.guangtieLastRefreshAt;
    j["guangtieGuardEnabled"]    = v.guangtieGuardEnabled;
}

void from_json(const nlohmann::json& j, MsgCameraInfo& v) {
    from_json(j, static_cast<MsgCameraAttr&>(v));
    JSON_OPT(j, v, videoChannelId);
    JSON_OPT(j, v, channelCode);
    JSON_OPT(j, v, channelType);
    JSON_OPT(j, v, url);
    JSON_OPT(j, v, decoder);
    v.decoderSpecified = j.contains("decoder") && !j["decoder"].is_null();
    JSON_OPT(j, v, motionGateEnabled);
    JSON_OPT(j, v, motionGateMode);
    JSON_OPT(j, v, motionGateSensitivity);
    JSON_OPT(j, v, motionGateMinAreaPercent);
    JSON_OPT(j, v, motionGateHeartbeatSec);
    JSON_OPT(j, v, motionGateSampleInterval);
    v.motionGateSpecified =
        j.contains("motionGateEnabled") || j.contains("motionGateMode") ||
        j.contains("motionGateSensitivity") || j.contains("motionGateMinAreaPercent") ||
        j.contains("motionGateHeartbeatSec") || j.contains("motionGateSampleInterval");
    JSON_OPT(j, v, channelName);
    JSON_OPT(j, v, channelPic);
    JSON_OPT(j, v, taskList);
    JSON_OPT(j, v, channelGroup);
    JSON_OPT(j, v, groupId);
    v.groupSpecified = j.contains("groupId") && !j["groupId"].is_null();
    JSON_OPT(j, v, guangtieIndexCode);
    JSON_OPT(j, v, guangtieRegionIndexCode);
    JSON_OPT(j, v, guangtieRegionName);
    JSON_OPT(j, v, guangtieProtocol);
    JSON_OPT(j, v, guangtieStatusName);
    JSON_OPT(j, v, guangtieStreamType);
    JSON_OPT(j, v, guangtieTokenExpireAt);
    JSON_OPT(j, v, guangtieLastRefreshAt);
    JSON_OPT(j, v, guangtieGuardEnabled);
}

void from_json(const nlohmann::json& j, MsgCameraAttr& v) {
    JSON_OPT(j, v, width);
    JSON_OPT(j, v, height);
    JSON_OPT(j, v, codec);
    JSON_OPT(j, v, fps);
    JSON_OPT(j, v, channelStatus);
    JSON_OPT(j, v, statusReason);
    JSON_OPT(j, v, reconnectCount);
    JSON_OPT(j, v, lastFrameTimeMs);
    JSON_OPT(j, v, motionGateState);
    JSON_OPT(j, v, motionGateScore);
    JSON_OPT(j, v, motionGateSkippedFrames);
}

void to_json(nlohmann::json& j, const MsgCameraAttr& v) {
    j["width"]         = v.width;
    j["height"]        = v.height;
    j["codec"]         = v.codec;
    j["fps"]           = v.fps;
    j["channelStatus"] = v.channelStatus;
    j["statusReason"]  = v.statusReason;
    j["decoderBackend"]  = v.decoderBackend;
    j["reconnectCount"]  = v.reconnectCount;
    j["lastFrameTimeMs"] = v.lastFrameTimeMs;
    j["motionGateState"]         = v.motionGateState;
    j["motionGateScore"]         = v.motionGateScore;
    j["motionGateSkippedFrames"] = v.motionGateSkippedFrames;
}

}  // namespace cosmo
