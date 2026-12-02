// CameraServiceImpl.cc — Core lifecycle, config persistence, monitoring, USB camera and utilities.
// CameraTaskMng logic is inlined directly — no more middleman class.
// Device CRUD operations are in CameraDeviceCrud.cc.
// Task configuration operations are in CameraTaskConfig.cc.

#include "service/camera/impl/CameraServiceImpl.h"

#include <arpa/inet.h>
#include <curl/curl.h>
#include <fcntl.h>
#include <linux/videodev2.h>
#include <malloc.h>
#include <netdb.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <nlohmann/json.hpp>
#include <regex>

#include "flow/channel/AlgChannel.h"
#include "service/camera/StreamSlotManager.h"
#include "flow/channel/MotionGate.h"
#include "flow/channel/VideoEofPolicy.h"
#include "flow/common/AlgDataRecord.h"
#include "flow/common/FlowTaskUtil.h"
#include "service/algorithm/IAlgorithmQuery.h"
#include "service/camera/impl/CameraConfigPersistence.h"
#include "service/detail/ServiceRegistry.h"
#include "service/gb28181/IGb28181Management.h"
#include "service/gb28181/IGb28181SourceService.h"
#include "service/media/IVideoFrameCodec.h"
#include "service/model/IModelQuery.h"
#include "service/onvif/IOnvifService.h"
#include "service/system/IConfigReadService.h"
#include "service/task/IScheduleService.h"
#include "service/task/ITaskChannel.h"
#include "service/task/ITaskLifecycle.h"
#include "service/task/ITaskQuery.h"
#include "util/FileUtil.h"
#include "util/JsonStructUtil.h"
#include "util/LimitedTypeJson.h"
#include "util/Log.h"
#include "util/PaginationHelper.h"
#include "util/PathUtil.h"
#include "util/RtspUrlUtil.h"
#include "util/TimeUtil.h"
#include "util/dto/ChannelStatusDto.h"

namespace cosmo::service {

// ============================================================
//  CameraEntity lifecycle
// ============================================================

CameraEntity::~CameraEntity() {
    WaitForSwitchThread();
}

void CameraEntity::WaitForSwitchThread() {
    std::lock_guard<std::mutex> lock(switch_mtx_);
    if (switch_thread_.joinable()) {
        switch_thread_.join();
    }
}

// ============================================================
//  Anonymous helpers
// ============================================================

namespace {

    // Device reachability must not depend on an active preview/demux session.
    // CONNECT_ONLY handles hostnames/IPv6 and HTTPS without sending credentials,
    // SOAP requests or starting a video stream. Match the existing TCP probe budget.
    bool CheckOnvifEndpoint(const std::string& endpoint, std::string& reason) {
        reason = "connection_failed";
        std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> curl(curl_easy_init(), curl_easy_cleanup);
        if (!curl)
            return false;
        curl_easy_setopt(curl.get(), CURLOPT_URL, endpoint.c_str());
        curl_easy_setopt(curl.get(), CURLOPT_PROTOCOLS_STR, "http,https");
        curl_easy_setopt(curl.get(), CURLOPT_PROXY, "");
        curl_easy_setopt(curl.get(), CURLOPT_CONNECT_ONLY, 1L);
        curl_easy_setopt(curl.get(), CURLOPT_CONNECTTIMEOUT_MS, 2000L);
        curl_easy_setopt(curl.get(), CURLOPT_TIMEOUT_MS, 2000L);
        curl_easy_setopt(curl.get(), CURLOPT_NOSIGNAL, 1L);
        const auto result = curl_easy_perform(curl.get());
        if (result == CURLE_OK) {
            reason.clear();
            return true;
        }
        if (result == CURLE_OPERATION_TIMEDOUT) {
            reason = "connection_timeout";
        } else if (result == CURLE_COULDNT_RESOLVE_HOST) {
            reason = "unsupported_host";
        } else {
            long error = 0;
            curl_easy_getinfo(curl.get(), CURLINFO_OS_ERRNO, &error);
            if (error == ECONNREFUSED)
                reason = "connection_refused";
            else if (error == ENETUNREACH || error == EHOSTUNREACH)
                reason = "network_unreachable";
        }
        return false;
    }
    bool IsUsableUsbCameraDevice(const std::string& device_path) {
        int fd = ::open(device_path.c_str(), O_RDWR | O_NONBLOCK, 0);
        if (fd < 0) {
            LOG_INFO("USB camera filter skip {}: open failed, errno={}", device_path, errno);
            return false;
        }
        // RAII guard: ensures fd is closed on all exit paths
        auto fd_guard = std::unique_ptr<int, void (*)(int*)>{&fd, [](int* p) { ::close(*p); }};

        v4l2_capability cap{};
        if (::ioctl(fd, VIDIOC_QUERYCAP, &cap) < 0) {
            LOG_INFO("USB camera filter skip {}: VIDIOC_QUERYCAP failed, errno={}", device_path, errno);
            return false;
        }

        const std::string driver   = reinterpret_cast<const char*>(cap.driver);
        const std::string card     = reinterpret_cast<const char*>(cap.card);
        const std::string bus_info = reinterpret_cast<const char*>(cap.bus_info);

        LOG_INFO("USB camera filter check {}: driver={} card={} bus={} caps=0x{:x} device_caps=0x{:x}",
                 device_path, driver, card, bus_info, static_cast<unsigned int>(cap.capabilities),
                 static_cast<unsigned int>(cap.device_caps));

        // Only keep video devices on USB bus; avoid misidentifying virtual/non-USB devices
        if (bus_info.empty() || bus_info.rfind("usb-", 0) != 0) {
            LOG_INFO("USB camera filter skip {}: non-usb bus_info='{}'", device_path, bus_info);
            return false;
        }

        // Per V4L2 semantics, select the correct capability bits:
        // If capabilities contains DEVICE_CAPS, use device_caps for the current node.
        const bool has_device_caps    = (cap.capabilities & V4L2_CAP_DEVICE_CAPS) != 0;
        const uint32_t effective_caps = has_device_caps ? static_cast<uint32_t>(cap.device_caps)
                                                        : static_cast<uint32_t>(cap.capabilities);

        // Only keep nodes that can truly capture video: must include VIDEO_CAPTURE(0x00000001)
        const bool has_video_capture = (effective_caps & V4L2_CAP_VIDEO_CAPTURE) != 0;
        if (!has_video_capture) {
            LOG_INFO(
                "USB camera filter skip {}: no VIDEO_CAPTURE in effective caps, "
                "has_device_caps={} effective_caps=0x{:x}",
                device_path, has_device_caps ? 1 : 0, effective_caps);
            return false;
        }

        const bool has_io_capability =
            ((effective_caps & V4L2_CAP_STREAMING) != 0) || ((effective_caps & V4L2_CAP_READWRITE) != 0);
        if (!has_io_capability) {
            LOG_INFO("USB camera filter skip {}: no io capability (STREAMING/READWRITE)", device_path);
            return false;
        }

        LOG_INFO(
            "USB camera filter pass {}: driver={} card={} bus={} has_device_caps={} effective_caps=0x{:x}",
            device_path, driver, card, bus_info, has_device_caps ? 1 : 0, effective_caps);
        return true;
    }

