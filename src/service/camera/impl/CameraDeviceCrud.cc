// CameraDeviceCrud.cc — Camera device CRUD operations.
// Split from CameraServiceImpl.cc to reduce file size.
// CameraTaskMng calls are inlined — accesses CameraEntity directly.

#include <algorithm>
#include <filesystem>
#include <iomanip>  // std::setw, std::setfill
#include <sstream>  // std::ostringstream
#include <unordered_map>
#include <unordered_set>

#include "flow/channel/AlgChannel.h"
#include "flow/channel/MotionGate.h"
#include "media/VideoDecoder.h"
#include "service/camera/impl/CameraServiceImpl.h"
#include "service/camera/StreamSlotManager.h"
#include "service/detail/ServiceRegistry.h"
#include "service/onvif/IOnvifService.h"
#include "service/task/ITaskChannel.h"
#include "service/task/ITaskQuery.h"
#include "util/FileUtil.h"
#include "util/JsonStructUtil.h"
#include "util/Log.h"
#include "util/PaginationHelper.h"
#include "util/PathUtil.h"
#include "util/StringUtil.h"
#include "util/TimeUtil.h"
#include "util/dto/ChannelStatusDto.h"

namespace cosmo::service {

namespace {
    constexpr size_t kGroupNameMaxLength = 64;
    constexpr int kGroupIdWidth           = 10;

    std::string NormalizeGroupName(const std::string& name) {
        return std::string(cosmo::util::Trim(name));
    }

    int ParseGroupNumber(const std::string& id) {
        if (id.size() < 2 || id[0] != 'G') {
            return 0;
        }
        try {
            return std::stoi(id.substr(1));
        } catch (const std::exception&) {
            return 0;
        }
    }

    bool IsDemuxError(int data_status) {
        return data_status == static_cast<int>(camera::AlgDemuxStatus::AlgDemuxOpenFailed) ||
               data_status == static_cast<int>(camera::AlgDemuxStatus::AlgDemuxReadFailed) ||
               data_status == static_cast<int>(camera::AlgDemuxStatus::AlgDemuxInvalidUrl) ||
               data_status == static_cast<int>(camera::AlgDemuxStatus::AlgDemuxOpenUnauthorized);
    }

    bool NormalizeMotionGate(MsgCameraInfo& config) {
        if (!config.motionGateSpecified &&
            config.motionGateMode == "heartbeat" &&
            config.motionGateSensitivity == 60 &&
            config.motionGateMinAreaPercent == 0.15 &&
            config.motionGateHeartbeatSec == 15 &&
            config.motionGateSampleInterval == 3) {
            return true;
        }
        if (config.motionGateMode != "motion" &&
            config.motionGateMode != "heartbeat" &&
            config.motionGateMode != "always") {
            return false;
        }
        if (config.motionGateSensitivity < 1 || config.motionGateSensitivity > 99 ||
            config.motionGateMinAreaPercent < 0.01 || config.motionGateMinAreaPercent > 20.0 ||
            config.motionGateHeartbeatSec < 0 || config.motionGateHeartbeatSec > 3600 ||
            config.motionGateSampleInterval < 1 || config.motionGateSampleInterval > 30) {
            return false;
        }
        return true;
    }

    MotionGateConfig BuildMotionGateConfig(const CameraEntity& camera) {
        MotionGateConfig config;
        config.enabled              = camera.motionGateEnabled;
        config.sensitivity          = camera.motionGateSensitivity;
        config.minAreaPercent       = camera.motionGateMinAreaPercent;
        config.heartbeatSeconds     = camera.motionGateHeartbeatSec;
        config.sampleIntervalFrames = camera.motionGateSampleInterval;
        if (camera.motionGateMode == "motion") {
            config.mode = MotionGateMode::kRequireMotion;
        } else if (camera.motionGateMode == "always") {
            config.mode = MotionGateMode::kAlways;
        } else {
            config.mode = MotionGateMode::kHeartbeat;
        }
        return config;
    }

