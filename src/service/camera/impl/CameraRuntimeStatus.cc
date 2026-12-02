#include <algorithm>
#include <cmath>
#include <limits>
#include <shared_mutex>
#include <unordered_map>

#include "service/camera/impl/CameraServiceImpl.h"
#include "service/detail/ServiceRegistry.h"
#include "service/event/IAlarmRecordService.h"
#include "service/task/ITaskChannel.h"
#include "service/task/ITaskQuery.h"
#include "util/ErrorCode.h"
#include "util/Log.h"
#include "util/TimeUtil.h"

namespace cosmo::service {

namespace {

    constexpr int64_t kDecodeStallMs      = 5000;
    constexpr double kQueueAttentionDepth = 2.0;
    constexpr double kDiscardAttentionFps = 0.5;

    bool IsHealthyActionStatus(util::ErrorEnum status) {
        return status == util::ErrorEnum::Success || status == util::ErrorEnum::ActionReady ||
               status == util::ErrorEnum::ActionStart;
    }

    bool IsDemuxFailure(int data_status) {
        return data_status == static_cast<int>(camera::AlgDemuxStatus::AlgDemuxOpenFailed) ||
               data_status == static_cast<int>(camera::AlgDemuxStatus::AlgDemuxReadFailed) ||
               data_status == static_cast<int>(camera::AlgDemuxStatus::AlgDemuxInvalidUrl) ||
               data_status == static_cast<int>(camera::AlgDemuxStatus::AlgDemuxOpenUnauthorized);
    }

    std::string AccessReason(const MsgCameraInfo& info) {
        if (!info.statusReason.empty()) {
            return info.statusReason;
        }
        switch (info.channelStatus) {
            case ChannelStatus::ChannelStatusOnline:
                return "stream_online";
            case ChannelStatus::ChannelStatusUnauthorized:
                return "authentication_failed";
            case ChannelStatus::ChannelStatusResolusionUnSupport:
                return "resolution_unsupported";
            case ChannelStatus::ChannelStatusOffline:
            default:
                return IsDemuxFailure(info.dataStatus) ? "stream_unavailable" : "stream_offline";
        }
    }

    CameraRuntimeStage AccessStage(const MsgCameraInfo& info) {
        CameraRuntimeStage stage;
        stage.reason = AccessReason(info);
        switch (info.channelStatus) {
            case ChannelStatus::ChannelStatusOnline:
                stage.state = "online";
                break;
            case ChannelStatus::ChannelStatusUnauthorized:
                stage.state = "auth_failed";
                break;
            case ChannelStatus::ChannelStatusResolusionUnSupport:
                stage.state = "unsupported";
                break;
            case ChannelStatus::ChannelStatusOffline:
            default:
                stage.state = "offline";
                break;
        }
        return stage;
    }

    CameraRuntimeStage DecodeStage(const MsgCameraInfo& info, int64_t frame_age_ms) {
        CameraRuntimeStage stage;
        if ((info.channelType == MsgCameraType::MsgCameraTypeVod ||
             info.channelType == MsgCameraType::MsgCameraTypeLocalVideo) &&
            info.dataStatus == static_cast<int>(camera::AlgDemuxStatus::AlgDemuxReadEnd)) {
            stage.state  = "ended";
            stage.reason = "read_end";
            return stage;
        }
        if (info.channelStatus != ChannelStatus::ChannelStatusOnline) {
            stage.state  = "blocked";
            stage.reason = "access_not_online";
            return stage;
        }
        if (IsDemuxFailure(info.dataStatus)) {
            stage.state  = "failed";
            stage.reason = "stream_decode_failed";
            return stage;
        }
        if (frame_age_ms >= 0 && frame_age_ms <= kDecodeStallMs) {
            stage.state  = "flowing";
            stage.reason = "frames_arriving";
            return stage;
        }
        if (frame_age_ms > kDecodeStallMs) {
            stage.state  = "stalled";
            stage.reason = "no_frame_timeout";
            return stage;
        }
        stage.state  = "starting";
        stage.reason = "awaiting_first_frame";
        return stage;
    }