    // Lightweight URL connectivity check (TCP socket probe).
    bool CheckUrlConnectivity(const std::string& inputUrl, std::string& reason) {
        reason               = "connection_failed";
        const auto connected = [&] {
            reason.clear();
            return true;
        };
        const auto socketFailure = [&](int error) {
            if (error == ECONNREFUSED)
                reason = "connection_refused";
            else if (error == ETIMEDOUT)
                reason = "connection_timeout";
            else if (error == ENETUNREACH || error == EHOSTUNREACH)
                reason = "network_unreachable";
            return false;
        };
        const std::string urlStr = util::NormalizeRtspUrl(inputUrl);
        if (urlStr.empty()) {
            reason = "invalid_url";
            return false;
        }

        if (urlStr.find("usb://") == 0) {
            auto startPos        = 6;
            auto questionMarkPos = urlStr.find("?");
            std::string indexStr;
            if (questionMarkPos != std::string::npos) {
                indexStr = urlStr.substr(startPos, questionMarkPos - startPos);
            } else {
                indexStr = urlStr.substr(startPos);
            }
            std::string devPath = "/dev/video" + indexStr;
            if (::access(devPath.c_str(), F_OK) == 0) {
                return connected();
            }
            reason = "device_unavailable";
            return false;
        }

        // For local files or dev nodes
        if (urlStr.find("rtsp://") == std::string::npos && urlStr.find("http://") == std::string::npos &&
            urlStr.find("https://") == std::string::npos) {
            if (::access(urlStr.c_str(), F_OK) == 0) {
                return connected();
            }
            reason = "file_not_found";
            return false;
        }

        // Parse the authority without resolving it yet; hostnames and IPv6
        // literals are both valid camera addresses.
        std::string host;
        int port = -1;

        auto protoPos = urlStr.find("://");
        if (protoPos != std::string::npos) {
            std::string withoutProto = urlStr.substr(protoPos + 3);
            // Strip out auth part user:pass@
            auto atPos = withoutProto.rfind('@');
            if (atPos != std::string::npos) {
                withoutProto = withoutProto.substr(atPos + 1);
            }
            // Extract IP and Port
            auto slashPos        = withoutProto.find("/");
            std::string hostPort = withoutProto.substr(0, slashPos);

            if (!hostPort.empty() && hostPort.front() == '[') {
                const auto bracketEnd = hostPort.find(']');
                if (bracketEnd != std::string::npos) {
                    host = hostPort.substr(1, bracketEnd - 1);
                    if (bracketEnd + 1 < hostPort.size() && hostPort[bracketEnd + 1] == ':') {
                        try {
                            port = std::stoi(hostPort.substr(bracketEnd + 2));
                        } catch (const std::exception& e) {
                            LOG_WARN("Failed to parse port from '{}': {}", hostPort, e.what());
                        }
                    }
                }
            } else {
                auto colonPos = hostPort.find(":");
                if (colonPos != std::string::npos) {
                    host = hostPort.substr(0, colonPos);
                    try {
                        port = std::stoi(hostPort.substr(colonPos + 1));
                    } catch (const std::exception& e) {
                        LOG_WARN("Failed to parse port from '{}': {}", hostPort, e.what());
                    }
                } else {
                    host = hostPort;
                }
            }
            if (port < 0) {
                if (urlStr.find("rtsp://") == 0)
                    port = 554;
                else if (urlStr.find("https://") == 0)
                    port = 443;
                else if (urlStr.find("http://") == 0)
                    port = 80;
            }
        }

        if (host.empty() || port <= 0 || port > 65535) {
            reason = "invalid_url";
            return false;
        }

        addrinfo hints{};
        hints.ai_family    = AF_UNSPEC;
        hints.ai_socktype  = SOCK_STREAM;
        hints.ai_flags     = AI_ADDRCONFIG;
        addrinfo* resolved = nullptr;
        const auto service = std::to_string(port);
        if (::getaddrinfo(host.c_str(), service.c_str(), &hints, &resolved) != 0 || resolved == nullptr) {
            reason = "unsupported_host";
            return false;
        }
        std::unique_ptr<addrinfo, decltype(&::freeaddrinfo)> resolved_guard(resolved, ::freeaddrinfo);

        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        int last_error      = ECONNREFUSED;
        for (auto* candidate = resolved; candidate != nullptr; candidate = candidate->ai_next) {
            const int fd = ::socket(candidate->ai_family, candidate->ai_socktype, candidate->ai_protocol);
            if (fd < 0) {
                last_error = errno;
                continue;
            }
            struct SocketGuard {
                int fd;
                ~SocketGuard() { ::close(fd); }
            } socket_guard{fd};
            const int flags = ::fcntl(fd, F_GETFL, 0);
            (void)::fcntl(fd, F_SETFL, flags | O_NONBLOCK);

            const int res = ::connect(fd, candidate->ai_addr, candidate->ai_addrlen);
            if (res == 0) {
                return connected();
            }
            if (res < 0 && errno == EINPROGRESS) {
                const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(
                    deadline - std::chrono::steady_clock::now());
                if (remaining.count() <= 0) {
                    last_error = ETIMEDOUT;
                    break;
                }
                pollfd poll_fd{fd, POLLOUT, 0};
                const int ready = ::poll(&poll_fd, 1, static_cast<int>(remaining.count()));
                if (ready > 0 && (poll_fd.revents & POLLOUT) != 0) {
                    int socket_error           = 0;
                    socklen_t socket_error_len = sizeof(socket_error);
                    if (::getsockopt(fd, SOL_SOCKET, SO_ERROR, &socket_error, &socket_error_len) == 0 &&
                        socket_error == 0) {
                        return connected();
                    }
                    last_error = socket_error != 0 ? socket_error : ECONNREFUSED;
                } else if (ready == 0) {
                    last_error = ETIMEDOUT;
                } else if (errno != 0) {
                    last_error = errno;
                }
            } else {
                last_error = errno;
            }
        }
        return socketFailure(last_error);
    }

}  // namespace

bool CameraServiceImpl::ResolveSourceUrl(MsgCameraType sourceType, const std::string& source,
                                         std::string& logicalUrl, std::string& mediaUrl) const {
    if (sourceType == MsgCameraType::MsgCameraTypeOnvif) {
        auto& registry = ServiceRegistry::Instance();
        if (!registry.Has<IOnvifService>() || registry.Get<IOnvifService>().Revision(source) == 0)
            return false;
        logicalUrl = source;
        mediaUrl   = source;  // Resolved only on the demux thread, outside CRUD/monitor locks.
        return true;
    }
    if (sourceType == MsgCameraType::MsgCameraTypeGb28181) {
        Gb28181Source resolved;
        if (!ServiceRegistry::Instance().Get<IGb28181SourceService>().Resolve(source, resolved)) {
            return false;
        }
        logicalUrl = std::move(resolved.logicalUrl);
        mediaUrl   = std::move(resolved.mediaUrl);
        return true;
    }
    if (sourceType == MsgCameraType::MsgCameraTypeGuangtie) {
        // Guangtie preview addresses are platform-issued, short-lived tokens.
        // Keep the exact URL (including query parameters) for the demuxer and
        // allow an empty value while the stream guard renews it.
        logicalUrl = source;
        mediaUrl   = source;
        return true;
    }

    logicalUrl = util::NormalizeRtspUrl(source);
    mediaUrl   = logicalUrl;
    return true;
}

// ============================================================
//  Construction / Destruction
// ============================================================

CameraServiceImpl::CameraServiceImpl() {
    camera::StreamSlotManager::Instance().SetYieldCallback([this](const std::string& channelId) {
        if (auto channel = GetChannelInst(channelId)) {
            channel->RequestStreamYield();
        }
    });
    LOG_INFO("{}", "CameraServiceImpl created (deferred init)");
}

CameraServiceImpl::~CameraServiceImpl() {
    CameraServiceImpl::Stop();
    LOG_INFO("{}", "CameraServiceImpl Delete");
}

void CameraServiceImpl::Stop() {
    std::lock_guard<std::mutex> lifecycle_lock(lifecycle_mtx_);
    if (stopping_.exchange(true, std::memory_order_acq_rel)) {
        return;
    }

    if (task_monitor_task_id_ != kInvalidTaskId) {
        if (timer_) {
            timer_->Cancel(task_monitor_task_id_);
        }
        task_monitor_task_id_ = kInvalidTaskId;
    }
    if (mem_gc_task_id_ != kInvalidTaskId) {
        if (timer_) {
            timer_->Cancel(mem_gc_task_id_);
        }
        mem_gc_task_id_ = kInvalidTaskId;
    }
    if (timer_) {
        timer_->Destroy();
        timer_.reset();
    }

    std::vector<CameraEntityPtr> cameras;
    {
        // Wait for a CRUD operation that was already in flight before taking
        // ownership of every remaining camera. Add() observes stopping_ while
        // holding the same mutex, so no camera can appear after this swap.
        std::lock_guard<std::mutex> crud_lock(camera_crud_mtx_);
        std::lock_guard<std::shared_mutex> lock(mtx_);
        cameras.swap(cameras_);
    }
    for (auto& camera : cameras) {
        if (!camera) {
            continue;
        }
        try {
            // DestroyCameraChannel joins the per-camera switch thread, releases
            // all algorithm task units, then removes the channel task while the
            // task service is still registered.
            DestroyCameraChannel(camera);
        } catch (const std::exception& error) {
            // Stop() is also reused by the destructor, which must not terminate
            // if an earlier partial initialization left a dependency absent.
            LOG_ERRO("[{}] Camera shutdown failed: {}", camera->videoChannelId, error.what());
        } catch (...) {
            LOG_ERRO("[{}] Camera shutdown failed: unknown error", camera->videoChannelId);
        }
    }
}

// ============================================================
//  Per-camera channel lifecycle (inlined from CameraTaskMng ctor/dtor)
// ============================================================

void CameraServiceImpl::InitCameraChannel(CameraEntityPtr camera) {
    camera->conf_file_path_ =
        (std::filesystem::path(cosmo::path::GetCfgPath(conf_file_path_)) / camera->videoChannelId).string();
    camera->channel_task_ = camera->videoChannelId + "-ChannelTask";
    std::string logical_url;
    std::string media_url;
    if (ResolveSourceUrl(static_cast<MsgCameraType>(camera->channelType), camera->url, logical_url,
                         media_url)) {
        camera->url          = std::move(logical_url);
        camera->channel_url_ = std::move(media_url);
    } else {
        camera->channel_url_.clear();
        LOG_WARN("[{}] Invalid camera source {}", camera->videoChannelId, camera->url);
    }

    LoadCameraTaskList(camera);

    ActionAlgPtr action_alg   = std::make_shared<ActionAlg>();
    action_alg->algorithmCode = "Channel";
    // Create a channel task for frame capture (RTSP streams or local video files).
    // Actual Start is deferred until an analysis task is enabled, saving NPU and bandwidth.
    ServiceRegistry::Instance().Get<ITaskLifecycle>().TaskCreate(
        camera->videoChannelId, camera->videoChannelId, camera->channel_task_, action_alg);
    if (auto channel = ServiceRegistry::Instance().Get<ITaskChannel>().GetChannelInst(
            camera->videoChannelId)) {
        channel->SetDecoderMode(camera->decoder);
        channel->SetStreamAdmission(static_cast<MsgCameraType>(camera->channelType) ==
                                    MsgCameraType::MsgCameraTypeGuangtie);
        MotionGateConfig gate;
        gate.enabled              = camera->motionGateEnabled;
        gate.sensitivity          = camera->motionGateSensitivity;
        gate.minAreaPercent       = camera->motionGateMinAreaPercent;
        gate.heartbeatSeconds     = camera->motionGateHeartbeatSec;
        gate.sampleIntervalFrames = camera->motionGateSampleInterval;
        if (camera->motionGateMode == "motion") {
            gate.mode = MotionGateMode::kRequireMotion;
        } else if (camera->motionGateMode == "always") {
            gate.mode = MotionGateMode::kAlways;
        } else {
            gate.mode = MotionGateMode::kHeartbeat;
        }
        channel->SetMotionGateConfig(gate);
    }
    ServiceRegistry::Instance().Get<ITaskChannel>().TaskChannelSetUrl(camera->videoChannelId,
                                                                      camera->channel_url_);
    LOG_INFO("[{}] CameraChannel Init", camera->videoChannelId);
}

void CameraServiceImpl::DestroyCameraChannel(CameraEntityPtr camera) {
    std::vector<CameraTaskUnitPtr> task_units;
    {
        // Prevent a caller that obtained the CameraEntity just before Delete()
        // from scheduling work after the join below. Release command_mtx_
        // before joining: command callers also wait for switch_thread_, and no
        // worker being joined should ever need this admission lock.
        std::lock_guard<std::mutex> command_lock(camera->command_mtx_);
        camera->deleting_ = true;
    }

    // 1. Wait for async switch thread to complete, preventing use-after-free.
    camera->WaitForSwitchThread();

    {
        // 2. Move task units out under the data lock. Destructing a unit stops
        //    and joins task workers, so do that after releasing this lock.
        std::lock_guard<std::shared_mutex> lock(camera->task_mtx_);
        task_units.reserve(camera->tasks_.size());
        for (auto& task : camera->tasks_) {
            if (task && task->task_) {
                LOG_INFO("[{}] DestroyCameraChannel: Destroying algo task {}", camera->videoChannelId,
                         task->algorithm_code_);
                task_units.push_back(std::move(task->task_));
            }
        }
        camera->tasks_.clear();
    }
    task_units.clear();

    // 3. Finally stop/delete the channel task (all algorithm tasks are cleaned up)
    ServiceRegistry::Instance().Get<ITaskLifecycle>().TaskStop(camera->channel_task_);
    ServiceRegistry::Instance().Get<ITaskLifecycle>().TaskDelete(camera->channel_task_);
    LOG_INFO("[{}] CameraChannel Delete", camera->videoChannelId);
}

// ============================================================
//  Per-camera task list persistence (inlined from CameraTaskMng)
// ============================================================

bool CameraServiceImpl::SaveCameraTaskList(const CameraEntityPtr& camera, bool allow_empty) {
    auto path =
        (std::filesystem::path(cosmo::path::GetCfgPath(camera->conf_file_path_)) / camera->conf_task_list_)
            .string();

    // Never replace a non-empty persisted task list with an empty one unless the
    // caller explicitly deleted the last binding.  Startup-time pruning used to
    // silently destroy user bindings whenever an algorithm/model was temporarily
    // unavailable; this guard keeps the last good file recoverable.
    if (camera->tasks_.empty() && !allow_empty) {
        std::error_code ec;
        const auto size = std::filesystem::file_size(path, ec);
        if (!ec && size > 4) {
            LOG_ERRO("[{}] Refusing to overwrite non-empty task list with empty content: {}",
                     camera->videoChannelId, path);
            return true;
        }
    }

    // Keep the previous generation next to the live file.  Task lists are tiny,
    // and the backup makes a bad batch operation recoverable without a full
    // camera-config rollback.
    if (!camera->tasks_.empty()) {
        std::error_code ec;
        if (std::filesystem::exists(path, ec)) {
            std::filesystem::copy_file(path, path + ".bak",
                                       std::filesystem::copy_options::overwrite_existing, ec);
        }
    }
    return util::SaveStructToJsonFile(path, camera->tasks_);
}

void CameraServiceImpl::LoadCameraTaskList(CameraEntityPtr camera) {
    auto cfgPath =
        (std::filesystem::path(cosmo::path::GetCfgPath(camera->conf_file_path_)) / camera->conf_task_list_)
            .string();
    (void)util::LoadStructFromJsonFile(cfgPath, camera->tasks_);
    for (auto& task : camera->tasks_) {
        if (!task) {
            continue;
        }
        if (task->task_id_.empty()) {
            task->task_id_ = ChannelAlgIdToTaskId(camera->videoChannelId, task->algorithm_code_);
        }
        auto alg_temp = MakeCameraTask(camera, task);
        if (util::ErrorEnum::Success != alg_temp) {
            // Algorithm packages and model resources can still be being loaded
            // or temporarily unavailable when a camera config is restored.
            // Keep the binding and retry lazily on the next enable/save instead
            // of persisting a truncated task list.
            task->status_.store(CameraTaskStatus::kAbnormal, std::memory_order_release);
            LOG_WARN("[{}/{}] Task binding kept for retry, unit status:{}", camera->videoChannelId,
                     task->algorithm_code_, static_cast<uint32_t>(alg_temp));
            continue;
        }
    }
}

// ============================================================
//  Per-camera task creation and switching (inlined from CameraTaskMng)
// ============================================================

util::ErrorEnum CameraServiceImpl::MakeCameraTask(const CameraEntityPtr& camera, CameraTaskPtr task) {
    auto algData = ServiceRegistry::Instance().Get<IAlgorithmQuery>().GetAlgorithm(task->algorithm_code_);
    if (!algData) {
        return util::ErrorEnum::ActionAlgNotExist;
    }

    task->action_alg_ = algData;

    std::vector<ModelInfo> models;
    for (const auto& workFlow : algData->workFlow) {
        if (!workFlow.atomicCode.empty()) {
            LOG_INFO("[{}/{}] [{}/{}]", workFlow.actionId, workFlow.actionName, workFlow.atomicCode,
                     workFlow.atomAlgName);
            auto modelInfo = ServiceRegistry::Instance().Get<IModelQuery>().GetModelInfo(workFlow.atomicCode);
            if (modelInfo.id == workFlow.atomicCode) {
                models.push_back(modelInfo);
            }
        }
    }

    if (task->schedule_id_.empty()) {
        task->schedule_id_ = ServiceRegistry::Instance().Get<IScheduleService>().GetDefaultId();
    }

    // set taskId
    task->task_id_        = ChannelAlgIdToTaskId(camera->videoChannelId, task->algorithm_code_);
    task->algorithm_name_ = algData->algorithmName;
    auto taskUnit         = std::make_shared<CameraTaskUnit>(camera->conf_file_path_, camera->videoChannelId,
                                                             task->algorithm_code_, models);
    if (!taskUnit->IsReady()) {
        auto status = taskUnit->GetStatus();
        LOG_WARN("[{}/{}] Make Task failed, unit status:{}", camera->videoChannelId, task->algorithm_code_,
                 static_cast<uint32_t>(status));
        return status;
    }
    task->task_ = std::move(taskUnit);
    LOG_INFO("[{}/{}] Make Task:{}", camera->videoChannelId, task->algorithm_code_, task->task_id_);
    return util::ErrorEnum::Success;
}

void CameraServiceImpl::PrepareCameraTaskOverview(const CameraEntityPtr& camera, CameraTaskPtr task) {
    if (!task || !task->task_ || !task->task_->IsReady()) {
        LOG_WARN("[{}] PrepareCameraTaskOverview skipped because task unit is not ready",
                 task ? task->task_id_ : "");
        return;
    }
    RecordAlgDataClearTaskData(task->task_id_);
    task->task_->GetArea(task->data_.taskConfig.areas, task->data_.taskConfig.shieldedAreas);
    task->data_.taskConfig.params = task->task_->GetParams();
    task->data_.streamUrl         = camera->channel_url_;
    RecordAlgTaskInfo(task->task_id_, task->data_);
    RecordAlgTaskAction(task->task_id_, task->action_alg_);
}

void CameraServiceImpl::SwitchCameraTask(const CameraEntityPtr& camera, CameraTaskPtr task) {
    if (!task) {
        LOG_WARN("[{}] SwitchCameraTask skipped because task is null", camera->videoChannelId);
        return;
    }
    if (!task->task_ || !task->task_->IsReady()) {
        LOG_WARN("[{}/{}] SwitchCameraTask skipped because task unit is not ready", camera->videoChannelId,
                 task->task_id_);
        task->status_ = CameraTaskStatus::kAbnormal;
        return;
    }
    if (task->is_enabled_) {
        if (!task->task_->ApplyLatestTaskConfig(CameraTaskUnit::ParamApplyMode::kBeforeStart)) {
            LOG_WARN("[{}/{}] SwitchCameraTask denied start because task parameters are not current",
                     camera->videoChannelId, task->task_id_);
            task->status_ = CameraTaskStatus::kAbnormal;
            UpdateChannelState(camera);
            return;
        }
        PrepareCameraTaskOverview(camera, task);

        if (ServiceRegistry::Instance().Get<ITaskLifecycle>().TaskStart(camera->videoChannelId,
                                                                        task->task_id_)) {
            task->status_ = CameraTaskStatus::kInService;
        } else {
            task->status_ = CameraTaskStatus::kAbnormal;
        }
    } else {
        ServiceRegistry::Instance().Get<ITaskLifecycle>().TaskStop(task->task_id_);
        task->status_ = CameraTaskStatus::kStop;
    }
    UpdateChannelState(camera);
}

void CameraServiceImpl::SwitchCameraTaskAsync(CameraEntityPtr camera, CameraTaskPtr task) {
    if (stopping_.load(std::memory_order_acquire)) {
        return;
    }
    std::lock_guard<std::mutex> lock(camera->switch_mtx_);
    if (camera->switch_thread_.joinable()) {
        camera->switch_thread_.join();
    }
    if (stopping_.load(std::memory_order_acquire)) {
        return;
    }

    std::string channelId  = camera->videoChannelId;
    camera->switch_thread_ = std::thread([this, camera, task, channelId]() {
        LOG_INFO("[{}/{}] SwitchCameraTaskAsync START in background thread", channelId, task->task_id_);
        SwitchCameraTask(camera, task);
        LOG_INFO("[{}/{}] SwitchCameraTaskAsync DONE", channelId, task->task_id_);
    });
}

// ============================================================
//  Per-camera monitoring (inlined from CameraTaskMngMonitor)
// ============================================================

void CameraServiceImpl::CameraTaskMonitor() {
    // Authorization removed: no longer check auth; always treat as authorized (matches old 23461e05)
    const bool is_service_authed = true;
    // Snapshot the camera list under the shared lock, then release mtx_ before iterating.
    // MonitorCameraEntity -> ProbeCameraOnlineStatus -> CheckUrlConnectivity performs a blocking
    // 2s TCP select() per offline camera; holding mtx_ across the whole scan would block
    // Add/Update/Delete (which take mtx_ exclusively) for up to 2s * camera_count per cycle,
    // causing HTTP latency spikes and timeouts. The snapshot owns shared_ptr copies, so each
    // CameraEntity stays alive for the scan even if Delete removes it from cameras_ concurrently.
    // Per-camera task_mtx_ is still acquired briefly inside MonitorCameraEntity as needed.
    std::vector<CameraEntityPtr> snapshot;
    {
        std::shared_lock<std::shared_mutex> lock(mtx_);
        snapshot = cameras_;
    }
    for (const auto& camera : snapshot) {
        MonitorCameraEntity(camera, is_service_authed);
    }
}

void CameraServiceImpl::MonitorCameraEntity(const CameraEntityPtr& camera, bool isAuthed) {
    std::lock_guard<std::mutex> command_lock(camera->command_mtx_);
    if (camera->deleting_) {
        return;
    }
    // Do not race the monitor's TaskStart/TaskStop/status writes against a user
    // switch that is still completing in the background.
    camera->WaitForSwitchThread();
    std::vector<CameraTaskPtr> snapshot;
    {
        std::shared_lock<std::shared_mutex> lock(camera->task_mtx_);
        snapshot.assign(camera->tasks_.begin(), camera->tasks_.end());
    }
    for (auto& task : snapshot) {
        if (!task) {
            LOG_WARN("[{}] Monitor skipped null task", camera->videoChannelId);
            continue;
        }
        if (!task->task_ || !task->task_->IsReady()) {
            LOG_WARN("[{}/{}] Monitor skipped task because task unit is not ready", camera->videoChannelId,
                     task->task_id_);
            task->status_ = CameraTaskStatus::kAbnormal;
            continue;
        }
        bool taskRunningStatus =
            ServiceRegistry::Instance().Get<ITaskLifecycle>().TaskIsStart(task->task_id_);
        // Task is currently running
        if (taskRunningStatus) {
            (void)task->task_->ApplyLatestTaskConfig();
            // Stop if task is disabled, outside schedule window, or unauthorized
            if ((!task->is_enabled_) ||
                (!ServiceRegistry::Instance().Get<IScheduleService>().InRunTime(task->schedule_id_) ||
                 (!isAuthed))) {
                LOG_INFO("[{}/{}] Stop TaskEnable:{} AUTH:{} Schedule:{}/{}", camera->videoChannelId,
                         task->task_id_, task->is_enabled_.load(), isAuthed, task->schedule_id_,
                         task->schedule_name_);
                ServiceRegistry::Instance().Get<ITaskLifecycle>().TaskStop(task->task_id_);
                if (task->is_enabled_)                         // Switch is still on
                    task->status_ = CameraTaskStatus::kPause;  // Paused
                else
                    task->status_ = CameraTaskStatus::kStop;  // Stopped
            }
            // Auto-stop task and release GPU memory when offline/VOD video finishes.
            else {
                MsgCameraAttr attr;
                if (ServiceRegistry::Instance().Get<ITaskChannel>().GetChannelAttr(camera->videoChannelId,
                                                                                   attr)) {
                    const bool isReadEnd =
                        (attr.dataStatus == static_cast<int>(camera::AlgDemuxStatus::AlgDemuxReadEnd));
                    const bool isTerminalReadEnd =
                        flow::IsTerminalOfflineReadEnd(isReadEnd, attr.repeatPending);
                    if (isReadEnd && attr.repeatPending) {
                        LOG_ERRO("[{}/{}] Refusing task auto-stop: local video is reopening",
                                 camera->videoChannelId, task->task_id_);
                    }
                    // Channel has finished reading and no active data remains (queue fully consumed)
                    if (isTerminalReadEnd && !ServiceRegistry::Instance().Get<ITaskChannel>().TaskDataActive(
                                                 camera->videoChannelId)) {
                        LOG_INFO("[{}/{}] Offline video completed, auto-stopping task to release resources",
                                 camera->videoChannelId, task->task_id_);
                        ServiceRegistry::Instance().Get<ITaskLifecycle>().TaskStop(task->task_id_);
                        task->is_enabled_ = false;
                        task->status_     = CameraTaskStatus::kStop;
                        {
                            std::lock_guard<std::shared_mutex> lock(camera->task_mtx_);
                            SaveCameraTaskList(camera);
                        }
                    }
                }
            }
        }
        // Task is not running
        else {
            if ((task->is_enabled_) &&
                (ServiceRegistry::Instance().Get<IScheduleService>().InRunTime(task->schedule_id_) &&
                 (isAuthed))) {
                LOG_INFO("[{}/{}] Start", camera->videoChannelId, task->task_id_);

                if (!task->task_->ApplyLatestTaskConfig(CameraTaskUnit::ParamApplyMode::kBeforeStart)) {
                    LOG_WARN("[{}/{}] Monitor denied start because task parameters are not current",
                             camera->videoChannelId, task->task_id_);
                    task->status_ = CameraTaskStatus::kAbnormal;
                    continue;
                }
                PrepareCameraTaskOverview(camera, task);

                if (ServiceRegistry::Instance().Get<ITaskLifecycle>().TaskStart(camera->videoChannelId,
                                                                                task->task_id_)) {
                    task->status_ = CameraTaskStatus::kInService;
                } else {
                    task->status_ = CameraTaskStatus::kAbnormal;
                }
            }
        }
    }
    UpdateChannelState(camera);
    ProbeCameraOnlineStatus(camera);
}

void CameraServiceImpl::UpdateChannelState(const CameraEntityPtr& camera) {
    bool anyTaskRunning = false;
    std::vector<CameraTaskPtr> snapshot;
    {
        std::shared_lock<std::shared_mutex> lock(camera->task_mtx_);
        snapshot.assign(camera->tasks_.begin(), camera->tasks_.end());
    }
    for (auto& task : snapshot) {
        if (ServiceRegistry::Instance().Get<ITaskLifecycle>().TaskIsStart(task->task_id_)) {
            anyTaskRunning = true;
            break;
        }
    }

    bool channelRunning =
        ServiceRegistry::Instance().Get<ITaskLifecycle>().TaskIsStart(camera->channel_task_);
    if (anyTaskRunning && !channelRunning) {
        LOG_INFO("[{}] Auto-starting ChannelTask because active analysis tasks exist",
                 camera->videoChannelId);
        ServiceRegistry::Instance().Get<ITaskLifecycle>().TaskStart(camera->videoChannelId,
                                                                    camera->channel_task_);
    } else if (!anyTaskRunning && channelRunning && !camera->is_capturing_image_.load() &&
               camera->preview_lease_count_.load(std::memory_order_acquire) == 0) {
        // Cache video attributes before stopping the channel
        MsgCameraAttr attr;
        if (ServiceRegistry::Instance().Get<ITaskChannel>().GetChannelAttr(camera->videoChannelId, attr)) {
            if (attr.width > 0 && attr.height > 0) {
                std::lock_guard<std::mutex> lock(camera->attr_mtx_);
                camera->cached_attr_ = attr;
            }
        }
        LOG_INFO("[{}] Auto-stopping ChannelTask because no active analysis tasks exist",
                 camera->videoChannelId);
        ServiceRegistry::Instance().Get<ITaskLifecycle>().TaskStop(camera->channel_task_);
        auto channel = ServiceRegistry::Instance().Get<ITaskChannel>().GetChannelInst(camera->videoChannelId);
        if (channel)
            channel->Quit();
        // Releasing preview resources does not disconnect the ONVIF device.
        // Keep its last probe result until the periodic reachability check runs.
        if (static_cast<MsgCameraType>(camera->channelType) != MsgCameraType::MsgCameraTypeOnvif)
            camera->probed_status_.store(ChannelStatus::ChannelStatusOffline);
    }
}

void CameraServiceImpl::ProbeCameraOnlineStatus(const CameraEntityPtr& camera) {
    // Active demux/algorithm tasks skip the network probe below, but must still
    // renew the managed GB demand lease. This notification performs no network I/O.
    auto& registry = ServiceRegistry::Instance();
    if (static_cast<MsgCameraType>(camera->channelType) == MsgCameraType::MsgCameraTypeGb28181 &&
        registry.Has<IGb28181Management>()) {
        Gb28181Source source;
        if (registry.Get<IGb28181SourceService>().Resolve(camera->url, source))
            registry.Get<IGb28181Management>().Ensure(source.deviceId);
    }
    // Only probe if the channel is actually stopped to save overhead when already active
    if (ServiceRegistry::Instance().Get<ITaskLifecycle>().TaskIsStart(camera->channel_task_)) {
        return;
    }

    ProbeCameraOnlineStatusNow(camera);
}

void CameraServiceImpl::ProbeCameraOnlineStatusNow(const CameraEntityPtr& camera) {
    std::string source, logical_source, channel_id;
    MsgCameraType type;
    {
        std::shared_lock<std::shared_mutex> lock(mtx_);
        source         = camera->channel_url_;
        logical_source = camera->url;
        channel_id     = camera->videoChannelId;
        type           = static_cast<MsgCameraType>(camera->channelType);
    }
    std::string reason;
    bool connected          = false;
    uint64_t onvif_revision = 0;
    if (type == MsgCameraType::MsgCameraTypeOnvif) {
        auto& registry = ServiceRegistry::Instance();
        reason         = "source_not_found";
        if (registry.Has<IOnvifService>()) {
            auto& onvif    = registry.Get<IOnvifService>();
            onvif_revision = onvif.Revision(logical_source);
            if (onvif_revision != 0) {
                try {
                    const auto endpoint = onvif.Describe(logical_source).at("endpoint").get<std::string>();
                    connected           = CheckOnvifEndpoint(endpoint, reason);
                } catch (const std::exception&) {
                    // Configuration may have been removed concurrently. Never log
                    // source metadata or exception text containing device addresses.
                    reason = "source_not_found";
                }
            }
        }
    } else if (type == MsgCameraType::MsgCameraTypeGb28181) {
        connected = ServiceRegistry::Instance().Get<IGb28181SourceService>().IsStreamActive(logical_source);
    } else if (type == MsgCameraType::MsgCameraTypeGuangtie) {
        if (source.empty()) {
            reason = "stream_not_ready";
        } else {
            connected = CheckUrlConnectivity(source, reason);
        }
    } else {
        connected = CheckUrlConnectivity(source, reason);
    }
    // A slow probe for an old address must not overwrite a newer edit's result.
    std::shared_lock<std::shared_mutex> lock(mtx_);
    if (source != camera->channel_url_ || logical_source != camera->url)
        return;
    if (type == MsgCameraType::MsgCameraTypeOnvif && ServiceRegistry::Instance().Has<IOnvifService>() &&
        ServiceRegistry::Instance().Get<IOnvifService>().Revision(logical_source) != onvif_revision)
        return;
    std::lock_guard<std::mutex> attr_lock(camera->attr_mtx_);
    const auto status = connected ? ChannelStatus::ChannelStatusOnline : ChannelStatus::ChannelStatusOffline;
    if (camera->probed_status_.load() != status || camera->probed_error_ != reason)
        LOG_INFO("[{}] source probe status changed: online={} reason={}", channel_id, connected, reason);
    camera->probed_error_ = std::move(reason);
    camera->probed_status_.store(status);
}

// ============================================================
//  Private helper methods — config persistence and lookup
// ============================================================

void CameraServiceImpl::LoadConfig() {
    if (const char* max_count = std::getenv("COSMO_CAMERA_MAX_COUNT");
        max_count != nullptr && max_count[0] != '\0') {
        const long parsed = std::strtol(max_count, nullptr, 10);
        if (parsed > 0) {
            max_camera_count_ = static_cast<size_t>(std::min<long>(parsed, 4096));
        }
        LOG_INFO("Camera count limit: {}", max_camera_count_);
    }
    cameras_       = detail::CameraConfigPersistence::LoadConfig(conf_file_path_, conf_file_name_);
    int max_number = -1;
    for (const auto& camera : cameras_) {
        LOG_INFO("LoadConfig channel Id {}", camera->videoChannelId);
        InitCameraChannel(camera);
        int current_number = -1;
        detail::CameraConfigPersistence::ExtractCameraNumber(camera->videoChannelId, &current_number);
        if (current_number > max_number) {
            max_number = current_number;
        }
    }
    channel_code_num_ = max_number;
    LOG_INFO("LoadConfig success and max number :{}", channel_code_num_);

    detail::CameraConfigPersistence::RemoveDiscardedConfigs(conf_file_path_, cameras_);
}

bool CameraServiceImpl::SaveConfig() {
    LOG_INFO("{}", "Saving configuration...");

    std::vector<CameraEntityPtr> snapshot;
    {
        std::shared_lock<std::shared_mutex> lock(mtx_);
        snapshot = cameras_;
    }

    return detail::CameraConfigPersistence::SaveConfig(conf_file_path_, conf_file_name_, snapshot);
}

void CameraServiceImpl::MemGc() {
    LOG_INFO("{}", "malloctrim Start");
    malloc_trim(0);
    LOG_INFO("{}", "malloctrim End");
}

CameraEntityPtr CameraServiceImpl::GetCamera(const std::string& cameraId) {
    std::shared_lock<std::shared_mutex> lock(mtx_);
    auto it = std::find_if(cameras_.begin(), cameras_.end(),
                           [&](const CameraEntityPtr& cfg) { return cfg->videoChannelId == cameraId; });

    return (it != cameras_.end()) ? *it : nullptr;
}

CameraEntityPtr CameraServiceImpl::GetCamera(const std::string& cameraId) const {
    std::shared_lock<std::shared_mutex> lock(mtx_);
    auto it = std::find_if(cameras_.begin(), cameras_.end(),
                           [&](const CameraEntityPtr& cfg) { return cfg->videoChannelId == cameraId; });

    return (it != cameras_.end()) ? *it : nullptr;
}

std::string CameraServiceImpl::GetVideoFileName(const std::string& id, const std::string& url) {
    return (std::filesystem::path(cosmo::path::GetCameraPath()) / (id + url.substr(url.find_last_of('.'))))
        .string();
}

// ============================================================
//  Image encoding and path utilities
// ============================================================

bool CameraServiceImpl::IsIotNetworkMode() {
    return RunMode::RunModeIotNetwork == ServiceRegistry::Instance().Get<IConfigReadService>().GetRunMode();
}

std::vector<uint8_t> CameraServiceImpl::EncodeJpeg(const VideoFramePtr& frame) {
    return ServiceRegistry::Instance().Get<IVideoFrameCodec>().EncodeJpeg(frame);
}

std::string CameraServiceImpl::GetWebLocalPath(int64_t timestamp) {
    if (timestamp > 0) {
        return cosmo::path::GetWebLocalPath(timestamp);
    }
    return cosmo::path::GetWebLocalPath();
}

std::string CameraServiceImpl::GetWebAccessPath(int64_t timestamp) {
    if (timestamp > 0) {
        return cosmo::path::GetWebAcessPath(timestamp);
    }
    return cosmo::path::GetWebAcessPath();
}

// ============================================================
//  USB camera
// ============================================================

std::vector<cosmo::camera::MsgUsbCameraDevice> CameraServiceImpl::QueryUsbCameraList() {
    namespace fs = std::filesystem;
    std::vector<cosmo::camera::MsgUsbCameraDevice> usb_devices;
    std::regex video_regex("^video([0-9]+)$");

    try {
        const fs::path devDir(usb_device_dir_mock_);
        if (!fs::exists(devDir) || !fs::is_directory(devDir)) {
            return usb_devices;
        }

        const bool is_mock_dir = (usb_device_dir_mock_ != "/dev");
        for (const auto& entry : fs::directory_iterator(devDir)) {
            // In production (/dev), only character devices are valid.
            // In test (mock dir), skip this check since test files are regular files.
            if (!is_mock_dir && !entry.is_character_file()) {
                continue;
            }

            const std::string file_name = entry.path().filename().string();
            std::smatch match;
            if (!std::regex_match(file_name, match, video_regex)) {
                continue;
            }

            int index = -1;
            try {
                index = std::stoi(match[1].str());
            } catch (const std::exception&) {
                continue;
            }
            if (index < 0) {
                continue;
            }

            cosmo::camera::MsgUsbCameraDevice item;
            item.usbDeviceIndex = index;
            item.devicePath     = usb_device_dir_mock_ + "/" + file_name;

            bool is_usable = false;
            if (usb_device_check_mock_) {
                is_usable = usb_device_check_mock_(item.devicePath);
            } else {
                is_usable = IsUsableUsbCameraDevice(item.devicePath);
            }
            if (!is_usable) {
                continue;
            }
            usb_devices.push_back(item);
        }
    } catch (const std::exception& e) {
        LOG_WARN("QueryUsbCameraList failed: {}", e.what());
    }

    std::sort(usb_devices.begin(), usb_devices.end(),
              [](const cosmo::camera::MsgUsbCameraDevice& a, const cosmo::camera::MsgUsbCameraDevice& b) {
                  return a.usbDeviceIndex < b.usbDeviceIndex;
              });

    LOG_INFO("USB camera list result count={}", usb_devices.size());
    return usb_devices;
}

// ============================================================
//  Channel instance accessors
// ============================================================

AlgChannelPtr CameraServiceImpl::GetChannelInst(const std::string& channelId) {
    return ServiceRegistry::Instance().Get<ITaskChannel>().GetChannelInst(channelId);
}

constexpr int kTaskMonitorIntervalMs = 5000;
constexpr int kMemGcIntervalMs       = 60000 * 30;  // 30min GC interval

void CameraServiceImpl::InitCameraEntities() {
    std::lock_guard<std::mutex> lifecycle_lock(lifecycle_mtx_);
    if (stopping_.load(std::memory_order_acquire) || timer_) {
        return;
    }
    LOG_INFO("{}", "CameraServiceImpl InitCameraEntities");
    LoadConfig();
    LoadGroups();
    timer_ = std::make_unique<PeriodicTimer>("CameraMngTimer");
    timer_->Start();
    task_monitor_task_id_ = timer_->Schedule([this]() { CameraTaskMonitor(); }, kTaskMonitorIntervalMs);

    mem_gc_task_id_ = timer_->Schedule([this]() { MemGc(); }, kMemGcIntervalMs);
    LOG_INFO("{}", "CameraServiceImpl InitCameraEntities done");
}

}  // namespace cosmo::service