    void ApplySourceStatus(MsgCameraInfo& info, const CameraEntityPtr& camera) {
        info.statusReason.clear();
        // For Guangtie cameras the platform "online" flag only means the
        // catalog knows the camera; it does not mean this box currently has a
        // playable stream.  Reporting the platform flag as local online made
        // users click a green channel and immediately get 12303.  Keep the
        // tree honest: only an actually opened/reading demuxer is online.
        if (info.channelType == MsgCameraType::MsgCameraTypeGuangtie) {
            const bool reading =
                info.dataStatus == static_cast<int>(camera::AlgDemuxStatus::AlgDemuxReading) ||
                info.dataStatus == static_cast<int>(camera::AlgDemuxStatus::AlgDemuxOpened);
            if (!reading) {
                info.channelStatus = ChannelStatus::ChannelStatusOffline;
                if (camera::StreamSlotManager::Instance().IsQueued(info.videoChannelId)) {
                    info.statusReason = "stream_queued";
                } else {
                    info.statusReason = IsDemuxError(info.dataStatus) ? "stream_open_failed"
                                                                       : "stream_not_running";
                }
                info.width = info.height = 0;
                info.fps                 = 0;
                info.codec.clear();
                return;
            }
        }
        if (info.channelStatus == ChannelStatus::ChannelStatusResolusionUnSupport) {
            info.statusReason = "resolution_unsupported";
        } else if (info.channelStatus == ChannelStatus::ChannelStatusUnauthorized) {
            info.statusReason = "authentication_failed";
        } else if (IsDemuxError(info.dataStatus)) {
            info.channelStatus = ChannelStatus::ChannelStatusOffline;
            switch (static_cast<camera::AlgDemuxStatus>(info.dataStatus)) {
                case camera::AlgDemuxStatus::AlgDemuxOpenUnauthorized:
                    info.statusReason = "authentication_failed";
                    break;
                case camera::AlgDemuxStatus::AlgDemuxInvalidUrl:
                    info.statusReason = "invalid_url";
                    break;
                case camera::AlgDemuxStatus::AlgDemuxReadFailed:
                    info.statusReason = "stream_read_failed";
                    break;
                default:
                    info.statusReason = "stream_open_failed";
                    break;
            }
        } else if (info.dataStatus == static_cast<int>(camera::AlgDemuxStatus::AlgDemuxInit) ||
                   info.dataStatus == static_cast<int>(camera::AlgDemuxStatus::AlgDemuxClosed) ||
                   info.channelStatus == ChannelStatus::ChannelStatusOffline) {
            std::lock_guard<std::mutex> lock(camera->attr_mtx_);
            info.channelStatus = camera->probed_status_.load();
            if (info.channelStatus != ChannelStatus::ChannelStatusOnline)
                info.statusReason = camera->probed_error_;
        }
    }
}  // namespace

// Determine the effective task status based on demux state and channel type
static int DetermineTaskStatus(int current_status, int data_status, MsgCameraType channel_type) {
    if (current_status != static_cast<int>(CameraTaskStatus::kInService)) {
        return current_status;
    }
    bool is_demux_error = IsDemuxError(data_status);
    if (channel_type == MsgCameraType::MsgCameraTypeLive ||
        channel_type == MsgCameraType::MsgCameraTypeOnvif ||
        channel_type == MsgCameraType::MsgCameraTypeUsb ||
        channel_type == MsgCameraType::MsgCameraTypeGb28181 ||
        channel_type == MsgCameraType::MsgCameraTypeGuangtie) {
        if (is_demux_error) {
            return static_cast<int>(CameraTaskStatus::kAbnormal);
        }
        return current_status;
    }
    if (channel_type == MsgCameraType::MsgCameraTypeVod ||
        channel_type == MsgCameraType::MsgCameraTypeLocalVideo) {
        if (data_status == static_cast<int>(camera::AlgDemuxStatus::AlgDemuxReadEnd)) {
            return static_cast<int>(CameraTaskStatus::kStop);
        }
        if (is_demux_error) {
            return static_cast<int>(CameraTaskStatus::kAbnormal);
        }
    }
    return current_status;
}

// ============================================================
//  Core device management — Add / Update / Delete / Query
// ============================================================

util::ErrorEnum CameraServiceImpl::Add(MsgCameraInfo& config, std::string& id) {
    std::lock_guard<std::mutex> crud_lock(camera_crud_mtx_);
    if (stopping_.load(std::memory_order_acquire)) {
        LOG_WARN("{}", "Reject camera creation during service shutdown");
        return util::ErrorEnum::SysErr;
    }
    bool decoder_valid = true;
    config.decoder     = media::NormalizeVideoDecoderMode(config.decoder, &decoder_valid);
    if (!decoder_valid) {
        LOG_WARN("{}", "Reject camera creation with invalid decoder mode");
        return util::ErrorEnum::InvalidParam;
    }
    if (!NormalizeMotionGate(config)) {
        LOG_WARN("{}", "Reject camera creation with invalid motion gate configuration");
        return util::ErrorEnum::InvalidParam;
    }
    // Resolve group membership before reserving the channel id so an invalid
    // group cannot leave a half-created camera behind.
    bool group_created = false;
    {
        std::lock_guard<std::shared_mutex> group_lock(group_mtx_);
        if (!config.groupId.empty()) {
            const auto* group = FindGroupLocked(config.groupId);
            if (!group) {
                return util::ErrorEnum::IDNotExist;
            }
            config.channelGroup = group->name;
        } else if (!config.channelGroup.empty()) {
            const auto name = NormalizeGroupName(config.channelGroup);
            auto existing   = std::find_if(groups_.begin(), groups_.end(), [&](const CameraGroup& group) {
                return group.parentId.empty() && group.name == name;
            });
            if (existing == groups_.end()) {
                CameraGroup group;
                std::ostringstream id_stream;
                id_stream << 'G' << std::setw(10) << std::setfill('0') << (++group_code_num_);
                group.id        = id_stream.str();
                group.name      = name;
                group.sortOrder = 1;
                for (const auto& sibling : groups_) {
                    if (sibling.parentId.empty()) {
                        group.sortOrder = std::max(group.sortOrder, sibling.sortOrder + 1);
                    }
                }
                group.createdAt = cosmo::util::GetMilliseconds();
                group.updatedAt = group.createdAt;
                groups_.push_back(group);
                existing   = std::prev(groups_.end());
                group_created = true;
            }
            config.groupId      = existing->id;
            config.channelGroup = existing->name;
        }
    }
    if (group_created && !SaveGroups()) {
        return util::ErrorEnum::SysErr;
    }
    // Generate and reserve the channel ID logically while CRUD operations are
    // serialized. Slow file/task/probe work is performed without mtx_ held.
    {
        std::lock_guard<std::shared_mutex> lock(mtx_);
        if (cameras_.size() >= max_camera_count_) {
            return util::ErrorEnum::CameraCountLimit;
        }
        if (config.videoChannelId.empty()) {
            channel_code_num_++;
            std::ostringstream oss;
            if (MsgCameraType::MsgCameraTypeLocalVideo == config.channelType) {
                oss << "LX";
            } else if (MsgCameraType::MsgCameraTypeUsb == config.channelType) {
                oss << "US";
            } else if (MsgCameraType::MsgCameraTypeGb28181 == config.channelType) {
                oss << "GB";
            } else {
                oss << "RT";
            }
            oss << std::setw(10) << std::setfill('0') << channel_code_num_;
            config.videoChannelId = oss.str();
        }
        id = config.videoChannelId;
        if (std::any_of(cameras_.begin(), cameras_.end(), [&](const CameraEntityPtr& camera) {
                return camera && camera->videoChannelId == id;
            })) {
            return util::ErrorEnum::IDExist;
        }
    }

    CameraEntityPtr camera = std::make_shared<service::CameraEntity>();
    camera->videoChannelId = config.videoChannelId;
    camera->channelCode    = config.channelCode;
    camera->channelName    = config.channelName;
    camera->channelGroup            = config.channelGroup;
    camera->groupId                 = config.groupId;
    camera->guangtieIndexCode       = config.guangtieIndexCode;
    camera->guangtieRegionIndexCode = config.guangtieRegionIndexCode;
    camera->guangtieRegionName      = config.guangtieRegionName;
    camera->guangtieProtocol        = config.guangtieProtocol;
    camera->guangtieStatusName      = config.guangtieStatusName;
    camera->guangtieStreamType      = config.guangtieStreamType;
    camera->guangtieTokenExpireAt   = config.guangtieTokenExpireAt;
    camera->guangtieLastRefreshAt   = config.guangtieLastRefreshAt;
    camera->guangtieGuardEnabled    =
        config.guangtieGuardEnabled ||
        (config.channelType == MsgCameraType::MsgCameraTypeGuangtie);
    if (MsgCameraType::MsgCameraTypeLocalVideo == config.channelType) {
        if (!util::FileExist(config.url)) {
            return util::ErrorEnum::FileNotExist;
        }
        camera->url = GetVideoFileName(id, config.url);
        LOG_INFO("camera->url:{}", camera->url);
        if (!util::FileMoveWithRename(config.url, camera->url)) {
            LOG_WARN("Failed to move local video {} to {}", config.url, camera->url);
            return util::ErrorEnum::FileMoveFailed;
        }
    } else {
        std::string logical_url;
        std::string media_url;
        if (!ResolveSourceUrl(config.channelType, config.url, logical_url, media_url)) {
            LOG_WARN("Invalid GB28181 source: {}", config.url);
            return util::ErrorEnum::InvalidParam;
        }
        camera->url          = logical_url;
        camera->channel_url_ = media_url;
        config.url           = camera->url;
    }

    camera->channelType = static_cast<int>(config.channelType);
    camera->decoder     = config.decoder;
    camera->motionGateEnabled        = config.motionGateEnabled;
    camera->motionGateMode           = config.motionGateMode;
    camera->motionGateSensitivity    = config.motionGateSensitivity;
    camera->motionGateMinAreaPercent = config.motionGateMinAreaPercent;
    camera->motionGateHeartbeatSec   = config.motionGateHeartbeatSec;
    camera->motionGateSampleInterval = config.motionGateSampleInterval;
    InitCameraChannel(camera);
    {
        std::lock_guard<std::shared_mutex> lock(mtx_);
        cameras_.push_back(camera);
    }

    // Immediately trigger a health probe to quickly update channel status to online.
    // This may block for up to the TCP probe timeout, so it must not hold mtx_.
    ProbeCameraOnlineStatusNow(camera);
    if (!SaveConfig())
        return util::ErrorEnum::SysErr;
    return util::ErrorEnum::Success;
}

util::ErrorEnum CameraServiceImpl::Update(MsgCameraInfo& config) {
    std::lock_guard<std::mutex> crud_lock(camera_crud_mtx_);
    auto camera = GetCamera(config.videoChannelId);
    if (!camera) {
        LOG_INFO("{} Not Exist", config.videoChannelId);
        return util::ErrorEnum::CameraNotExist;
    }
    std::lock_guard<std::mutex> command_lock(camera->command_mtx_);
    if (camera->deleting_) {
        return util::ErrorEnum::CameraNotExist;
    }
    if (config.decoderSpecified) {
        bool decoder_valid = true;
        config.decoder     = media::NormalizeVideoDecoderMode(config.decoder, &decoder_valid);
        if (!decoder_valid) {
            LOG_WARN("{}", "Reject camera update with invalid decoder mode");
            return util::ErrorEnum::InvalidParam;
        }
    }
    if (config.motionGateSpecified && !NormalizeMotionGate(config)) {
        LOG_WARN("{}", "Reject camera update with invalid motion gate configuration");
        return util::ErrorEnum::InvalidParam;
    }
    bool group_changed   = false;
    bool group_created   = false;
    std::string group_id = camera->groupId;
    std::string group_name;
    {
        std::lock_guard<std::shared_mutex> group_lock(group_mtx_);
        if (config.groupSpecified) {
            group_changed = true;
            if (!config.groupId.empty()) {
                const auto* group = FindGroupLocked(config.groupId);
                if (!group) {
                    return util::ErrorEnum::IDNotExist;
                }
                group_id   = group->id;
                group_name = group->name;
            }
        } else if (!config.channelGroup.empty()) {
            const auto name = NormalizeGroupName(config.channelGroup);
            auto existing   = std::find_if(groups_.begin(), groups_.end(), [&](const CameraGroup& group) {
                return group.parentId.empty() && group.name == name;
            });
            if (existing == groups_.end()) {
                CameraGroup group;
                std::ostringstream id_stream;
                id_stream << 'G' << std::setw(10) << std::setfill('0') << (++group_code_num_);
                group.id        = id_stream.str();
                group.name      = name;
                group.sortOrder = 1;
                for (const auto& sibling : groups_) {
                    if (sibling.parentId.empty()) {
                        group.sortOrder = std::max(group.sortOrder, sibling.sortOrder + 1);
                    }
                }
                group.createdAt = cosmo::util::GetMilliseconds();
                group.updatedAt = group.createdAt;
                groups_.push_back(group);
                existing      = std::prev(groups_.end());
                group_created = true;
            }
            group_changed = true;
            group_id      = existing->id;
            group_name    = existing->name;
        }
    }
    if (group_created && !SaveGroups()) {
        return util::ErrorEnum::SysErr;
    }
    camera->WaitForSwitchThread();
    const auto source_type  = static_cast<MsgCameraType>(camera->channelType);
    std::string logical_url = camera->url;
    std::string media_url   = camera->channel_url_;
    const bool guard_owned_guangtie_url =
        source_type == MsgCameraType::MsgCameraTypeGuangtie &&
        config.guangtieIndexCode.empty();
    // The preview URL is owned by the stream guard. A normal edit only
    // changes display fields and must not write back a stale signed URL.
    if (source_type != MsgCameraType::MsgCameraTypeLocalVideo && !guard_owned_guangtie_url) {
        if (!ResolveSourceUrl(source_type, config.url, logical_url, media_url)) {
            LOG_WARN("Invalid GB28181 source: {}", config.url);
            return util::ErrorEnum::InvalidParam;
        }
        config.url = logical_url;
    }

    bool channel_url_changed = false;
    bool decoder_changed     = false;
    bool motion_gate_changed = false;
    {
        std::lock_guard<std::shared_mutex> lock(mtx_);

        camera->videoChannelId = config.videoChannelId;
        camera->channelCode    = config.channelCode.empty() ? camera->channelCode : config.channelCode;
        camera->channelName    = config.channelName.empty() ? camera->channelName : config.channelName;
        if (group_changed) {
            camera->groupId      = group_id;
            camera->channelGroup = group_name;
        }
        if (config.decoderSpecified) {
            decoder_changed = camera->decoder != config.decoder;
            camera->decoder = config.decoder;
        }
        if (config.motionGateSpecified) {
            motion_gate_changed =
                camera->motionGateEnabled != config.motionGateEnabled ||
                camera->motionGateMode != config.motionGateMode ||
                camera->motionGateSensitivity != config.motionGateSensitivity ||
                camera->motionGateMinAreaPercent != config.motionGateMinAreaPercent ||
                camera->motionGateHeartbeatSec != config.motionGateHeartbeatSec ||
                camera->motionGateSampleInterval != config.motionGateSampleInterval;
            camera->motionGateEnabled        = config.motionGateEnabled;
            camera->motionGateMode           = config.motionGateMode;
            camera->motionGateSensitivity    = config.motionGateSensitivity;
            camera->motionGateMinAreaPercent = config.motionGateMinAreaPercent;
            camera->motionGateHeartbeatSec   = config.motionGateHeartbeatSec;
            camera->motionGateSampleInterval = config.motionGateSampleInterval;
        }
        // A normal camera edit only sends display fields. Update Guangtie
        // metadata only when the caller supplies the platform id so a rename
        // cannot silently disable the stream guard.
        if (!config.guangtieIndexCode.empty()) {
            camera->guangtieIndexCode       = config.guangtieIndexCode;
            camera->guangtieRegionIndexCode = config.guangtieRegionIndexCode;
            camera->guangtieRegionName      = config.guangtieRegionName;
            camera->guangtieProtocol        = config.guangtieProtocol;
            camera->guangtieStatusName      = config.guangtieStatusName;
            camera->guangtieStreamType      = config.guangtieStreamType;
            camera->guangtieTokenExpireAt   = config.guangtieTokenExpireAt;
            camera->guangtieLastRefreshAt   = config.guangtieLastRefreshAt;
            camera->guangtieGuardEnabled    = config.guangtieGuardEnabled;
        }
        if (source_type != MsgCameraType::MsgCameraTypeLocalVideo) {
            camera->url = logical_url;
        }
        // Update channel URL directly (inlined from CameraTaskMng::SetChannelUrl)
        channel_url_changed  = camera->channel_url_ != media_url;
        camera->channel_url_ = media_url;
        if (channel_url_changed) {
            std::lock_guard<std::mutex> attr_lock(camera->attr_mtx_);
            camera->cached_attr_ = {};
            camera->probed_error_.clear();
            camera->probed_status_.store(ChannelStatus::ChannelStatusOffline);
        }
        LOG_INFO("{}/{} Update", config.videoChannelId, config.channelName);
    }
    if (channel_url_changed) {
        ServiceRegistry::Instance().Get<ITaskChannel>().TaskChannelSetUrl(camera->videoChannelId, media_url);
    }
    if (decoder_changed) {
        if (auto channel =
                ServiceRegistry::Instance().Get<ITaskChannel>().GetChannelInst(camera->videoChannelId)) {
            channel->SetDecoderMode(camera->decoder);
        }
    }
    if (motion_gate_changed) {
        if (auto channel =
                ServiceRegistry::Instance().Get<ITaskChannel>().GetChannelInst(camera->videoChannelId)) {
            channel->SetMotionGateConfig(BuildMotionGateConfig(*camera));
        }
    }
    // Editing channel may have changed URL; trigger immediate probe to update status.
    ProbeCameraOnlineStatusNow(camera);
    if (!SaveConfig())
        return util::ErrorEnum::SysErr;
    return util::ErrorEnum::Success;
}

util::ErrorEnum CameraServiceImpl::Delete(const std::string& videoChannelId) {
    std::lock_guard<std::mutex> crud_lock(camera_crud_mtx_);
    LOG_INFO("Delete started for camera: {}", videoChannelId);

    // Fast lookup and remove (minimize lock scope)
    CameraEntityPtr target;
    bool need_remove_file = false;
    std::string file_to_remove;

    target = GetCamera(videoChannelId);
    if (!target) {
        LOG_INFO("Camera {} not found for deletion", videoChannelId);
        return util::ErrorEnum::CameraNotExist;
    }
    {
        // command_mtx_ is always acquired before mtx_. This matches Update()
        // and avoids a delete-vs-command ABBA deadlock.
        std::lock_guard<std::mutex> command_lock(target->command_mtx_);
        target->deleting_ = true;
        need_remove_file =
            (MsgCameraType::MsgCameraTypeLocalVideo == static_cast<MsgCameraType>(target->channelType));
        if (need_remove_file) {
            file_to_remove = target->url;  // Copy URL to avoid accessing object later
        }

        std::lock_guard<std::shared_mutex> lock(mtx_);
        auto it = std::find(cameras_.begin(), cameras_.end(), target);
        if (it == cameras_.end()) {
            return util::ErrorEnum::CameraNotExist;
        }
        LOG_INFO("Deleting camera: {}/{}", target->videoChannelId, target->channelName);
        cameras_.erase(it);
    }

    // Destroy channel tasks (stop algo tasks + channel task)
    DestroyCameraChannel(target);

    // Perform potentially slow file operations (lockless)
    if (need_remove_file) {
        LOG_INFO("Removing associated file: {}", file_to_remove);
        try {
            util::RemoveFile(file_to_remove);
            LOG_INFO("{}", "File removed successfully");
        } catch (const std::exception& e) {
            LOG_ERRO("File removal failed: {}", e.what());
        }
    }

    // Save config (thread-safe)
    if (!SaveConfig())
        return util::ErrorEnum::SysErr;
    if (static_cast<MsgCameraType>(target->channelType) == MsgCameraType::MsgCameraTypeOnvif &&
        ServiceRegistry::Instance().Has<IOnvifService>()) {
        try {
            ServiceRegistry::Instance().Get<IOnvifService>().Remove(target->url);
        } catch (const std::exception&) {
            LOG_WARN("{}", "ONVIF orphan configuration cleanup failed");
        }
    }
    LOG_INFO("Delete completed for camera: {}", videoChannelId);
    return util::ErrorEnum::Success;
}

std::vector<MsgCameraInfo> CameraServiceImpl::Query(const std::string& channelName, int channelStatus,
                                                    int pageNum, int pageSize, size_t& total,
                                                    const std::string& channelGroup,
                                                    const std::string& groupId) {
    std::vector<std::string> running_task_ids;
    std::shared_lock<std::shared_mutex> lock(mtx_);
    auto result = util::PaginationHelper::Paginate(
        cameras_.rbegin(), cameras_.rend(), pageNum, pageSize, total,
        [&](const auto& info_cfg) {
            if (!channelName.empty() && std::string::npos == info_cfg->channelName.find(channelName)) {
                return false;
            }
            if (!groupId.empty()) {
                const bool want_ungrouped = groupId == "__ungrouped__";
                if (want_ungrouped ? !info_cfg->groupId.empty() : info_cfg->groupId != groupId) {
                    return false;
                }
            } else if (!channelGroup.empty()) {
                const bool want_ungrouped = channelGroup == "__ungrouped__";
                if (want_ungrouped ? !info_cfg->channelGroup.empty()
                                   : info_cfg->channelGroup != channelGroup) {
                    return false;
                }
            }
            if (static_cast<ChannelStatus>(channelStatus) != ChannelStatus::ChannelStatusAll) {
                MsgCameraInfo info;
                info.channelType = static_cast<MsgCameraType>(info_cfg->channelType);
                ServiceRegistry::Instance().Get<ITaskChannel>().GetChannelAttr(info_cfg->videoChannelId,
                                                                               info);
                ApplySourceStatus(info, info_cfg);
                if (static_cast<ChannelStatus>(channelStatus) != info.channelStatus) {
                    return false;
                }
            }
            return true;
        },
        [&](const auto& info_cfg) {
            MsgCameraInfo info;
            info.videoChannelId = info_cfg->videoChannelId;
            info.channelCode    = info_cfg->channelCode;
            info.channelName    = info_cfg->channelName;
            info.channelType    = static_cast<MsgCameraType>(info_cfg->channelType);
            info.url            = info_cfg->url;
            info.decoder        = info_cfg->decoder;
            info.motionGateEnabled        = info_cfg->motionGateEnabled;
            info.motionGateMode           = info_cfg->motionGateMode;
            info.motionGateSensitivity    = info_cfg->motionGateSensitivity;
            info.motionGateMinAreaPercent = info_cfg->motionGateMinAreaPercent;
            info.motionGateHeartbeatSec   = info_cfg->motionGateHeartbeatSec;
            info.motionGateSampleInterval = info_cfg->motionGateSampleInterval;
            info.channelGroup            = info_cfg->channelGroup;
            info.groupId                 = info_cfg->groupId;
            info.guangtieIndexCode       = info_cfg->guangtieIndexCode;
            info.guangtieRegionIndexCode = info_cfg->guangtieRegionIndexCode;
            info.guangtieRegionName      = info_cfg->guangtieRegionName;
            info.guangtieProtocol        = info_cfg->guangtieProtocol;
            info.guangtieStatusName      = info_cfg->guangtieStatusName;
            info.guangtieStreamType      = info_cfg->guangtieStreamType;
            info.guangtieTokenExpireAt   = info_cfg->guangtieTokenExpireAt;
            info.guangtieLastRefreshAt   = info_cfg->guangtieLastRefreshAt;
            info.guangtieGuardEnabled    = info_cfg->guangtieGuardEnabled;

            // Get resolution and online status info
            ServiceRegistry::Instance().Get<ITaskChannel>().GetChannelAttr(info.videoChannelId, info);

            // If underlying stream has not started, use lightweight probe for status
            ApplySourceStatus(info, info_cfg);
            if (!info.statusReason.empty() && info.channelStatus == ChannelStatus::ChannelStatusOffline) {
                info.width = info.height = 0;
                info.fps                 = 0;
                info.codec.clear();
            }

            // Channel not started; fill resolution/encoding/fps from cached video attrs
            if (info.statusReason.empty() && (info.width == 0 || info.height == 0)) {
                MsgCameraAttr cached_attr;
                {
                    std::lock_guard<std::mutex> alock(info_cfg->attr_mtx_);
                    cached_attr = info_cfg->cached_attr_;
                }
                if (cached_attr.width > 0 && cached_attr.height > 0) {
                    info.width  = cached_attr.width;
                    info.height = cached_attr.height;
                    info.codec  = cached_attr.codec;
                    info.fps    = cached_attr.fps;
                }
            }

            // Build task list directly from CameraEntity tasks
            size_t total_task = 0;
            {
                std::shared_lock<std::shared_mutex> tlock(info_cfg->task_mtx_);
                total_task    = info_cfg->tasks_.size();
                info.taskList = util::PaginationHelper::PaginateKnownTotal(
                    info_cfg->tasks_.begin(), info_cfg->tasks_.end(), 1, 100, total_task,
                    [&](const auto& taskPtr) {
                        MsgCameraTask taskInfo;
                        taskInfo.taskId        = taskPtr->task_id_;
                        taskInfo.algorithmId   = taskPtr->algorithm_code_;
                        taskInfo.algorithmName = taskPtr->algorithm_name_;
                        taskInfo.scheduleName  = taskPtr->schedule_name_;
                        taskInfo.scheduleId    = taskPtr->schedule_id_;
                        taskInfo.enable        = taskPtr->is_enabled_;
                        taskInfo.status        = static_cast<int>(taskPtr->status_.load());
                        taskInfo.ready         = taskPtr->task_ && taskPtr->task_->IsReady();
                        if (taskInfo.enable &&
                            taskInfo.status == static_cast<int>(CameraTaskStatus::kInService)) {
                            running_task_ids.push_back(taskPtr->task_id_);
                        }
                        return taskInfo;
                    });
            }
            if (info.dataStatus != static_cast<int>(camera::AlgDemuxStatus::AlgDemuxReading)) {
                for (auto& task : info.taskList) {
                    task.status = DetermineTaskStatus(task.status, info.dataStatus, info.channelType);
                }
            }
            return info;
        });
    lock.unlock();
    // Flow status crosses service/lifecycle locks. Query it only after the
    // camera and task snapshots have released their locks.
    if (!running_task_ids.empty()) {
        const auto statuses = ServiceRegistry::Instance().Get<ITaskQuery>().GetTaskStatus(running_task_ids);
        for (const auto& status : statuses) {
            if (!HasTaskInitializationFailure(status))
                continue;
            for (auto& camera : result) {
                if (camera.videoChannelId != status.channelId)
                    continue;
                for (auto& task : camera.taskList) {
                    if (task.enable && task.algorithmId == status.algorithmId &&
                        task.status == static_cast<int>(CameraTaskStatus::kInService)) {
                        task.status = static_cast<int>(CameraTaskStatus::kAbnormal);
                    }
                }
            }
        }
    }
    return result;
}

// ============================================================
//  Camera group management
// ============================================================

namespace {
    ChannelStatus ResolveCameraStatus(const CameraEntityPtr& camera) {
        if (!ServiceRegistry::Instance().Has<ITaskChannel>()) {
            return camera->probed_status_.load();
        }
        MsgCameraInfo info;
        info.channelType = static_cast<MsgCameraType>(camera->channelType);
        ServiceRegistry::Instance().Get<ITaskChannel>().GetChannelAttr(camera->videoChannelId, info);
        ApplySourceStatus(info, camera);
        return info.channelStatus;
    }
}  // namespace

void CameraServiceImpl::LoadGroups() {
    auto path = (std::filesystem::path(cosmo::path::GetCfgPath(conf_file_path_)) / conf_group_file_name_).string();
    std::vector<CameraGroup> loaded;
    if (!cosmo::util::LoadStructFromJsonFile(path, loaded)) {
        LOG_WARN("Failed to load camera groups from {}", path);
    }

    std::vector<CameraGroup> valid;
    valid.reserve(loaded.size());
    std::unordered_set<std::string> ids;
    group_code_num_ = 0;
    for (auto& group : loaded) {
        group.name = NormalizeGroupName(group.name);
        if (group.id.empty() || group.name.empty() || !ids.insert(group.id).second) {
            continue;
        }
        group_code_num_ = std::max(group_code_num_, ParseGroupNumber(group.id));
        valid.push_back(std::move(group));
    }

    bool changed = valid.size() != loaded.size();
    std::unordered_set<std::string> known_ids;
    for (const auto& group : valid) {
        known_ids.insert(group.id);
    }
    for (auto& group : valid) {
        if (!group.parentId.empty() && known_ids.find(group.parentId) == known_ids.end()) {
            group.parentId.clear();
            changed = true;
        }
    }

    {
        std::lock_guard<std::mutex> crud_lock(camera_crud_mtx_);
        std::lock_guard<std::shared_mutex> lock(mtx_);

        // Migrate legacy cameras that only carry the denormalized channelGroup
        // name. Match root groups by name; create one when no match exists.
        for (auto& camera : cameras_) {
            if (!camera || !camera->groupId.empty() || camera->channelGroup.empty()) {
                continue;
            }
            const auto name = NormalizeGroupName(camera->channelGroup);
            auto existing   = std::find_if(valid.begin(), valid.end(), [&](const CameraGroup& group) {
                return group.parentId.empty() && group.name == name;
            });
            if (existing == valid.end()) {
                CameraGroup group;
                std::ostringstream id_stream;
                id_stream << 'G' << std::setw(kGroupIdWidth) << std::setfill('0')
                          << (++group_code_num_);
                group.id        = id_stream.str();
                group.name      = name;
                group.sortOrder = 0;
                group.createdAt = cosmo::util::GetMilliseconds();
                group.updatedAt = group.createdAt;
                for (auto& sibling : valid) {
                    if (sibling.parentId.empty()) {
                        group.sortOrder = std::max(group.sortOrder, sibling.sortOrder + 1);
                    }
                }
                valid.push_back(group);
                existing = std::prev(valid.end());
            }
            camera->groupId      = existing->id;
            camera->channelGroup = existing->name;
            changed              = true;
        }

        std::unordered_set<std::string> normalized_ids;
        for (auto& group : valid) {
            if (ParseGroupNumber(group.id) > 0) {
                std::ostringstream oss;
                oss << 'G' << std::setw(kGroupIdWidth) << std::setfill('0')
                    << ParseGroupNumber(group.id);
                group.id = oss.str();
            }
            normalized_ids.insert(group.id);
        }
        for (auto& camera : cameras_) {
            if (!camera || camera->groupId.empty()) {
                continue;
            }
            if (ParseGroupNumber(camera->groupId) > 0) {
                std::ostringstream oss;
                oss << 'G' << std::setw(kGroupIdWidth) << std::setfill('0')
                    << ParseGroupNumber(camera->groupId);
                camera->groupId = oss.str();
            }
            if (normalized_ids.find(camera->groupId) != normalized_ids.end()) {
                continue;
            }
            const auto name = NormalizeGroupName(camera->channelGroup);
            auto by_name    = std::find_if(valid.begin(), valid.end(), [&](const CameraGroup& group) {
                return group.parentId.empty() && group.name == name;
            });
            camera->groupId = by_name == valid.end() ? "" : by_name->id;
            if (camera->groupId.empty()) {
                camera->channelGroup.clear();
            }
            changed = true;
        }
        groups_ = std::move(valid);
    }

    if (changed) {
        SaveGroups();
        SaveConfig();
    }
    LOG_INFO("Loaded {} camera groups", groups_.size());
}

bool CameraServiceImpl::SaveGroups() {
    std::vector<CameraGroup> snapshot;
    {
        std::shared_lock<std::shared_mutex> lock(group_mtx_);
        snapshot = groups_;
    }
    auto path = (std::filesystem::path(cosmo::path::GetCfgPath(conf_file_path_)) / conf_group_file_name_).string();
    if (!cosmo::util::SaveStructToJsonFile(path, snapshot)) {
        LOG_WARN("Failed to save camera groups to {}", path);
        return false;
    }
    return true;
}

CameraGroup* CameraServiceImpl::FindGroupLocked(const std::string& groupId) {
    auto it = std::find_if(groups_.begin(), groups_.end(),
                           [&](const CameraGroup& group) { return group.id == groupId; });
    return it == groups_.end() ? nullptr : &*it;
}

const CameraGroup* CameraServiceImpl::FindGroupLocked(const std::string& groupId) const {
    auto it = std::find_if(groups_.begin(), groups_.end(),
                           [&](const CameraGroup& group) { return group.id == groupId; });
    return it == groups_.end() ? nullptr : &*it;
}

bool CameraServiceImpl::GroupNameExistsLocked(const std::string& name, const std::string& parentId,
                                              const std::string& excludeId) const {
    return std::any_of(groups_.begin(), groups_.end(), [&](const CameraGroup& group) {
        return group.id != excludeId && group.parentId == parentId && group.name == name;
    });
}

bool CameraServiceImpl::IsDescendantLocked(const std::string& candidateId,
                                           const std::string& ancestorId) const {
    std::string current = candidateId;
    std::unordered_set<std::string> visited;
    while (!current.empty()) {
        if (current == ancestorId) {
            return true;
        }
        if (!visited.insert(current).second) {
            return false;  // Corrupt parent cycle: treat as non-descendant, callers still reject self.
        }
        const auto* group = FindGroupLocked(current);
        if (!group) {
            return false;
        }
        current = group->parentId;
    }
    return false;
}

util::ErrorEnum CameraServiceImpl::ListGroups(std::vector<CameraGroupNode>& groups,
                                              CameraGroupUnassignedCounts& unassigned) {
    std::shared_lock<std::shared_mutex> group_lock(group_mtx_);
    std::shared_lock<std::shared_mutex> lock(mtx_);

    groups.clear();
    groups.reserve(groups_.size());
    for (const auto& group : groups_) {
        CameraGroupNode node;
        static_cast<CameraGroup&>(node) = group;
        groups.push_back(std::move(node));
    }

    std::unordered_map<std::string, size_t> index;
    for (size_t i = 0; i < groups.size(); ++i) {
        index[groups[i].id] = i;
    }

    unassigned = {};
    for (const auto& camera : cameras_) {
        if (!camera) {
            continue;
        }
        const bool online = ResolveCameraStatus(camera) != ChannelStatus::ChannelStatusOffline;
        if (camera->groupId.empty()) {
            ++unassigned.total;
            online ? ++unassigned.online : ++unassigned.offline;
            continue;
        }
        auto it = index.find(camera->groupId);
        if (it == index.end()) {
            ++unassigned.total;
            online ? ++unassigned.online : ++unassigned.offline;
            continue;
        }
        auto& node = groups[it->second];
        ++node.total;
        online ? ++node.online : ++node.offline;
    }

    std::sort(groups.begin(), groups.end(), [](const CameraGroupNode& a, const CameraGroupNode& b) {
        if (a.parentId != b.parentId) {
            return a.parentId < b.parentId;
        }
        if (a.sortOrder != b.sortOrder) {
            return a.sortOrder < b.sortOrder;
        }
        return a.name < b.name;
    });
    return util::ErrorEnum::Success;
}

util::ErrorEnum CameraServiceImpl::AddGroup(CameraGroup& group) {
    group.name = NormalizeGroupName(group.name);
    if (group.name.empty() || group.name.size() > kGroupNameMaxLength) {
        return util::ErrorEnum::InvalidParam;
    }

    std::lock_guard<std::mutex> crud_lock(camera_crud_mtx_);
    {
        std::lock_guard<std::shared_mutex> lock(group_mtx_);
        if (!group.parentId.empty() && FindGroupLocked(group.parentId) == nullptr) {
            return util::ErrorEnum::IDNotExist;
        }
        if (GroupNameExistsLocked(group.name, group.parentId, "")) {
            return util::ErrorEnum::IDExist;
        }
        if (group.sortOrder <= 0) {
            group.sortOrder = 1;
            for (const auto& sibling : groups_) {
                if (sibling.parentId == group.parentId) {
                    group.sortOrder = std::max(group.sortOrder, sibling.sortOrder + 1);
                }
            }
        }
        std::ostringstream oss;
        oss << 'G' << std::setw(kGroupIdWidth) << std::setfill('0') << (++group_code_num_);
        group.id        = oss.str();
        group.createdAt = cosmo::util::GetMilliseconds();
        group.updatedAt = group.createdAt;
        groups_.push_back(group);
    }
    return SaveGroups() ? util::ErrorEnum::Success : util::ErrorEnum::SysErr;
}

util::ErrorEnum CameraServiceImpl::UpdateGroup(const CameraGroup& input) {
    CameraGroup updated = input;
    updated.name        = NormalizeGroupName(updated.name);
    if (updated.id.empty() || updated.name.empty() || updated.name.size() > kGroupNameMaxLength) {
        return util::ErrorEnum::InvalidParam;
    }

    std::lock_guard<std::mutex> crud_lock(camera_crud_mtx_);
    bool rename     = false;
    std::string old_name;
    {
        std::lock_guard<std::shared_mutex> group_lock(group_mtx_);
        auto* existing = FindGroupLocked(updated.id);
        if (!existing) {
            return util::ErrorEnum::IDNotExist;
        }
        if (!updated.parentId.empty()) {
            if (updated.parentId == updated.id || FindGroupLocked(updated.parentId) == nullptr ||
                IsDescendantLocked(updated.parentId, updated.id)) {
                return util::ErrorEnum::InvalidParam;
            }
        }
        if (GroupNameExistsLocked(updated.name, updated.parentId, updated.id)) {
            return util::ErrorEnum::IDExist;
        }
        rename   = existing->name != updated.name;
        old_name = existing->name;
        existing->name      = updated.name;
        existing->parentId  = updated.parentId;
        if (updated.sortOrder >= 0) {
            existing->sortOrder = updated.sortOrder;
        }
        existing->updatedAt = cosmo::util::GetMilliseconds();

        if (rename) {
            std::lock_guard<std::shared_mutex> lock(mtx_);
            for (auto& camera : cameras_) {
                if (camera && camera->groupId == updated.id) {
                    camera->channelGroup = updated.name;
                }
            }
        }
    }
    if (!SaveGroups()) {
        return util::ErrorEnum::SysErr;
    }
    if (rename && !SaveConfig()) {
        return util::ErrorEnum::SysErr;
    }
    return util::ErrorEnum::Success;
}

util::ErrorEnum CameraServiceImpl::DeleteGroup(const std::string& groupId, bool moveContents) {
    if (groupId.empty()) {
        return util::ErrorEnum::InvalidParam;
    }

    std::lock_guard<std::mutex> crud_lock(camera_crud_mtx_);
    {
        std::lock_guard<std::shared_mutex> group_lock(group_mtx_);
        auto* target = FindGroupLocked(groupId);
        if (!target) {
            return util::ErrorEnum::IDNotExist;
        }

        bool has_children = std::any_of(groups_.begin(), groups_.end(),
                                        [&](const CameraGroup& group) { return group.parentId == groupId; });
        bool has_cameras = false;
        {
            std::shared_lock<std::shared_mutex> lock(mtx_);
            has_cameras = std::any_of(cameras_.begin(), cameras_.end(),
                                      [&](const CameraEntityPtr& camera) {
                                          return camera && camera->groupId == groupId;
                                      });
        }
        if (!moveContents && (has_children || has_cameras)) {
            return util::ErrorEnum::InvalidParam;
        }

        const std::string parent_id = target->parentId;
        for (auto& group : groups_) {
            if (group.parentId == groupId) {
                group.parentId  = parent_id;
                group.updatedAt = cosmo::util::GetMilliseconds();
            }
        }
        {
            std::unique_lock<std::shared_mutex> lock(mtx_);
            for (auto& camera : cameras_) {
                if (camera && camera->groupId == groupId) {
                    camera->groupId.clear();
                    camera->channelGroup.clear();
                }
            }
        }
        groups_.erase(std::remove_if(groups_.begin(), groups_.end(),
                                     [&](const CameraGroup& group) { return group.id == groupId; }),
                      groups_.end());
    }
    if (!SaveGroups()) {
        return util::ErrorEnum::SysErr;
    }
    if (!SaveConfig()) {
        return util::ErrorEnum::SysErr;
    }
    return util::ErrorEnum::Success;
}

util::ErrorEnum CameraServiceImpl::AssignCameras(const std::vector<std::string>& cameraIds,
                                                 const std::string& groupId) {
    std::string groupName;
    std::lock_guard<std::mutex> crud_lock(camera_crud_mtx_);
    {
        std::shared_lock<std::shared_mutex> group_lock(group_mtx_);
        if (!groupId.empty()) {
            const auto* group = FindGroupLocked(groupId);
            if (!group) {
                return util::ErrorEnum::IDNotExist;
            }
            groupName = group->name;
        }
    }

    bool changed = false;
    {
        std::unique_lock<std::shared_mutex> lock(mtx_);
        for (const auto& cameraId : cameraIds) {
            auto it = std::find_if(cameras_.begin(), cameras_.end(),
                                   [&](const CameraEntityPtr& camera) {
                                       return camera && camera->videoChannelId == cameraId;
                                   });
            if (it == cameras_.end()) {
                continue;
            }
            (*it)->groupId      = groupId;
            (*it)->channelGroup = groupName;
            changed             = true;
        }
    }
    if (!changed) {
        return util::ErrorEnum::CameraNotExist;
    }
    return SaveConfig() ? util::ErrorEnum::Success : util::ErrorEnum::SysErr;
}

util::ErrorEnum CameraServiceImpl::SortGroups(const std::vector<CameraGroup>& groups) {
    std::lock_guard<std::mutex> crud_lock(camera_crud_mtx_);
    {
        std::lock_guard<std::shared_mutex> lock(group_mtx_);
        for (const auto& input : groups) {
            auto* existing = FindGroupLocked(input.id);
            if (!existing) {
                return util::ErrorEnum::IDNotExist;
            }
        }
        for (const auto& input : groups) {
            auto* existing = FindGroupLocked(input.id);
            existing->sortOrder = input.sortOrder;
            existing->updatedAt = cosmo::util::GetMilliseconds();
        }
    }
    return SaveGroups() ? util::ErrorEnum::Success : util::ErrorEnum::SysErr;
}

}  // namespace cosmo::service
