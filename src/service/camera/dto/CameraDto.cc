// CameraDto — Camera DTO definitions (extracted from MessageCameraHandler.h)

#include "service/camera/dto/CameraDto.h"

#include <nlohmann/json.hpp>

#include "util/JsonFieldOpt.h"
#include "util/LimitedTypeJson.h"

// Auto-generated JSON serialization
namespace cosmo::camera {
void to_json(nlohmann::json& j, const MsgAddRecv& v) {
    to_json(j, static_cast<const MsgRecvHead&>(v));
    to_json(j, static_cast<const MsgCameraInfo&>(v));
}

void from_json(const nlohmann::json& j, MsgAddRecv& v) {
    from_json(j, static_cast<MsgRecvHead&>(v));
    from_json(j, static_cast<MsgCameraInfo&>(v));
}

void to_json(nlohmann::json& j, const MsgAddSend& v) {
    to_json(j, static_cast<const MsgSendHead&>(v));
    j["resData"] = v.resData;
}

void from_json(const nlohmann::json& j, MsgAddSend& v) {
    from_json(j, static_cast<MsgSendHead&>(v));
    JSON_OPT(j, v, resData);
}

void to_json(nlohmann::json& j, const MsgAddVideoRecv& v) {
    to_json(j, static_cast<const MsgRecvHead&>(v));
    j["contentLength"] = v.contentLength;
    j["fileName"]      = v.fileName;
    j["filePath"]      = v.filePath;
    j["uploadId"]      = v.uploadId;
    j["channelCode"]   = v.channelCode;
    j["channelName"]   = v.channelName;
    j["decoder"]       = v.decoder;
}

void from_json(const nlohmann::json& j, MsgAddVideoRecv& v) {
    from_json(j, static_cast<MsgRecvHead&>(v));
    JSON_OPT(j, v, contentLength);
    JSON_OPT(j, v, fileName);
    JSON_OPT(j, v, filePath);
    JSON_OPT(j, v, uploadId);
    JSON_OPT(j, v, channelCode);
    JSON_OPT(j, v, channelName);
    JSON_OPT(j, v, decoder);
    if (j.contains("externalChannelNo") && !j["externalChannelNo"].is_null()) {
        const auto external_channel_no = j["externalChannelNo"].get<std::string>();
        if (!v.channelCode.empty() && v.channelCode != external_channel_no) {
            v.channelCodeConflict = true;
        } else {
            v.channelCode = external_channel_no;
        }
    }
}

void to_json(nlohmann::json& j, const MsgAddVideoSend& v) {
    to_json(j, static_cast<const MsgSendHead&>(v));
    j["resData"] = v.resData;
}

void from_json(const nlohmann::json& j, MsgAddVideoSend& v) {
    from_json(j, static_cast<MsgSendHead&>(v));
    JSON_OPT(j, v, resData);
}

void to_json(nlohmann::json& j, const MsgUpdateRecv& v) {
    to_json(j, static_cast<const MsgRecvHead&>(v));
    to_json(j, static_cast<const MsgCameraInfo&>(v));
}

void from_json(const nlohmann::json& j, MsgUpdateRecv& v) {
    from_json(j, static_cast<MsgRecvHead&>(v));
    from_json(j, static_cast<MsgCameraInfo&>(v));
}

void to_json(nlohmann::json& j, const MsgPageRecv& v) {
    to_json(j, static_cast<const MsgRecvHead&>(v));
    to_json(j, static_cast<const MsgConditionPage&>(v));
    j["channelName"]   = v.channelName;
    j["channelGroup"]  = v.channelGroup;
    j["groupId"]       = v.groupId;
    j["channelStatus"] = v.channelStatus;
}

void from_json(const nlohmann::json& j, MsgPageRecv& v) {
    from_json(j, static_cast<MsgRecvHead&>(v));
    from_json(j, static_cast<MsgConditionPage&>(v));
    JSON_OPT(j, v, channelName);
    JSON_OPT(j, v, channelGroup);
    JSON_OPT(j, v, groupId);
    JSON_OPT(j, v, channelStatus);
}

void to_json(nlohmann::json& j, const MsgPageSend& v) {
    to_json(j, static_cast<const MsgSendHead&>(v));
    j["resData"] = v.resData;
}

void from_json(const nlohmann::json& j, MsgPageSend& v) {
    from_json(j, static_cast<MsgSendHead&>(v));
    JSON_OPT(j, v, resData);
}

void to_json(nlohmann::json& j, const MsgRuntimeStatusRecv& v) {
    to_json(j, static_cast<const MsgRecvHead&>(v));
    j["videoChannelId"] = v.videoChannelId;
}

void from_json(const nlohmann::json& j, MsgRuntimeStatusRecv& v) {
    from_json(j, static_cast<MsgRecvHead&>(v));
    JSON_OPT(j, v, videoChannelId);
}

void to_json(nlohmann::json& j, const MsgRuntimeStatusSend::ResData& v) {
    j["status"] = v.status;
}

void from_json(const nlohmann::json& j, MsgRuntimeStatusSend::ResData& v) {
    JSON_OPT(j, v, status);
}

void to_json(nlohmann::json& j, const MsgRuntimeStatusSend& v) {
    to_json(j, static_cast<const MsgSendHead&>(v));
    j["resData"] = v.resData;
}

void from_json(const nlohmann::json& j, MsgRuntimeStatusSend& v) {
    from_json(j, static_cast<MsgSendHead&>(v));
    JSON_OPT(j, v, resData);
}

void to_json(nlohmann::json& j, const MsgRuntimeStatusPageRecv& v) {
    to_json(j, static_cast<const MsgPageRecv&>(v));
}

void from_json(const nlohmann::json& j, MsgRuntimeStatusPageRecv& v) {
    from_json(j, static_cast<MsgPageRecv&>(v));
}

void to_json(nlohmann::json& j, const MsgRuntimeStatusPageSend::ResData& v) {
    j["total"]       = v.total;
    j["sampledAtMs"] = v.sampledAtMs;
    j["rows"]        = v.rows;
}

void from_json(const nlohmann::json& j, MsgRuntimeStatusPageSend::ResData& v) {
    JSON_OPT(j, v, total);
    JSON_OPT(j, v, sampledAtMs);
    JSON_OPT(j, v, rows);
}

void to_json(nlohmann::json& j, const MsgRuntimeStatusPageSend& v) {
    to_json(j, static_cast<const MsgSendHead&>(v));
    j["resData"] = v.resData;
}

void from_json(const nlohmann::json& j, MsgRuntimeStatusPageSend& v) {
    from_json(j, static_cast<MsgSendHead&>(v));
    JSON_OPT(j, v, resData);
}

void to_json(nlohmann::json& j, const MsgSelfCheckRecv& v) {
    to_json(j, static_cast<const MsgRecvHead&>(v));
    j["videoChannelId"] = v.videoChannelId;
    j["algorithmCode"]  = v.algorithmCode;
    j["timeoutMs"]      = v.timeoutMs;
}

void from_json(const nlohmann::json& j, MsgSelfCheckRecv& v) {
    from_json(j, static_cast<MsgRecvHead&>(v));
    JSON_OPT(j, v, videoChannelId);
    JSON_OPT(j, v, algorithmCode);
    JSON_OPT(j, v, timeoutMs);
}

void to_json(nlohmann::json& j, const MsgSelfCheckSend::ResData& v) {
    j["report"] = v.report;
}

void from_json(const nlohmann::json& j, MsgSelfCheckSend::ResData& v) {
    JSON_OPT(j, v, report);
}

void to_json(nlohmann::json& j, const MsgSelfCheckSend& v) {
    to_json(j, static_cast<const MsgSendHead&>(v));
    j["resData"] = v.resData;
}

void from_json(const nlohmann::json& j, MsgSelfCheckSend& v) {
    from_json(j, static_cast<MsgSendHead&>(v));
    JSON_OPT(j, v, resData);
}

void to_json(nlohmann::json& j, const MsgDeleteRecv& v) {
    to_json(j, static_cast<const MsgRecvHead&>(v));
    j["videoChannelId"] = v.videoChannelId;
}

void from_json(const nlohmann::json& j, MsgDeleteRecv& v) {
    from_json(j, static_cast<MsgRecvHead&>(v));
    j.at("videoChannelId").get_to(v.videoChannelId);
}

void to_json(nlohmann::json& j, const MsgBatchDeleteRecv& v) {
    to_json(j, static_cast<const MsgRecvHead&>(v));
    j["videoChannelIds"] = v.videoChannelIds;
}

void from_json(const nlohmann::json& j, MsgBatchDeleteRecv& v) {
    from_json(j, static_cast<MsgRecvHead&>(v));
    j.at("videoChannelIds").get_to(v.videoChannelIds);
}

void to_json(nlohmann::json& j, const MsgBatchDeleteSend& v) {
    to_json(j, static_cast<const MsgSendHead&>(v));
    j["resData"] = v.resData;
}

void from_json(const nlohmann::json& j, MsgBatchDeleteSend& v) {
    from_json(j, static_cast<MsgSendHead&>(v));
    JSON_OPT(j, v, resData);
}

void to_json(nlohmann::json& j, const MsgGetPictureRecv& v) {
    to_json(j, static_cast<const MsgRecvHead&>(v));
    j["videoChannelId"] = v.videoChannelId;
}

void from_json(const nlohmann::json& j, MsgGetPictureRecv& v) {
    from_json(j, static_cast<MsgRecvHead&>(v));
    j.at("videoChannelId").get_to(v.videoChannelId);
}

void to_json(nlohmann::json& j, const MsgGetPictureSend& v) {
    to_json(j, static_cast<const MsgSendHead&>(v));
    j["resData"] = v.resData;
}

void from_json(const nlohmann::json& j, MsgGetPictureSend& v) {
    from_json(j, static_cast<MsgSendHead&>(v));
    JSON_OPT(j, v, resData);
}

void to_json(nlohmann::json& j, const MsgQueryUsbCameraListSend& v) {
    to_json(j, static_cast<const MsgSendHead&>(v));
    j["resData"] = v.resData;
}

void from_json(const nlohmann::json& j, MsgQueryUsbCameraListSend& v) {
    from_json(j, static_cast<MsgSendHead&>(v));
    JSON_OPT(j, v, resData);
}

void from_json(const nlohmann::json& j, MsgUsbCameraDevice& v) {
    JSON_OPT(j, v, usbDeviceIndex);
    JSON_OPT(j, v, devicePath);
}

void to_json(nlohmann::json& j, const MsgUsbCameraDevice& v) {
    j["usbDeviceIndex"] = v.usbDeviceIndex;
    j["devicePath"]     = v.devicePath;
}

void from_json(const nlohmann::json& j, MsgAddSend::ResData& v) {
    JSON_OPT(j, v, id);
}

void to_json(nlohmann::json& j, const MsgAddSend::ResData& v) {
    j["id"] = v.id;
}

void from_json(const nlohmann::json& j, MsgAddVideoSend::ResData& v) {
    JSON_OPT(j, v, id);
}

void to_json(nlohmann::json& j, const MsgAddVideoSend::ResData& v) {
    j["id"] = v.id;
}

void from_json(const nlohmann::json& j, MsgPageSend::ResData& v) {
    JSON_OPT(j, v, total);
    JSON_OPT(j, v, rows);
}

void to_json(nlohmann::json& j, const MsgPageSend::ResData& v) {
    j["total"] = v.total;
    j["rows"]  = v.rows;
}

void from_json(const nlohmann::json& j, MsgBatchDeleteSend::ResData& v) {
    JSON_OPT(j, v, failedList);
}

void to_json(nlohmann::json& j, const MsgBatchDeleteSend::ResData& v) {
    j["failedList"] = v.failedList;
}

void from_json(const nlohmann::json& j, MsgGetPictureSend::ResData& v) {
    JSON_OPT(j, v, url);
}

void to_json(nlohmann::json& j, const MsgGetPictureSend::ResData& v) {
    j["url"] = v.url;
}

void from_json(const nlohmann::json& j, MsgQueryUsbCameraListSend::ResData& v) {
    JSON_OPT(j, v, rows);
}

void to_json(nlohmann::json& j, const MsgQueryUsbCameraListSend::ResData& v) {
    j["rows"] = v.rows;
}

void from_json(const nlohmann::json& j, MsgGuangtieRegionItem& v) {
    JSON_OPT(j, v, indexCode);
    JSON_OPT(j, v, name);
    JSON_OPT(j, v, parentIndexCode);
    JSON_OPT(j, v, children);
}

void to_json(nlohmann::json& j, const MsgGuangtieRegionItem& v) {
    j["indexCode"]       = v.indexCode;
    j["name"]            = v.name;
    j["parentIndexCode"] = v.parentIndexCode;
    j["children"]        = v.children;
}

void to_json(nlohmann::json& j, const MsgGuangtieRegionsRecv& v) {
    to_json(j, static_cast<const MsgRecvHead&>(v));
}

void from_json(const nlohmann::json& j, MsgGuangtieRegionsRecv& v) {
    from_json(j, static_cast<MsgRecvHead&>(v));
}

void to_json(nlohmann::json& j, const MsgGuangtieRegionsSend& v) {
    to_json(j, static_cast<const MsgSendHead&>(v));
    j["resData"] = v.resData;
}

void from_json(const nlohmann::json& j, MsgGuangtieRegionsSend& v) {
    from_json(j, static_cast<MsgSendHead&>(v));
    JSON_OPT(j, v, resData);
}

void from_json(const nlohmann::json& j, MsgGuangtieCameraItem& v) {
    JSON_OPT(j, v, indexCode);
    JSON_OPT(j, v, name);
    JSON_OPT(j, v, regionIndexCode);
    JSON_OPT(j, v, regionName);
    JSON_OPT(j, v, status);
    JSON_OPT(j, v, statusName);
    JSON_OPT(j, v, online);
    JSON_OPT(j, v, installLocation);
    JSON_OPT(j, v, treatyType);
    JSON_OPT(j, v, added);
}

void to_json(nlohmann::json& j, const MsgGuangtieCameraItem& v) {
    j["indexCode"]       = v.indexCode;
    j["name"]            = v.name;
    j["regionIndexCode"] = v.regionIndexCode;
    j["regionName"]      = v.regionName;
    j["status"]          = v.status;
    j["statusName"]      = v.statusName;
    j["online"]          = v.online;
    j["installLocation"] = v.installLocation;
    j["treatyType"]      = v.treatyType;
    j["added"]           = v.added;
}

void to_json(nlohmann::json& j, const MsgGuangtieCamerasRecv& v) {
    to_json(j, static_cast<const MsgRecvHead&>(v));
    j["regionIndexCode"] = v.regionIndexCode;
}

void from_json(const nlohmann::json& j, MsgGuangtieCamerasRecv& v) {
    from_json(j, static_cast<MsgRecvHead&>(v));
    JSON_OPT(j, v, regionIndexCode);
}

void to_json(nlohmann::json& j, const MsgGuangtieCamerasSend& v) {
    to_json(j, static_cast<const MsgSendHead&>(v));
    j["resData"] = v.resData;
}

void from_json(const nlohmann::json& j, MsgGuangtieCamerasSend& v) {
    from_json(j, static_cast<MsgSendHead&>(v));
    JSON_OPT(j, v, resData);
}

void from_json(const nlohmann::json& j, MsgGuangtieAddedItem& v) {
    JSON_OPT(j, v, indexCode);
    JSON_OPT(j, v, name);
    JSON_OPT(j, v, regionName);
    JSON_OPT(j, v, videoChannelId);
    JSON_OPT(j, v, streamReady);
}

void to_json(nlohmann::json& j, const MsgGuangtieAddedItem& v) {
    j["indexCode"]      = v.indexCode;
    j["name"]           = v.name;
    j["regionName"]     = v.regionName;
    j["videoChannelId"] = v.videoChannelId;
    j["streamReady"]    = v.streamReady;
}

void from_json(const nlohmann::json& j, MsgGuangtieFailedItem& v) {
    JSON_OPT(j, v, indexCode);
    JSON_OPT(j, v, reason);
}

void to_json(nlohmann::json& j, const MsgGuangtieFailedItem& v) {
    j["indexCode"] = v.indexCode;
    j["reason"]    = v.reason;
}

void to_json(nlohmann::json& j, const MsgGuangtieImportRecv& v) {
    to_json(j, static_cast<const MsgRecvHead&>(v));
    j["indexCodes"] = v.indexCodes;
}

void from_json(const nlohmann::json& j, MsgGuangtieImportRecv& v) {
    from_json(j, static_cast<MsgRecvHead&>(v));
    JSON_OPT(j, v, indexCodes);
}

void to_json(nlohmann::json& j, const MsgGuangtieImportSend& v) {
    to_json(j, static_cast<const MsgSendHead&>(v));
    j["resData"] = v.resData;
}

void from_json(const nlohmann::json& j, MsgGuangtieImportSend& v) {
    from_json(j, static_cast<MsgSendHead&>(v));
    JSON_OPT(j, v, resData);
}

void from_json(const nlohmann::json& j, MsgGuangtieRegionsSend::ResData& v) {
    JSON_OPT(j, v, regions);
}

void to_json(nlohmann::json& j, const MsgGuangtieRegionsSend::ResData& v) {
    j["regions"] = v.regions;
}

void from_json(const nlohmann::json& j, MsgGuangtieCamerasSend::ResData& v) {
    JSON_OPT(j, v, total);
    JSON_OPT(j, v, list);
}

void to_json(nlohmann::json& j, const MsgGuangtieCamerasSend::ResData& v) {
    j["total"] = v.total;
    j["list"]  = v.list;
}

void from_json(const nlohmann::json& j, MsgGuangtieImportSend::ResData& v) {
    JSON_OPT(j, v, added);
    JSON_OPT(j, v, failed);
}

void to_json(nlohmann::json& j, const MsgGuangtieImportSend::ResData& v) {
    j["added"]  = v.added;
    j["failed"] = v.failed;
}

}  // namespace cosmo::camera