    double AverageDurationMs(const std::vector<util::DurationStatInfo>& durations, bool& failed) {
        double average = 0.0;
        for (const auto& duration : durations) {
            if (duration.count <= 0) {
                continue;
            }
            const double ms =
                static_cast<double>(duration.duration_ns) / static_cast<double>(duration.count) / 1000000.0;
            average = std::max(average, ms);
            if (duration.stop_time < duration.start_time) {
                failed = true;
            }
        }
        return average;
    }

    CameraRuntimeTaskStatus BuildTaskStatus(const MsgCameraTask& task, const TaskStatus* runtime) {
        CameraRuntimeTaskStatus out;
        out.taskId        = task.taskId;
        out.algorithmId   = task.algorithmId;
        out.algorithmName = task.algorithmName;
        out.enabled       = task.enable != 0;
        out.ready         = task.ready;
        out.runtimeState  = !task.enable && task.status == static_cast<int>(CameraTaskStatus::kStop)
                                ? "stopped"
                            : task.status == static_cast<int>(CameraTaskStatus::kInService)
                                ? (task.ready ? "running" : "starting")
                            : task.status == static_cast<int>(CameraTaskStatus::kAbnormal) ? "failed"
                            : task.status == static_cast<int>(CameraTaskStatus::kPause)    ? "scheduled"
                                                                                           : "stopped";
        if (runtime == nullptr) {
            return out;
        }

        double period_seconds = 30.0;
        bool duration_failed  = false;
        for (const auto& queue : runtime->queStatus) {
            out.queueDepth = std::max(out.queueDepth, static_cast<uint64_t>(queue.queueStatus.queLength));
            const auto period_ms = queue.queueStatus.periodMs;
            if (period_ms > 0) {
                period_seconds = static_cast<double>(period_ms) / 1000.0;
            }
            out.processFps += static_cast<double>(queue.queueStatus.processCountPeriod) / period_seconds;
            out.discardFps += static_cast<double>(queue.queueStatus.discardCountPeriod) / period_seconds;
            out.averageNodeDurationMs =
                std::max(out.averageNodeDurationMs, AverageDurationMs(queue.durationInfos, duration_failed));
            if (!IsHealthyActionStatus(queue.actionStatus)) {
                ++out.failedNodes;
            }
        }
        // ActionRuntimeSon::fps is the requested FPS, and negative requests use
        // kFpsCtrlMaxFps (1,000,000) as an "unlimited" sentinel.  It is not a
        // measured rate.  Report the queue's processed-frame rate instead.
        out.fps = out.processFps;
        return out;
    }

    double MaxValue(double current, double value) {
        return std::max(current, value);
    }

