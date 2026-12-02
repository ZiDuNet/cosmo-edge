// MessageCameraHandler — Message Camera Handler implementation.

#include "api/MessageCameraHandler.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <stdexcept>
#include <utility>

#include "api/HttpUploadClaim.h"
#include "service/camera/ICameraChannelQuery.h"
#include "service/camera/ICameraDeviceCrud.h"
#include "service/camera/ICameraGroupService.h"
#include "service/camera/ICameraRuntimeStatusService.h"
#include "service/camera/ICameraTaskConfig.h"
#include "service/camera/IGuangtieService.h"
#include "service/detail/ServiceRegistry.h"
#include "service/path/IUploadStagingService.h"
#include "service/task/ITaskQuery.h"
#include "util/ErrorCode.h"
#include "util/FileUtil.h"
#include "util/Log.h"
#include "util/TimeUtil.h"
#include "util/UuidUtil.h"

namespace cosmo {

namespace {
    static constexpr const char* kTag = "MessageCameraHandler";

    void SetGuangtieError(MsgSendHead& response, std::error_condition& errc,
                          const std::string& message) {
        errc = util::ErrorEnum::SysErr;
        MsgResBase res;
        res.msgCode = "GUANGTIE_API_FAILED";
        res.msgText = message;
        response.resMsg.push_back(std::move(res));
    }