// JSON serialization for CameraEntity (only device config fields)
namespace cosmo::service {
void from_json(const nlohmann::json& j, CameraEntity& v) {
    if (j.contains("videoChannelId") && !j["videoChannelId"].is_null())
        j.at("videoChannelId").get_to(v.videoChannelId);
    if (j.contains("channelCode") && !j["channelCode"].is_null())
        j.at("channelCode").get_to(v.channelCode);
    if (j.contains("channelType") && !j["channelType"].is_null())
        j.at("channelType").get_to(v.channelType);
    if (j.contains("decoder") && !j["decoder"].is_null())
        j.at("decoder").get_to(v.decoder);
    if (j.contains("motionGateEnabled") && !j["motionGateEnabled"].is_null())
        j.at("motionGateEnabled").get_to(v.motionGateEnabled);
    if (j.contains("motionGateMode") && !j["motionGateMode"].is_null())
        j.at("motionGateMode").get_to(v.motionGateMode);
    if (j.contains("motionGateSensitivity") && !j["motionGateSensitivity"].is_null())
        j.at("motionGateSensitivity").get_to(v.motionGateSensitivity);
    if (j.contains("motionGateMinAreaPercent") && !j["motionGateMinAreaPercent"].is_null())
        j.at("motionGateMinAreaPercent").get_to(v.motionGateMinAreaPercent);
    if (j.contains("motionGateHeartbeatSec") && !j["motionGateHeartbeatSec"].is_null())
        j.at("motionGateHeartbeatSec").get_to(v.motionGateHeartbeatSec);
    if (j.contains("motionGateSampleInterval") && !j["motionGateSampleInterval"].is_null())
        j.at("motionGateSampleInterval").get_to(v.motionGateSampleInterval);
    if (j.contains("url") && !j["url"].is_null())
        j.at("url").get_to(v.url);
    if (j.contains("channelName") && !j["channelName"].is_null())
        j.at("channelName").get_to(v.channelName);
    if (j.contains("channelGroup") && !j["channelGroup"].is_null())
        j.at("channelGroup").get_to(v.channelGroup);
    if (j.contains("groupId") && !j["groupId"].is_null())
        j.at("groupId").get_to(v.groupId);
    if (j.contains("guangtieIndexCode") && !j["guangtieIndexCode"].is_null())
        j.at("guangtieIndexCode").get_to(v.guangtieIndexCode);
    if (j.contains("guangtieRegionIndexCode") && !j["guangtieRegionIndexCode"].is_null())
        j.at("guangtieRegionIndexCode").get_to(v.guangtieRegionIndexCode);
    if (j.contains("guangtieRegionName") && !j["guangtieRegionName"].is_null())
        j.at("guangtieRegionName").get_to(v.guangtieRegionName);
    if (j.contains("guangtieProtocol") && !j["guangtieProtocol"].is_null())
        j.at("guangtieProtocol").get_to(v.guangtieProtocol);
    if (j.contains("guangtieStatusName") && !j["guangtieStatusName"].is_null())
        j.at("guangtieStatusName").get_to(v.guangtieStatusName);
    if (j.contains("guangtieStreamType") && !j["guangtieStreamType"].is_null())
        j.at("guangtieStreamType").get_to(v.guangtieStreamType);
    if (j.contains("guangtieTokenExpireAt") && !j["guangtieTokenExpireAt"].is_null())
        j.at("guangtieTokenExpireAt").get_to(v.guangtieTokenExpireAt);
    if (j.contains("guangtieLastRefreshAt") && !j["guangtieLastRefreshAt"].is_null())
        j.at("guangtieLastRefreshAt").get_to(v.guangtieLastRefreshAt);
    if (j.contains("guangtieGuardEnabled") && !j["guangtieGuardEnabled"].is_null())
        j.at("guangtieGuardEnabled").get_to(v.guangtieGuardEnabled);
}

// Custom from_json for shared_ptr<CameraEntity> — CameraEntity is non-movable
// (has std::atomic, std::mutex, std::thread), so nlohmann's default shared_ptr
// deserialization (which requires T to be move-constructible) won't compile.
void from_json(const nlohmann::json& j, CameraEntityPtr& v) {
    v = std::make_shared<CameraEntity>();
    from_json(j, *v);
}

void to_json(nlohmann::json& j, const CameraEntity& v) {
    j["videoChannelId"] = v.videoChannelId;
    j["channelCode"]    = v.channelCode;
    j["channelType"]    = v.channelType;
    j["decoder"]        = v.decoder;
    j["motionGateEnabled"]        = v.motionGateEnabled;
    j["motionGateMode"]           = v.motionGateMode;
    j["motionGateSensitivity"]    = v.motionGateSensitivity;
    j["motionGateMinAreaPercent"] = v.motionGateMinAreaPercent;
    j["motionGateHeartbeatSec"]   = v.motionGateHeartbeatSec;
    j["motionGateSampleInterval"] = v.motionGateSampleInterval;
    j["url"]            = v.url;
    j["channelName"]    = v.channelName;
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

}  // namespace cosmo::service

// JSON serialization for CameraTask (from CameraTaskMng.cc)
namespace cosmo {
void to_json(nlohmann::json& j, const CameraTask& v) {
    j["algorithmCode"] = v.algorithm_code_;
    j["scheduleId"]    = v.schedule_id_;
    j["algorithmName"] = v.algorithm_name_;
    j["scheduleName"]  = v.schedule_name_;
    j["switch"]        = v.is_enabled_.load();
}

void from_json(const nlohmann::json& j, CameraTask& v) {
    j.at("algorithmCode").get_to(v.algorithm_code_);
    j.at("scheduleId").get_to(v.schedule_id_);
    if (j.contains("algorithmName") && !j["algorithmName"].is_null())
        j.at("algorithmName").get_to(v.algorithm_name_);
    if (j.contains("scheduleName") && !j["scheduleName"].is_null())
        j.at("scheduleName").get_to(v.schedule_name_);
    if (j.contains("switch") && !j["switch"].is_null())
        v.is_enabled_ = j.at("switch").get<bool>();
}

}  // namespace cosmo