    void FinalizeRuntimeStatus(const MsgCameraInfo& info,
                               const std::unordered_map<std::string, TaskStatus>& statuses,
                               const std::unordered_map<std::string, AlarmLatestEvent>& alarms,
                               int64_t sampled_at_ms, CameraRuntimeStatus& out) {
        out.videoChannelId = info.videoChannelId;
        out.channelName    = info.channelName;
        out.groupId        = info.groupId;
        out.groupName      = info.channelGroup;
        out.channelType    = static_cast<int>(info.channelType);
        out.decoder        = info.decoder;
        out.decoderBackend = info.decoderBackend;
        out.width          = info.width;
        out.height         = info.height;
        out.codec          = info.codec;
        out.sampledAtMs    = sampled_at_ms;
        out.access         = AccessStage(info);

        const int64_t frame_age =
            info.lastFrameTimeMs > 0 ? std::max<int64_t>(0, sampled_at_ms - info.lastFrameTimeMs) : -1;
        out.metrics.sourceFps      = info.fps;
        out.metrics.lastFrameAgeMs = frame_age;
        out.metrics.reconnectCount = info.reconnectCount;
        out.decode                 = DecodeStage(info, frame_age);

        int enabled_tasks = 0;
        int active_tasks  = 0;
        int failed_tasks  = 0;
        for (const auto& task : info.taskList) {
            const auto key =
                task.taskId.empty() ? (info.videoChannelId + '\x1f' + task.algorithmId) : task.taskId;
            const auto it    = statuses.find(key);
            auto task_status = BuildTaskStatus(task, it == statuses.end() ? nullptr : &it->second);
            if (task_status.enabled) {
                ++enabled_tasks;
            }
            if (task_status.runtimeState == "running") {
                ++active_tasks;
            }
            if (task_status.runtimeState == "failed") {
                ++failed_tasks;
            }
            out.metrics.inferenceFps = MaxValue(out.metrics.inferenceFps, task_status.fps);
            out.metrics.queueDepth   = std::max(out.metrics.queueDepth, task_status.queueDepth);
            out.metrics.processFps += task_status.processFps;
            out.metrics.discardFps += task_status.discardFps;
            out.metrics.averageNodeDurationMs =
                MaxValue(out.metrics.averageNodeDurationMs, task_status.averageNodeDurationMs);
            out.metrics.failedNodes += task_status.failedNodes;
            out.tasks.push_back(std::move(task_status));
        }

        CameraRuntimeStage inference;
        if (info.taskList.empty()) {
            inference.state  = "idle";
            inference.reason = "no_tasks";
        } else if (failed_tasks > 0) {
            inference.state  = "failed";
            inference.reason = "task_failed";
        } else if (out.metrics.failedNodes > 0) {
            const bool still_producing =
                active_tasks > 0 && (out.metrics.inferenceFps > 0.0 || out.metrics.processFps > 0.0);
            inference.state  = still_producing ? "degraded" : "failed";
            inference.reason = "node_failed";
        } else if (enabled_tasks == 0) {
            inference.state  = "inactive";
            inference.reason = "all_tasks_disabled";
        } else if (active_tasks == 0) {
            inference.state  = "starting";
            inference.reason = "tasks_not_running";
        } else if (static_cast<double>(out.metrics.queueDepth) > kQueueAttentionDepth ||
                   out.metrics.discardFps > kDiscardAttentionFps) {
            inference.state  = "degraded";
            inference.reason = "queue_backpressure";
        } else {
            inference.state  = "running";
            inference.reason = "inference_active";
        }
        out.inference = std::move(inference);

        CameraRuntimeStage patrol;
        const auto alarm_it = alarms.find(info.videoChannelId);
        if (alarm_it != alarms.end()) {
            out.lastAlarm.eventId       = alarm_it->second.eventId;
            out.lastAlarm.timestamp     = alarm_it->second.timestamp;
            out.lastAlarm.category      = alarm_it->second.category;
            out.lastAlarm.algorithmCode = alarm_it->second.algorithmCode;
        }
        if (info.taskList.empty()) {
            patrol.state  = "idle";
            patrol.reason = "no_tasks";
        } else if (failed_tasks > 0) {
            patrol.state  = "failed";
            patrol.reason = "task_failed";
        } else if (active_tasks > 0) {
            patrol.state  = "active";
            patrol.reason = out.lastAlarm.eventId.empty() ? "no_recent_alarm" : "recent_alarm";
        } else if (enabled_tasks > 0) {
            patrol.state  = "inactive";
            patrol.reason = "tasks_not_running";
        } else {
            patrol.state  = "inactive";
            patrol.reason = "all_tasks_disabled";
        }
        out.patrol = std::move(patrol);

        // A camera with no bound tasks is idle, not in error, even when its
        // stream is offline: nobody is asking it to decode or analyse yet.
        // Offline access only becomes an error once a task depends on it.
        if (out.patrol.state == "idle" && out.inference.state == "idle") {
            out.overall = "idle";
        } else if (out.access.state == "offline" || out.access.state == "auth_failed" ||
                   out.access.state == "unsupported" || out.inference.state == "failed" ||
                   out.patrol.state == "failed") {
            out.overall = "error";
        } else if (out.decode.state == "stalled" || out.decode.state == "failed" ||
                   out.inference.state == "degraded" || out.inference.state == "starting" ||
                   out.patrol.state == "inactive") {
            out.overall = "attention";
        } else if (out.decode.state == "idle" && out.inference.state == "idle") {
            out.overall = "idle";
        } else {
            out.overall = "healthy";
        }
    }