    camera::MsgGuangtieRegionItem ToGuangtieRegion(const service::GuangtieRegion& region) {
        camera::MsgGuangtieRegionItem item;
        item.indexCode       = region.indexCode;
        item.name            = region.name;
        item.parentIndexCode = region.parentIndexCode;
        item.children.reserve(region.children.size());
        for (const auto& child : region.children) {
            item.children.push_back(ToGuangtieRegion(child));
        }
        return item;
    }
}  // namespace

MessageCameraHandler::MessageCameraHandler(service::ICameraDeviceCrud& crud,
                                           service::ICameraChannelQuery& query,
                                           service::ICameraTaskConfig& task_cfg,
                                           service::ITaskQuery& task_query,
                                           service::ICameraGroupService& group_svc,
                                           service::ICameraRuntimeStatusService& runtime_svc)
    : crud_(crud),
      query_(query),
      task_cfg_(task_cfg),
      task_query_(task_query),
      group_svc_(group_svc),
      runtime_svc_(runtime_svc) {}

camera::MsgAddSend MessageCameraHandler::Handle(camera::MsgAddRecv&& data, std::error_condition& errc) {
    camera::MsgAddSend retData{};
    errc = crud_.Add(data, retData.resData.id);

    return retData;
}

camera::MsgAddVideoSend MessageCameraHandler::Handle(camera::MsgAddVideoRecv&& data,
                                                     std::error_condition& errc) {
    camera::MsgAddVideoSend retData{};
    if (data.channelCodeConflict) {
        errc = util::ErrorEnum::ParameterException;
        return retData;
    }
    MsgCameraInfo info;
    info.url         = data.filePath;
    info.channelCode = data.channelCode;
    info.channelName = data.channelName;
    info.decoder     = data.decoder;
    info.channelType = MsgCameraType::MsgCameraTypeLocalVideo;

    // P0-1: Guard against URLs without a file extension.
    auto dot_pos = info.url.find_last_of('.');
    if (dot_pos == std::string::npos) {
        errc = util::ErrorEnum::FileNotSupport;
        return retData;
    }
    // Compare case-insensitively so .AVI/.MP4 etc. are accepted regardless of casing.
    std::string videoType = info.url.substr(dot_pos);
    std::transform(videoType.begin(), videoType.end(), videoType.begin(),
                   [](unsigned char c) { return std::tolower(c); });
    if (videoType != ".mp4" && videoType != ".mkv" && videoType != ".avi" && videoType != ".dav") {
        LOG_INFO("videoType:{}", videoType);
        errc = util::ErrorEnum::FileNotSupport;
        return retData;
    }

    // P0-2: Guard against invalid contentLength strings.
    std::uint64_t content_length = 0;
    try {
        std::size_t parsed = 0;
        content_length     = std::stoull(data.contentLength, &parsed);
        if (parsed != data.contentLength.size()) {
            throw std::invalid_argument("trailing content length data");
        }
    } catch (const std::exception&) {
        errc = util::ErrorEnum::ParameterException;
        return retData;
    }
    if (content_length == 0) {
        errc = util::ErrorEnum::FileSizeSmall;
        return retData;
    }

    errc = crud_.Add(info, retData.resData.id);

    return retData;
}

camera::MsgAddVideoSend MessageCameraHandler::Handle(camera::MsgAddVideoRecv&& data,
                                                     const RequestDispatchContext& context,
                                                     std::error_condition& errc) {
    camera::MsgAddVideoSend result{};
    if (context.transport != RequestTransport::kHttp || context.principal.empty() ||
        data.channelCodeConflict) {
        errc = util::ErrorEnum::InvalidParam;
        return result;
    }

    service::StagedFileLease lease;
    if (!data.uploadId.empty()) {
        errc = service::ServiceRegistry::Instance().Get<service::IUploadStagingService>().Consume(
            context.principal, data.uploadId, service::UploadPurpose::kVideo, lease);
    } else {
        errc = detail::ClaimHttpUpload(context, data.filePath, service::UploadPurpose::kVideo, lease);
    }
    if (errc) {
        return result;
    }
    if (!lease.Revalidate()) {
        errc = util::ErrorEnum::FileAnalysisFailed;
        return result;
    }
    data.filePath      = lease.Path();
    data.contentLength = std::to_string(lease.Size());
    return Handle(std::move(data), errc);
}

camera::MsgUpdateSend MessageCameraHandler::Handle(camera::MsgUpdateRecv&& data, std::error_condition& errc) {
    camera::MsgUpdateSend retData{};
    errc = crud_.Update(data);

    return retData;
}

camera::MsgPageSend MessageCameraHandler::Handle(camera::MsgPageRecv&& data, std::error_condition& /*errc*/) {
    camera::MsgPageSend retData{};
    if (query_.IsIotNetworkMode()) {
        std::vector<MsgCameraInfo> cameraInfos = task_query_.CameraTaskInfo();
        if (!data.groupId.empty()) {
            const bool want_ungrouped = data.groupId == "__ungrouped__";
            cameraInfos.erase(std::remove_if(cameraInfos.begin(), cameraInfos.end(),
                                             [&](const MsgCameraInfo& info) {
                                                 return want_ungrouped ? !info.groupId.empty()
                                                                       : info.groupId != data.groupId;
                                             }),
                              cameraInfos.end());
        } else if (!data.channelGroup.empty()) {
            const bool want_ungrouped = data.channelGroup == "__ungrouped__";
            cameraInfos.erase(std::remove_if(cameraInfos.begin(), cameraInfos.end(),
                                             [&](const MsgCameraInfo& info) {
                                                 return want_ungrouped ? !info.channelGroup.empty()
                                                                       : info.channelGroup != data.channelGroup;
                                             }),
                              cameraInfos.end());
        }
        size_t indexStart     = (data.pageNum - 1) * data.pageSize;
        size_t indexEnd       = data.pageNum * data.pageSize;
        retData.resData.total = cameraInfos.size();
        for (size_t index = 0; index < cameraInfos.size(); index++) {
            if ((index >= indexStart) && (index < indexEnd)) {
                task_query_.GetChannelAttr(cameraInfos[index].videoChannelId, cameraInfos[index]);
                retData.resData.rows.push_back(cameraInfos[index]);
            }
        }
    } else {
        retData.resData.rows = crud_.Query(data.channelName, static_cast<int>(data.channelStatus),
                                           data.pageNum, data.pageSize, retData.resData.total,
                                           data.channelGroup, data.groupId);
    }

    return retData;
}

camera::MsgDeleteSend MessageCameraHandler::Handle(camera::MsgDeleteRecv&& data, std::error_condition& errc) {
    camera::MsgDeleteSend retData{};
    errc = crud_.Delete(data.videoChannelId);
    return retData;
}

camera::MsgBatchDeleteSend MessageCameraHandler::Handle(camera::MsgBatchDeleteRecv&& data,
                                                        std::error_condition& /*errc*/) {
    camera::MsgBatchDeleteSend retData{};
    for (auto videoChannelId : data.videoChannelIds) {
        std::error_condition ret = crud_.Delete(videoChannelId);
        if (util::ErrorEnum::Success != ret) {
            MsgResultInfo failedEl;
            failedEl.id      = videoChannelId;
            failedEl.resCode = ret.value();
            failedEl.resMsg  = ret.message();
            retData.resData.failedList.push_back(failedEl);
        }
    }

    return retData;
}

// ── GetPicture helper methods ──────────────────────────────────────────────

std::string MessageCameraHandler::CaptureLiveFrame(const std::string& channel_id,
                                                   std::error_condition& errc) {
    auto picture = task_cfg_.CaptureImage(channel_id);
    if (!picture) {
        return {};
    }

    auto pictureJpeg = query_.EncodeJpeg(picture);
    if (pictureJpeg.empty()) {
        errc = util::ErrorEnum::ImageEncodeFailed;
        return {};
    }

    auto timestamp = util::GetMilliseconds();
    auto path      = query_.GetWebLocalPath(timestamp);
    auto fileName  = util::GenerateUUID() + ".jpg";
    auto fullName  = (std::filesystem::path(path) / fileName).string();
    auto ret       = util::WriteFile(fullName, reinterpret_cast<const std::uint8_t*>(pictureJpeg.data()),
                                     static_cast<int>(pictureJpeg.size()));
    if (!ret) {
        LOG_WARN("write image file Failed {}", fullName);
        errc = util::ErrorEnum::ImageEncodeFailed;
        return {};
    }

    // Also save a channel-named cache copy for fallback.
    SaveChannelCache(channel_id, pictureJpeg);

    return (std::filesystem::path(query_.GetWebAccessPath(timestamp)) / fileName).string();
}

void MessageCameraHandler::SaveChannelCache(const std::string& channel_id, const std::vector<uint8_t>& jpeg) {
    auto channelFileName = channel_id + ".jpg";
    auto channelFilePath = (std::filesystem::path(query_.GetWebLocalPath()) / channelFileName).string();
    util::WriteFile(channelFilePath, reinterpret_cast<const std::uint8_t*>(jpeg.data()),
                    static_cast<int>(jpeg.size()));
}

std::string MessageCameraHandler::FallbackToCache(const std::string& channel_id, std::error_condition& errc) {
    auto channelFileName = channel_id + ".jpg";
    auto channelFilePath = (std::filesystem::path(query_.GetWebLocalPath()) / channelFileName).string();
    if (util::FileExist(channelFilePath)) {
        return (std::filesystem::path(query_.GetWebAccessPath()) / channelFileName).string();
    }
    errc = util::ErrorEnum::ImageCatchFailed;
    return {};
}

camera::MsgGetPictureSend MessageCameraHandler::Handle(camera::MsgGetPictureRecv&& data,
                                                       std::error_condition& errc) {
    camera::MsgGetPictureSend retData{};

    // Always try to get real-time frame via CaptureImage (supports on-demand channel cold start)
    auto url = CaptureLiveFrame(data.videoChannelId, errc);
    if (!url.empty()) {
        retData.resData.url = std::move(url);
    } else if (errc == util::ErrorEnum::Success) {
        // CaptureImage failed (e.g. timeout), fallback to local cached screenshot
        retData.resData.url = FallbackToCache(data.videoChannelId, errc);
    }

    return retData;
}

camera::MsgQueryUsbCameraListSend MessageCameraHandler::Handle(camera::MsgQueryUsbCameraListRecv&& data,
                                                               std::error_condition& errc) {
    (void)data;
    camera::MsgQueryUsbCameraListSend retData{};
    retData.resData.rows = query_.QueryUsbCameraList();
    errc                 = util::ErrorEnum::Success;
    return retData;
}

camera::MsgGuangtieRegionsSend MessageCameraHandler::Handle(camera::MsgGuangtieRegionsRecv&& data,
                                                             std::error_condition& errc) {
    (void)data;
    camera::MsgGuangtieRegionsSend retData{};
    auto& registry = service::ServiceRegistry::Instance();
    if (!registry.Has<service::IGuangtieService>()) {
        SetGuangtieError(retData, errc, "广铁服务未初始化");
        return retData;
    }
    try {
        const auto regions = registry.Get<service::IGuangtieService>().RegionTree();
        retData.resData.regions.reserve(regions.size());
        for (const auto& region : regions) {
            retData.resData.regions.push_back(ToGuangtieRegion(region));
        }
        errc = util::ErrorEnum::Success;
    } catch (const std::exception& error) {
        SetGuangtieError(retData, errc, error.what());
    }
    return retData;
}

camera::MsgGuangtieCamerasSend MessageCameraHandler::Handle(camera::MsgGuangtieCamerasRecv&& data,
                                                             std::error_condition& errc) {
    camera::MsgGuangtieCamerasSend retData{};
    auto& registry = service::ServiceRegistry::Instance();
    if (!registry.Has<service::IGuangtieService>()) {
        SetGuangtieError(retData, errc, "广铁服务未初始化");
        return retData;
    }
    try {
        const auto cameras =
            registry.Get<service::IGuangtieService>().ListCameras(data.regionIndexCode);
        retData.resData.total = cameras.size();
        retData.resData.list.reserve(cameras.size());
        for (const auto& camera : cameras) {
            camera::MsgGuangtieCameraItem item;
            item.indexCode       = camera.indexCode;
            item.name            = camera.name;
            item.regionIndexCode = camera.regionIndexCode;
            item.regionName      = camera.regionName;
            item.status          = camera.status;
            item.statusName      = camera.statusName;
            item.online          = camera.online;
            item.installLocation = camera.installLocation;
            item.treatyType      = camera.treatyType;
            item.added           = camera.added;
            retData.resData.list.push_back(std::move(item));
        }
        errc = util::ErrorEnum::Success;
    } catch (const std::exception& error) {
        SetGuangtieError(retData, errc, error.what());
    }
    return retData;
}

camera::MsgGuangtieImportSend MessageCameraHandler::Handle(camera::MsgGuangtieImportRecv&& data,
                                                            std::error_condition& errc) {
    camera::MsgGuangtieImportSend retData{};
    auto& registry = service::ServiceRegistry::Instance();
    if (!registry.Has<service::IGuangtieService>()) {
        SetGuangtieError(retData, errc, "广铁服务未初始化");
        return retData;
    }
    try {
        const auto result =
            registry.Get<service::IGuangtieService>().Import(data.indexCodes);
        retData.resData.added.reserve(result.added.size());
        for (const auto& added : result.added) {
            camera::MsgGuangtieAddedItem item;
            item.indexCode      = added.indexCode;
            item.name           = added.name;
            item.regionName     = added.regionName;
            item.videoChannelId = added.videoChannelId;
            item.streamReady    = added.streamReady;
            retData.resData.added.push_back(std::move(item));
        }
        retData.resData.failed.reserve(result.failed.size());
        for (const auto& failed : result.failed) {
            camera::MsgGuangtieFailedItem item;
            item.indexCode = failed.indexCode;
            item.reason    = failed.reason;
            retData.resData.failed.push_back(std::move(item));
        }
        errc = util::ErrorEnum::Success;
    } catch (const std::exception& error) {
        SetGuangtieError(retData, errc, error.what());
    }
    return retData;
}

cameragroup::MsgListSend MessageCameraHandler::Handle(cameragroup::MsgListRecv&& /*data*/,
                                                      std::error_condition& errc) {
    cameragroup::MsgListSend retData{};
    errc = group_svc_.ListGroups(retData.resData.groups, retData.resData.unassigned);
    return retData;
}

cameragroup::MsgAddSend MessageCameraHandler::Handle(cameragroup::MsgAddRecv&& data,
                                                     std::error_condition& errc) {
    cameragroup::MsgAddSend retData{};
    CameraGroup group;
    group.name      = data.name;
    group.parentId  = data.parentId;
    group.sortOrder = data.sortOrder;
    errc            = group_svc_.AddGroup(group);
    if (errc == util::ErrorEnum::Success) {
        retData.resData.id = group.id;
    }
    return retData;
}

cameragroup::MsgUpdateSend MessageCameraHandler::Handle(cameragroup::MsgUpdateRecv&& data,
                                                        std::error_condition& errc) {
    cameragroup::MsgUpdateSend retData{};
    CameraGroup group;
    group.id        = data.id;
    group.name      = data.name;
    group.parentId  = data.parentId;
    group.sortOrder = data.sortOrder;
    errc            = group_svc_.UpdateGroup(group);
    return retData;
}

cameragroup::MsgDeleteSend MessageCameraHandler::Handle(cameragroup::MsgDeleteRecv&& data,
                                                        std::error_condition& errc) {
    cameragroup::MsgDeleteSend retData{};
    errc = group_svc_.DeleteGroup(data.id, data.moveContents);
    return retData;
}

cameragroup::MsgAssignSend MessageCameraHandler::Handle(cameragroup::MsgAssignRecv&& data,
                                                        std::error_condition& errc) {
    cameragroup::MsgAssignSend retData{};
    if (!data.groupSpecified) {
        errc = util::ErrorEnum::InvalidParam;
        return retData;
    }
    errc = group_svc_.AssignCameras(data.cameraIds, data.groupId);
    return retData;
}

cameragroup::MsgSortSend MessageCameraHandler::Handle(cameragroup::MsgSortRecv&& data,
                                                      std::error_condition& errc) {
    cameragroup::MsgSortSend retData{};
    errc = group_svc_.SortGroups(data.items);
    return retData;
}

camera::MsgRuntimeStatusSend MessageCameraHandler::Handle(camera::MsgRuntimeStatusRecv&& data,
                                                          std::error_condition& errc) {
    camera::MsgRuntimeStatusSend retData{};
    errc = runtime_svc_.GetRuntimeStatus(data.videoChannelId, retData.resData.status);
    return retData;
}

camera::MsgRuntimeStatusPageSend MessageCameraHandler::Handle(
    camera::MsgRuntimeStatusPageRecv&& data, std::error_condition& errc) {
    camera::MsgRuntimeStatusPageSend retData{};
    errc = runtime_svc_.GetRuntimeStatusPage(
        data.channelName, static_cast<int>(data.channelStatus), data.pageNum, data.pageSize,
        retData.resData.total, data.channelGroup, data.groupId, retData.resData.rows);
    retData.resData.sampledAtMs = util::GetMilliseconds();
    return retData;
}

camera::MsgSelfCheckSend MessageCameraHandler::Handle(camera::MsgSelfCheckRecv&& data,
                                                      std::error_condition& errc) {
    camera::MsgSelfCheckSend retData{};
    errc = runtime_svc_.SelfCheck(data.videoChannelId, data.algorithmCode, data.timeoutMs,
                                  retData.resData.report);
    return retData;
}
}  // namespace cosmo
