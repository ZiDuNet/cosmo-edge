// GuangtieStreamKeeper — renews short-lived Guangtie preview URLs after a
// stream failure. It never rotates a healthy stream proactively.
#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>

#include "service/camera/GuangtieClient.h"
#include "util/dto/CameraMsgTypes.h"

namespace cosmo::service {

class ICameraDeviceCrud;

class GuangtieStreamKeeper {
public:
    using PreviewFetcher = std::function<GuangtiePreview(const std::string&, int)>;

    GuangtieStreamKeeper(ICameraDeviceCrud& crud, PreviewFetcher fetcher, int intervalSeconds);
    ~GuangtieStreamKeeper();

    GuangtieStreamKeeper(const GuangtieStreamKeeper&)            = delete;
    GuangtieStreamKeeper& operator=(const GuangtieStreamKeeper&) = delete;

    void Start();
    void Stop();
    void Kick();
    /// Renew one camera immediately by local channel id or platform index code.
    /// Returns true when a fresh preview URL was fetched and persisted.  This
    /// lets the preview path repair an expired token instead of waiting for the
    /// next background sweep.
    bool RefreshChannel(const std::string& channelId);
    /// Runs one renewal sweep synchronously. The background loop calls this
    /// through Run(); exposing it keeps renewal policy testable.
    void SweepOnce();

private:
    struct AttemptState {
        int failures{0};
        bool attempted{false};
        std::chrono::steady_clock::time_point lastAttempt{};
        int64_t lastRenewAtMs{0};
    };

    void Run();
    void Sweep();
    bool RenewCamera(const MsgCameraInfo& camera);
    bool ShouldRenew(const MsgCameraInfo& camera) const;
    int BackoffMs(const AttemptState& state) const;
    void CacheCameras(const std::vector<MsgCameraInfo>& cameras);
    bool FindCachedCamera(const std::string& channelId, MsgCameraInfo& camera) const;

    ICameraDeviceCrud& crud_;
    PreviewFetcher fetcher_;
    int interval_seconds_;

    std::atomic<bool> stopping_{false};
    std::atomic<bool> started_{false};
    std::mutex wait_mtx_;
    std::condition_variable wait_cv_;
    std::mutex renew_mtx_;
    mutable std::mutex cache_mtx_;
    bool kick_{false};
    std::thread thread_;
    std::size_t sweep_cursor_{0};
    std::unordered_map<std::string, AttemptState> attempts_;
    std::unordered_map<std::string, MsgCameraInfo> camera_cache_;
};

}  // namespace cosmo::service