    void ApplyDirectSourceStatus(MsgCameraInfo& info, const CameraEntityPtr& camera) {
        if (IsDemuxFailure(info.dataStatus)) {
            info.channelStatus = ChannelStatus::ChannelStatusOffline;
            if (info.statusReason.empty()) {
                info.statusReason = AccessReason(info);
            }
        }
        if (!info.statusReason.empty() || info.channelStatus == ChannelStatus::ChannelStatusOffline) {
            std::lock_guard<std::mutex> lock(camera->attr_mtx_);
            if (info.channelStatus == ChannelStatus::ChannelStatusOffline &&
                !IsDemuxFailure(info.dataStatus) &&
                (info.dataStatus == static_cast<int>(camera::AlgDemuxStatus::AlgDemuxInit) ||
                 info.dataStatus == static_cast<int>(camera::AlgDemuxStatus::AlgDemuxClosed))) {
                info.channelStatus = camera->probed_status_.load();
                if (info.channelStatus != ChannelStatus::ChannelStatusOnline) {
                    info.statusReason = camera->probed_error_;
                }
            }
        }
        if (info.statusReason.empty()) {
            info.statusReason = AccessReason(info);
        }
    }

    MsgCameraInfo DirectCameraInfo(const CameraEntityPtr& camera) {
        MsgCameraInfo info;
        info.videoChannelId          = camera->videoChannelId;
        info.channelCode             = camera->channelCode;
        info.channelName             = camera->channelName;
        info.channelType             = static_cast<MsgCameraType>(camera->channelType);
        info.url                     = camera->url;
        info.decoder                 = camera->decoder;
        info.channelGroup            = camera->channelGroup;
        info.groupId                 = camera->groupId;
        info.guangtieIndexCode       = camera->guangtieIndexCode;
        info.guangtieRegionIndexCode = camera->guangtieRegionIndexCode;
        info.guangtieRegionName      = camera->guangtieRegionName;
        info.guangtieProtocol        = camera->guangtieProtocol;
        info.guangtieStatusName      = camera->guangtieStatusName;
        info.guangtieStreamType      = camera->guangtieStreamType;
        info.guangtieTokenExpireAt   = camera->guangtieTokenExpireAt;
        info.guangtieLastRefreshAt   = camera->guangtieLastRefreshAt;
        info.guangtieGuardEnabled    = camera->guangtieGuardEnabled;
        if (ServiceRegistry::Instance().Has<ITaskChannel>()) {
            ServiceRegistry::Instance().Get<ITaskChannel>().GetChannelAttr(camera->videoChannelId, info);
        }
        ApplyDirectSourceStatus(info, camera);
        if (info.channelStatus == ChannelStatus::ChannelStatusOffline) {
            info.width = info.height = 0;
            info.fps                 = 0;
            info.codec.clear();
        }
        if (info.width <= 0 || info.height <= 0) {
            std::lock_guard<std::mutex> lock(camera->attr_mtx_);
            if (camera->cached_attr_.width > 0 && camera->cached_attr_.height > 0) {
                info.width  = camera->cached_attr_.width;
                info.height = camera->cached_attr_.height;
                info.codec  = camera->cached_attr_.codec;
                info.fps    = camera->cached_attr_.fps;
            }
        }
        std::shared_lock<std::shared_mutex> lock(camera->task_mtx_);
        info.taskList.reserve(camera->tasks_.size());
        for (const auto& task : camera->tasks_) {
            MsgCameraTask item;
            item.taskId        = task->task_id_;
            item.algorithmId   = task->algorithm_code_;
            item.algorithmName = task->algorithm_name_;
            item.scheduleId    = task->schedule_id_;
            item.scheduleName  = task->schedule_name_;
            item.enable        = task->is_enabled_.load(std::memory_order_acquire) ? 1 : 0;
            item.status        = static_cast<int>(task->status_.load(std::memory_order_acquire));
            item.ready         = task->task_ && task->task_->IsReady();
            info.taskList.push_back(std::move(item));
        }
        return info;
    }

