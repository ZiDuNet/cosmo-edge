// StreamSlotManager — bounded admission and priority arbitration for live
// stream sessions.
//
// A single upstream pull is fanned out to analysis, preview and recording.
// This manager only limits how many upstream sessions may be open at once.
// Platform preview URLs are short-lived and the Guangdong Railway platform
// rejects bursts of concurrent RTSP sessions with HTTP 500.  Bounding the
// active set and giving an interactive preview priority over background
// analysis keeps the preview path usable when more channels are configured
// than the platform can carry simultaneously.

#pragma once

#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <unordered_map>

#include <condition_variable>

namespace cosmo::service::camera {

class StreamSlotManager {
public:
    static StreamSlotManager& Instance();

    // True when the caller should use admission control.  Non-Guangtie sources
    // are not limited by this manager.
    [[nodiscard]] bool Enabled() const;
    [[nodiscard]] int MaxActive() const;

    // Non-blocking for analysis.  Preview may wait briefly for a background
    // stream to yield, then temporarily over-commits if it cannot.
    bool Acquire(const std::string& channelId, bool preview);
    void Release(const std::string& channelId);

    // Promote/demote an already-open session.  A queued channel remembers the
    // flag so its next Acquire is treated as interactive.
    void SetPreviewPriority(const std::string& channelId, bool preview);

    // A demux thread calls this between packets.  Returning true means it must
    // close its stream and release the slot so a preview can proceed.
    [[nodiscard]] bool ShouldYield(const std::string& channelId) const;

    [[nodiscard]] bool IsActive(const std::string& channelId) const;
    [[nodiscard]] bool IsQueued(const std::string& channelId) const;

    void ReportOpenSuccess(const std::string& channelId);
    void ReportOpenFailure(const std::string& channelId, bool platformError);

    // Suggested retry delay after a failed open, including global cooldown.
    [[nodiscard]] int RetryDelayMs(const std::string& channelId) const;

    void SetYieldCallback(std::function<void(const std::string&)> callback);

private:
    StreamSlotManager();

    struct Entry {
        bool preview{false};
        bool revoked{false};
        bool opening{false};
        int64_t lastUsedMs{0};
    };

    mutable std::mutex mutex_;
    std::condition_variable slotCv_;
    std::unordered_map<std::string, Entry> active_;
    // Channels denied a slot recently.  Prevents a queued analysis channel
    // from re-running the full acquisition path on every frame.
    std::unordered_map<std::string, int64_t> deniedUntilMs_;
    std::unordered_map<std::string, int> failures_;
    std::function<void(const std::string&)> yieldCallback_;

    int configuredMax_{0};
    int configuredMaxOpening_{0};
    int effectiveMax_{0};
    int opening_{0};
    int64_t cooldownUntilMs_{0};
    int64_t lastGrantMs_{0};
    int64_t lastPlatformFailureMs_{0};
    int64_t lastFailureMs_{0};
    int platformFailureBurst_{0};
    int64_t lastRecoveryMs_{0};
};

}  // namespace cosmo::service::camera
