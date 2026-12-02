// GuangtieStreamKeeper — renews short-lived Guangtie preview URLs after a
// stream failure. It never rotates a healthy stream proactively.

#include "service/camera/GuangtieStreamKeeper.h"

#include <algorithm>
#include <chrono>
#include <exception>
#include <unordered_set>

#include "service/camera/ICameraDeviceCrud.h"
#include "util/Log.h"
#include "util/TimeUtil.h"
#include "util/dto/ChannelStatusDto.h"

namespace cosmo::service {

namespace {

constexpr int kMaxCameraScan              = 4096;
constexpr int kMaxBackoffSeconds          = 120;
constexpr int64_t kBackgroundRenewCooldownMs = 120000;

bool IsDemuxFailure(int status) {
    return status == static_cast<int>(camera::AlgDemuxStatus::AlgDemuxOpenFailed) ||
           status == static_cast<int>(camera::AlgDemuxStatus::AlgDemuxReadFailed) ||
           status == static_cast<int>(camera::AlgDemuxStatus::AlgDemuxReadEnd) ||
           status == static_cast<int>(camera::AlgDemuxStatus::AlgDemuxInvalidUrl) ||
           status == static_cast<int>(camera::AlgDemuxStatus::AlgDemuxOpenUnauthorized);
}

}  // namespace

GuangtieStreamKeeper::GuangtieStreamKeeper(ICameraDeviceCrud& crud, PreviewFetcher fetcher,
                                           int intervalSeconds)
    : crud_(crud), fetcher_(std::move(fetcher)), interval_seconds_(std::max(1, intervalSeconds)) {}

GuangtieStreamKeeper::~GuangtieStreamKeeper() {
    Stop();
}

void GuangtieStreamKeeper::Start() {
    if (started_.exchange(true)) {
        return;
    }
    stopping_.store(false);
    thread_ = std::thread([this]() { Run(); });
}

void GuangtieStreamKeeper::Stop() {
    if (!started_.exchange(false)) {
        return;
    }
    {
        std::lock_guard<std::mutex> lock(wait_mtx_);
        stopping_.store(true);
    }
    wait_cv_.notify_all();
    if (thread_.joinable()) {
        thread_.join();
    }
}

void GuangtieStreamKeeper::Kick() {
    {
        std::lock_guard<std::mutex> lock(wait_mtx_);
        kick_ = true;
    }
    wait_cv_.notify_one();
}

bool GuangtieStreamKeeper::RefreshChannel(const std::string& channelId) {
    if (!fetcher_ || channelId.empty()) {
        return false;
    }

    MsgCameraInfo camera;
    if (!FindCachedCamera(channelId, camera)) {
        size_t total = 0;
        std::vector<MsgCameraInfo> cameras;
        try {
            cameras = crud_.Query("", -1, 1, kMaxCameraScan, total);
        } catch (const std::exception& error) {
            LOG_WARN("{}", std::string("Guangtie immediate refresh query failed: ") + error.what());
            return false;
        }
        CacheCameras(cameras);
        if (!FindCachedCamera(channelId, camera)) {
            return false;
        }
    }

    return RenewCamera(camera);
}

void GuangtieStreamKeeper::SweepOnce() {
    Sweep();
}

void GuangtieStreamKeeper::Run() {
    while (!stopping_.load()) {
        Sweep();

        std::unique_lock<std::mutex> lock(wait_mtx_);
        wait_cv_.wait_for(lock, std::chrono::seconds(interval_seconds_),
                          [this]() { return stopping_.load() || kick_; });
        kick_ = false;
    }
}

bool GuangtieStreamKeeper::ShouldRenew(const MsgCameraInfo& camera) const {
    if (!camera.guangtieGuardEnabled) {
        return false;
    }
    // An idle camera has no demuxer consuming its URL.  Refreshing every idle
    // camera when its short token expires would hammer the platform (52
    // cameras => 52 API calls per minute) without making any preview faster.
    // Renew on an actual consumer failure or when a preview asks explicitly;
    // that is the same "repair only broken streams" policy as the legacy
    // ZLM-backed guard.
    return camera.url.empty() || IsDemuxFailure(camera.dataStatus);
}

bool GuangtieStreamKeeper::RenewCamera(const MsgCameraInfo& camera) {
    const std::string& index_code =
        camera.guangtieIndexCode.empty() ? camera.videoChannelId : camera.guangtieIndexCode;
    if (index_code.empty()) {
        return false;
    }

    {
        std::lock_guard<std::mutex> lock(renew_mtx_);
        AttemptState& state = attempts_[index_code];
        state.attempted      = true;
        state.lastAttempt    = std::chrono::steady_clock::now();
        state.lastRenewAtMs  = util::GetMilliseconds();
    }
    try {
        const int stream_type = camera.guangtieStreamType > 0 ? camera.guangtieStreamType : 1;
        const GuangtiePreview preview = fetcher_(index_code, stream_type);
        if (preview.url.empty()) {
            throw GuangtieError("EMPTY_URL", "广铁取流失败：平台返回空地址");
        }

        MsgCameraInfo updated = camera;
        // The URL fetch can take seconds; only stream-owned fields are written
        // back so a concurrent edit is not overwritten.
        updated.channelName.clear();
        updated.channelCode.clear();
        updated.channelGroup.clear();
        updated.guangtieIndexCode     = index_code;
        updated.url                   = preview.url;
        updated.guangtieProtocol      = preview.protocol;
        updated.guangtieStreamType    = preview.streamType;
        updated.guangtieTokenExpireAt = preview.tokenExpireAt;
        updated.guangtieLastRefreshAt = util::GetMilliseconds();
        updated.guangtieGuardEnabled  = true;
        const auto result             = crud_.Update(updated);
        if (result != util::ErrorEnum::Success) {
            throw std::runtime_error(util::ErrorEnumName(result));
        }
        // A fresh URL is not proof that the stream opened.  Keep the failure
        // counter growing until a sweep observes a healthy demux; otherwise a
        // camera whose platform URL always returns 5xx would be re-signed every
        // 15 seconds.  A healthy stream clears the counter in Sweep().
        {
            std::lock_guard<std::mutex> lock(renew_mtx_);
            AttemptState& state = attempts_[index_code];
            state.failures = std::min(state.failures + 1, 16);
        }
        LOG_INFO("[{}] Guangtie preview URL renewed", camera.videoChannelId);
        return true;
    } catch (const std::exception& error) {
        {
            std::lock_guard<std::mutex> lock(renew_mtx_);
            AttemptState& state = attempts_[index_code];
            state.failures = std::min(state.failures + 1, 16);
        }
        LOG_WARN("[{}] Guangtie preview renewal failed: {}", camera.videoChannelId, error.what());
        return false;
    }
}

void GuangtieStreamKeeper::CacheCameras(const std::vector<MsgCameraInfo>& cameras) {
    std::lock_guard<std::mutex> lock(cache_mtx_);
    camera_cache_.clear();
    for (const auto& camera : cameras) {
        if (camera.channelType != MsgCameraType::MsgCameraTypeGuangtie) {
            continue;
        }
        if (!camera.videoChannelId.empty()) {
            camera_cache_[camera.videoChannelId] = camera;
        }
        if (!camera.guangtieIndexCode.empty()) {
            camera_cache_[camera.guangtieIndexCode] = camera;
        }
    }
}

bool GuangtieStreamKeeper::FindCachedCamera(const std::string& channelId,
                                            MsgCameraInfo& camera) const {
    std::lock_guard<std::mutex> lock(cache_mtx_);
    auto it = camera_cache_.find(channelId);
    if (it == camera_cache_.end()) {
        return false;
    }
    camera = it->second;
    return true;
}

int GuangtieStreamKeeper::BackoffMs(const AttemptState& state) const {
    if (state.failures <= 0) {
        return 0;
    }
    const int shift   = std::min(state.failures - 1, 5);
    const int seconds = std::min(kMaxBackoffSeconds, 1 << shift);
    return seconds * 1000;
}

void GuangtieStreamKeeper::Sweep() {
    if (!fetcher_) {
        return;
    }

    size_t total = 0;
    std::vector<MsgCameraInfo> cameras;
    try {
        cameras = crud_.Query("", -1, 1, kMaxCameraScan, total);
    } catch (const std::exception& error) {
        LOG_WARN("{}", std::string("Guangtie guard camera query failed: ") + error.what());
        return;
    }
    CacheCameras(cameras);

    const std::size_t camera_count = cameras.size();
    const std::size_t start        = camera_count == 0 ? 0 : sweep_cursor_++ % camera_count;
    std::unordered_set<std::string> seen;
    seen.reserve(camera_count);
    for (std::size_t offset = 0; offset < camera_count; ++offset) {
        const auto& camera = cameras[(start + offset) % camera_count];
        if (stopping_.load()) {
            break;
        }
        if (camera.channelType != MsgCameraType::MsgCameraTypeGuangtie) {
            continue;
        }
        const std::string& index_code =
            camera.guangtieIndexCode.empty() ? camera.videoChannelId : camera.guangtieIndexCode;
        if (index_code.empty()) {
            continue;
        }
        seen.insert(index_code);
        if (!ShouldRenew(camera)) {
            // Keep the cooldown timestamp while the camera is healthy.  If it
            // flaps again a few seconds later we must not immediately re-sign
            // it just because the failure counter was cleared.
            std::lock_guard<std::mutex> renew_lock(renew_mtx_);
            auto it = attempts_.find(index_code);
            if (it != attempts_.end()) {
                it->second.failures  = 0;
                it->second.attempted = false;
            }
            continue;
        }
        bool renew_now = false;
        {
            std::lock_guard<std::mutex> renew_lock(renew_mtx_);
            AttemptState& state = attempts_[index_code];
            const auto now      = std::chrono::steady_clock::now();
            if (state.attempted &&
                now - state.lastAttempt < std::chrono::milliseconds(BackoffMs(state))) {
                continue;
            }
            // Do not re-sign the same camera in the background more than once
            // every two minutes.  A source that connects briefly and then
            // fails would otherwise clear the backoff on every healthy sweep
            // and generate a renewal storm.  Manual preview refresh bypasses
            // this cooldown.
            if (state.lastRenewAtMs > 0 &&
                util::GetMilliseconds() - state.lastRenewAtMs < kBackgroundRenewCooldownMs) {
                continue;
            }
            renew_now = true;
        }
        if (renew_now) {
            RenewCamera(camera);
        }
    }

    std::lock_guard<std::mutex> renew_lock(renew_mtx_);
    for (auto it = attempts_.begin(); it != attempts_.end();) {
        if (seen.count(it->first) == 0) {
            it = attempts_.erase(it);
        } else {
            ++it;
        }
    }
}

}  // namespace cosmo::service