    std::vector<std::string> RunningTaskIds(const std::vector<MsgCameraInfo>& cameras) {
        std::vector<std::string> task_ids;
        for (const auto& camera : cameras) {
            for (const auto& task : camera.taskList) {
                if (task.enable && task.status == static_cast<int>(CameraTaskStatus::kInService) &&
                    !task.taskId.empty()) {
                    task_ids.push_back(task.taskId);
                }
            }
        }
        return task_ids;
    }

    std::unordered_map<std::string, TaskStatus> QueryTaskStatuses(const std::vector<MsgCameraInfo>& cameras) {
        std::unordered_map<std::string, TaskStatus> result;
        if (!ServiceRegistry::Instance().Has<ITaskQuery>()) {
            return result;
        }
        const auto task_ids = RunningTaskIds(cameras);
        if (task_ids.empty()) {
            return result;
        }
        auto statuses = ServiceRegistry::Instance().Get<ITaskQuery>().GetTaskStatus(task_ids, 30);
        result.reserve(statuses.size());
        for (auto& status : statuses) {
            if (!status.taskId.empty()) {
                result.emplace(status.taskId, std::move(status));
            }
        }
        return result;
    }

    std::unordered_map<std::string, AlarmLatestEvent> QueryLatestAlarms(
        const std::vector<MsgCameraInfo>& cameras) {
        if (!ServiceRegistry::Instance().Has<IAlarmRecordService>()) {
            return {};
        }
        std::vector<std::string> ids;
        ids.reserve(cameras.size());
        for (const auto& camera : cameras) {
            ids.push_back(camera.videoChannelId);
        }
        if (ids.empty()) {
            return {};
        }
        return ServiceRegistry::Instance().Get<IAlarmRecordService>().QueryLatestByCameraIds(ids);
    }

}  // namespace

util::ErrorEnum CameraServiceImpl::GetRuntimeStatus(const std::string& videoChannelId,
                                                    CameraRuntimeStatus& status) {
    if (videoChannelId.empty()) {
        return util::ErrorEnum::InvalidParam;
    }
    auto camera = GetCamera(videoChannelId);
    if (!camera) {
        return util::ErrorEnum::CameraNotExist;
    }
    const auto info    = DirectCameraInfo(camera);
    const auto sampled = util::GetMilliseconds();
    auto statuses      = QueryTaskStatuses({info});
    auto alarms        = QueryLatestAlarms({info});
    FinalizeRuntimeStatus(info, statuses, alarms, sampled, status);
    return util::ErrorEnum::Success;
}

util::ErrorEnum CameraServiceImpl::GetRuntimeStatusPage(const std::string& channelName, int channelStatus,
                                                        int pageNum, int pageSize, size_t& total,
                                                        const std::string& channelGroup,
                                                        const std::string& groupId,
                                                        std::vector<CameraRuntimeStatus>& rows) {
    auto cameras       = Query(channelName, channelStatus, pageNum, pageSize, total, channelGroup, groupId);
    const auto sampled = util::GetMilliseconds();
    auto statuses      = QueryTaskStatuses(cameras);
    auto alarms        = QueryLatestAlarms(cameras);
    rows.reserve(cameras.size());
    for (const auto& camera : cameras) {
        CameraRuntimeStatus status;
        FinalizeRuntimeStatus(camera, statuses, alarms, sampled, status);
        rows.push_back(std::move(status));
    }
    return util::ErrorEnum::Success;
}

}  // namespace cosmo::service
