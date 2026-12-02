// AlgChannelDemuxStream.cc — Stream management for AlgChannelDemux.
// Split from AlgChannelDemux.cc to reduce file size (DEBT-007).

#include "flow/channel/AlgChannelDemux.h"

#include <algorithm>
#include <random>

#include "service/camera/StreamSlotManager.h"
#include "service/detail/ServiceRegistry.h"
#include "service/event/IEventNotifier.h"
#include "service/onvif/IOnvifService.h"
#include "service/system/IConfigReadService.h"
#include "service/task/ITaskChannel.h"
#include "util/Log.h"
#include "util/ProcessShutdown.h"
#include "util/TimeUtil.h"
#include "util/TimingConstants.h"
#include "util/dto/ActionCodes.h"
#include "util/dto/CameraMsgTypes.h"

static constexpr const char* kTag = "ChannelDemux ";
namespace chrono                  = std::chrono;
namespace cosmo {

namespace {
    constexpr int64_t kDataActiveTimeoutMs = 3000;
}  // namespace

void AlgChannelDemux::NotifyOnInfo() {
    if (!service::ServiceRegistry::Instance().Get<service::IConfigReadService>().IsNetworkModel()) {
        return;
    }

    auto tasks =
        service::ServiceRegistry::Instance().Get<cosmo::service::ITaskChannel>().GetChannelTasks(channel_id_);
    CMsgOnInfoReq req;
    CMsgonInfoRsp rsp;
    auto encType              = demuxer_.GetEncodeType();
    auto fps                  = demuxer_.GetFPS();
    auto width                = demuxer_.GetWidth();
    auto height               = demuxer_.GetHeight();
    std::string strFps        = std::to_string(fps);
    std::string resolution    = std::to_string(width) + "*" + std::to_string(height);
    std::string videoEncoding = "unknown";
    if (encType == media::VideoCodecType::kH264) {
        videoEncoding = "H.264";
    } else if (encType == media::VideoCodecType::kH265) {
        videoEncoding = "H.265";
    } else if (encType == media::VideoCodecType::kMjpeg) {
        videoEncoding = "MJPEG";
    }

    for (const auto& task : tasks) {
        CMsgOnInfoDetail detail;
        detail.taskId         = task;
        detail.videoChannelId = channel_id_;

        detail.resolution    = resolution;
        detail.videoEncoding = videoEncoding;
        detail.fps           = strFps;
        req.details.push_back(detail);
    }
    LOG_INFO("{}:{} OnInfo", kTag, channel_id_);
    service::ServiceRegistry::Instance().Get<cosmo::service::IEventNotifier>().NotifyInfo(req, rsp);
}

void AlgChannelDemux::SetStatusInfo(service::camera::AlgDemuxStatus status) {
    if (status != status_.status) {
        auto now = chrono::steady_clock::now();
        LOG_INFO("{}{} read {} From {} To {} Cost {} ms", kTag, channel_id_, url_,
                 StatusString(status_.status), StatusString(status),
                 chrono::duration_cast<chrono::milliseconds>(now - status_.timePoint).count());
        status_.status    = status;
        status_.timePoint = now;
    }
}

void AlgChannelDemux::RequestUrl() {
    if (!is_running_.load() || util::ProcessShutdown::Requested())
        return;
    if (url_.rfind("onvif://", 0) == 0)
        return;
    if (!service::ServiceRegistry::Instance().Get<service::IConfigReadService>().IsNetworkModel()) {
        return;
    }

    CMsgGetVideoPlayReq getVideoReq;
    CMsgGetVideoPlayRsp getVideoRsp;
    if (poll_channel_id_.empty()) {
        getVideoReq.videoChannelId = channel_id_;
    } else {
        getVideoReq.videoChannelId = poll_channel_id_;
    }
    if (!service::ServiceRegistry::Instance().Get<cosmo::service::IEventNotifier>().GetVideoPlayUrl(
            getVideoReq, getVideoRsp)) {
        LOG_WARN("{}{} GetVideoPlay Failed", kTag, channel_id_);
    } else {
        LOG_INFO("{}{} GetVideoPlay OK", kTag, channel_id_);
        SetUrl(getVideoRsp.resData.streamUrl);
    }
}

std::string AlgChannelDemux::StatusString(service::camera::AlgDemuxStatus status) {
    switch (status) {
        case service::camera::AlgDemuxStatus::AlgDemuxInit:
            return "Init";
        case service::camera::AlgDemuxStatus::AlgDemuxInvalidUrl:
            return "InvalidUrl";
        case service::camera::AlgDemuxStatus::AlgDemuxOpened:
            return "Opened";
        case service::camera::AlgDemuxStatus::AlgDemuxOpenFailed:
            return "OpenFailed";
        case service::camera::AlgDemuxStatus::AlgDemuxOpenUnauthorized:
            return "Unauthorized";
        case service::camera::AlgDemuxStatus::AlgDemuxReading:
            return "Reading";
        case service::camera::AlgDemuxStatus::AlgDemuxReadEnd:
            return "ReadEnd";
        case service::camera::AlgDemuxStatus::AlgDemuxReadFailed:
            return "ReadFailed";
        case service::camera::AlgDemuxStatus::AlgDemuxClosed:
            return "Closed";
        default:
            return "Unknow";
    }
}

bool AlgChannelDemux::GetAttr(MsgCameraAttr& attr) {
    attr.width  = demuxer_.GetWidth();
    attr.height = demuxer_.GetHeight();
    attr.fps    = demuxer_.GetFPS();
    auto codec  = demuxer_.GetEncodeType();
    if (media::VideoCodecType::kH265 == codec) {
        attr.codec = "H265";
    } else if (media::VideoCodecType::kH264 == codec) {
        attr.codec = "H264";
    } else if (media::VideoCodecType::kMjpeg == codec) {
        attr.codec = "MJPEG";
    } else {
        attr.codec = "";
    }

    if (service::camera::AlgDemuxStatus::AlgDemuxReading == status_.status) {
        attr.channelStatus = ChannelStatus::ChannelStatusOnline;
    } else if (service::camera::AlgDemuxStatus::AlgDemuxOpenUnauthorized == status_.status) {
        attr.channelStatus = ChannelStatus::ChannelStatusUnauthorized;
    } else {
        attr.channelStatus = ChannelStatus::ChannelStatusOffline;
    }

    // VoD stream that finished reading is still considered online.
    if (!IsLiveStream()) {
        if (service::camera::AlgDemuxStatus::AlgDemuxReadEnd == status_.status) {
            attr.channelStatus = ChannelStatus::ChannelStatusOnline;
        }
    }
    if (ChannelStatus::ChannelStatusOnline == attr.channelStatus) {
        if (!media::IsValidVideoResolution(attr.width, attr.height)) {
            attr.channelStatus = ChannelStatus::ChannelStatusResolusionUnSupport;
        }
    }
    attr.dataStatus    = static_cast<int>(status_.status);
    attr.repeatPending = is_need_repeat_.load();
    attr.reconnectCount  = reconnect_count_.load();
    attr.lastFrameTimeMs = last_frame_ts_ms_.load();
    return true;
}

bool AlgChannelDemux::RecordMp4(RecordParam& recordParam) {
    return recorder_->RecordMp4(recordParam);
}

bool AlgChannelDemux::IsDataActive() const {
    // Frame sequence changed; data is arriving.
    if (check_active_frame_ != read_frames_) {
        check_active_frame_ = read_frames_;
        check_active_ts_    = util::GetMillisecondsFromSteadyClock();
        return true;
    }

    // Frame sequence unchanged.
    auto now = util::GetMillisecondsFromSteadyClock();
    // Same sequence for longer than the liveness window; no data.
    if (now - check_active_ts_ > kDataActiveTimeoutMs) {
        action_status_ = util::ErrorEnum::DemuxNoData;
        return false;
    }
    // Data just stopped; timestamp not updated. Next check enters no-data path.
    return true;
}

void AlgChannelDemux::run() {
    bool streamOpened = false;
    while (is_running_.load() && !util::ProcessShutdown::Requested()) {
        // A preview may preempt this analysis session at any frame boundary.
        // Release the upstream slot before looking at the stream again.
        if (slot_held_ &&
            (yield_requested_.exchange(false, std::memory_order_acq_rel) ||
             service::camera::StreamSlotManager::Instance().ShouldYield(channel_id_))) {
            LOG_INFO("{}:{} Yield upstream slot to a preview", kTag, channel_id_);
            CloseStream();
            streamOpened = false;
            SetStatusInfo(service::camera::AlgDemuxStatus::AlgDemuxInit);
            action_status_ = util::ErrorEnum::ActionReady;
            continue;
        }
        const bool recoverable_status =
            status_.status == service::camera::AlgDemuxStatus::AlgDemuxOpenFailed ||
            status_.status == service::camera::AlgDemuxStatus::AlgDemuxOpenUnauthorized ||
            status_.status == service::camera::AlgDemuxStatus::AlgDemuxReadFailed ||
            status_.status == service::camera::AlgDemuxStatus::AlgDemuxInvalidUrl;

        // A read failure closes the demuxer but leaves the loop flag set. Close
        // explicitly before the retry path so we never keep polling a dead
        // stream handle.
        if (streamOpened && recoverable_status) {
            CloseStream();
            streamOpened = false;
        }

        if (streamOpened && url_.rfind("onvif://", 0) == 0 &&
            service::ServiceRegistry::Instance().Get<service::IOnvifService>().Revision(url_) !=
                onvif_revision_)
            is_url_changed_ = true;
        // Stream open or read failed; need to re-fetch URL.
        if (((service::camera::AlgDemuxStatus::AlgDemuxOpenFailed == status_.status) ||
             (service::camera::AlgDemuxStatus::AlgDemuxOpenUnauthorized == status_.status) ||
             (service::camera::AlgDemuxStatus::AlgDemuxReadFailed == status_.status) ||
             (service::camera::AlgDemuxStatus::AlgDemuxInvalidUrl == status_.status))) {
            // Invalid stream URL.
            if ((service::camera::AlgDemuxStatus::AlgDemuxInvalidUrl == status_.status) ||
                (service::camera::AlgDemuxStatus::AlgDemuxOpenUnauthorized == status_.status)) {
                RequestUrl();
            } else if (read_frames_ > 1000)  // Read failed after a stable stream.
            {
                RequestUrl();
            } else {
                if (open_failed_count_ > 60) {
                    RequestUrl();
                }
            }
        }

        if (!streamOpened) {
            if (stream_admission_ && !AcquireStreamSlot()) {
                SetStatusInfo(service::camera::AlgDemuxStatus::AlgDemuxInit);
                action_status_ = util::ErrorEnum::ActionReady;
                int wait_ms    = service::camera::StreamSlotManager::Instance().RetryDelayMs(channel_id_);
                if (preview_priority_.load(std::memory_order_acquire)) {
                    wait_ms = std::min(wait_ms, 500);
                }
                wait_ms = std::clamp(wait_ms, 250, 5000);
                for (int waited = 0; waited < wait_ms && is_running_.load() &&
                                    !util::ProcessShutdown::Requested();
                     waited += 100) {
                    if (retry_now_.exchange(false, std::memory_order_acq_rel)) {
                        break;
                    }
                    std::this_thread::sleep_for(std::chrono::milliseconds(
                        std::min(100, wait_ms - waited)));
                }
                continue;
            }
            // A freshly renewed URL should not sit behind a long exponential
            // backoff that was earned by the previous expired token.
            if (is_url_changed_) {
                retry_delay_ms_    = 0;
                open_failed_count_ = 0;
            }
            streamOpened = OpenStream();
            if (!streamOpened) {
                if (stream_admission_) {
                    // Only a generic open failure is ambiguous enough to treat
                    // as platform pressure. Bad URLs, expired credentials and
                    // read failures belong to this single source.
                    const bool platform_error =
                        status_.status == service::camera::AlgDemuxStatus::AlgDemuxOpenFailed;
                    service::camera::StreamSlotManager::Instance().ReportOpenFailure(channel_id_,
                                                                                    platform_error);
                    ReleaseStreamSlot();
                }
                ++open_failed_count_;
                ++reconnect_count_;
                if (stream_admission_) {
                    retry_delay_ms_ =
                        service::camera::StreamSlotManager::Instance().RetryDelayMs(channel_id_);
                    if (preview_priority_.load(std::memory_order_acquire)) {
                        retry_delay_ms_ = std::min(retry_delay_ms_, 1500);
                    }
                } else {
                    if (retry_delay_ms_ <= 0) {
                        retry_delay_ms_ = 1000;
                    } else {
                        retry_delay_ms_ = std::min(retry_delay_ms_ * 2, 30000);
                    }
                }
                // De-synchronise reconnects from many channels.
                std::random_device rd;
                std::uniform_int_distribution<int> jitter(0, std::max(1, retry_delay_ms_ / 5));
                retry_delay_ms_ += jitter(rd);
                // Observe shutdown promptly while waiting out the backoff.
                for (int waited = 0; waited < retry_delay_ms_ && is_running_.load() &&
                                    !util::ProcessShutdown::Requested();
                     waited += 100) {
                    if (retry_now_.exchange(false, std::memory_order_acq_rel)) {
                        break;
                    }
                    std::this_thread::sleep_for(
                        std::chrono::milliseconds(std::min(100, retry_delay_ms_ - waited)));
                }
                if (open_failed_count_ == 1 || 0 == open_failed_count_ % 10) {
                    LOG_WARN("{}:{} OpenStream:{} Failed, Status:{} FailedCount:{} nextRetry:{}ms", kTag,
                             channel_id_, url_, StatusString(status_.status), open_failed_count_,
                             retry_delay_ms_);
                }
                continue;
            }
            open_failed_count_ = 0;
            retry_delay_ms_    = 0;
            if (stream_admission_) {
                service::camera::StreamSlotManager::Instance().ReportOpenSuccess(channel_id_);
            }
        }

        if (is_url_changed_) {
            LOG_INFO("{}:{} CloseStream URL Change", kTag, channel_id_);
            EndPendingLocalRepeat();
            is_need_repeat_ = false;
            CloseStream();
            streamOpened = false;
            continue;
        }

        if (is_need_repeat_) {
            LOG_INFO("{}:{} Need Repeat", kTag, channel_id_);
            CloseStream();
            streamOpened = false;
            continue;
        }

        HandleStream();
    }

    // The process gate can stop this worker before its owner reaches Stop().
    // Keep is_running_ set until Stop() has joined the thread.
    is_need_repeat_ = false;
    EndPendingLocalRepeat();
    CloseStream();
    ClearLastFrame();
    LOG_INFO("THREAD [{}] Stop ", Name());
}

void AlgChannelDemux::QueueStatus(std::vector<AlgActionDataQueueStatus>& queStatus,
                                  unsigned int /*durationSec*/) {
    AlgActionDataQueueStatus status;
    status.actionStatus = action_status_;
    status.actionId     = std::string(BAStreamChannel_Code) + " DEMUX";
    queStatus.push_back(status);
}

void AlgChannelDemux::ActionInfo(std::vector<ActionRuntimeInfo>& actionInfos) {
    ActionRuntimeInfo actionInfoEl;
    actionInfoEl.actionId = std::string(BAStreamChannel_Code) + " DEMUX";
    auto bindTasks        = GetBindTasks();
    for (auto& bindTask : bindTasks) {
        for (auto& task : bindTask.tasks) {
            ActionRuntimeSon son;
            son.channelId = task.channel_id;
            son.taskId    = task.task_id;
            son.actionId  = task.actionId;
            actionInfoEl.sons.push_back(son);
        }
    }
    actionInfos.push_back(actionInfoEl);
}

VideoPacketPtr AlgChannelDemux::GetLastFrame() const {
    std::shared_lock<std::shared_mutex> lock(demux_mtx_);
    return last_frame_;
}

bool AlgChannelDemux::IsLiveStream() const {
    if (url_.rfind("onvif://", 0) == 0)
        return true;
    return demuxer_.IsLiveStream();
}

void AlgChannelDemux::ClearLastFrame() {
    std::lock_guard<std::shared_mutex> lock(demux_mtx_);
    last_frame_.reset();
}

}  // namespace cosmo
