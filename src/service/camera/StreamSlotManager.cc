#include "service/camera/StreamSlotManager.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <limits>

#include "util/EnvUtil.h"
#include "util/Log.h"
#include "util/TimeUtil.h"

namespace cosmo::service::camera {

namespace {

// Admission exists to bound *concurrent upstream handshakes*, not to cap how
// many established streams the device may carry. The Guangtie platform
// rejects a burst of RTSP opens, but it tolerates many long-lived sessions
// once they are staggered (the legacy ZLM deployment kept all channels up).
// A low steady-state ceiling made previews fight background analysis for a
// slot, so analysis and preview both cycled through reconnect loops.
constexpr int kDefaultMaxActive       = 64;
constexpr int kDefaultMaxOpening      = 3;
constexpr int kHardPreviewOvercommit  = 2;
constexpr int kGrantSpacingMs         = 700;
constexpr int kAnalysisDenyMs         = 15000;

int ReadEnvInt(const char* name, int fallback) {
    return util::GetEnvIntOrDefault(name, fallback);
}

}  // namespace

StreamSlotManager& StreamSlotManager::Instance() {
    static StreamSlotManager instance;
    return instance;
}

StreamSlotManager::StreamSlotManager() {
    // A value <= 0 disables admission control.
    configuredMax_ = ReadEnvInt("COSMO_GUANGTIE_MAX_ACTIVE_STREAMS", kDefaultMaxActive);
    configuredMaxOpening_ = ReadEnvInt("COSMO_GUANGTIE_MAX_OPENING_STREAMS", kDefaultMaxOpening);
    configuredMaxOpening_ = std::max(1, configuredMaxOpening_);
    effectiveMax_  = configuredMax_ > 0 ? configuredMax_ : 0;
    if (configuredMax_ > 0) {
        LOG_INFO("[StreamSlot] Guangtie admission enabled: max active={} max opening={}",
                 configuredMax_, configuredMaxOpening_);
    } else {
        LOG_INFO("{}", "[StreamSlot] Guangtie admission disabled");
    }
}

bool StreamSlotManager::Enabled() const {
    return configuredMax_ > 0;
}

int StreamSlotManager::MaxActive() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return effectiveMax_;
}

void StreamSlotManager::SetYieldCallback(std::function<void(const std::string&)> callback) {
    std::lock_guard<std::mutex> lock(mutex_);
    yieldCallback_ = std::move(callback);
}

bool StreamSlotManager::Acquire(const std::string& channelId, bool preview) {
    if (!Enabled() || channelId.empty()) {
        return true;
    }

    std::unique_lock<std::mutex> lock(mutex_);
    const int64_t now = util::GetMilliseconds();

    auto active = active_.find(channelId);
    if (active != active_.end()) {
        active->second.preview    = preview || active->second.preview;
        active->second.revoked    = false;
        active->second.lastUsedMs = now;
        deniedUntilMs_.erase(channelId);
        return true;
    }

    if (!preview) {
        auto denied = deniedUntilMs_.find(channelId);
        if (denied != deniedUntilMs_.end() && now < denied->second) {
            return false;
        }
        if (now < cooldownUntilMs_) {
            deniedUntilMs_[channelId] = cooldownUntilMs_;
            return false;
        }
        if (opening_ >= configuredMaxOpening_) {
            deniedUntilMs_[channelId] = now + 1500;
            return false;
        }
        // Stagger upstream opens.  A restart must not create a burst of 20+
        // simultaneous RTSP handshakes.
        if (now - lastGrantMs_ < kGrantSpacingMs) {
            deniedUntilMs_[channelId] = lastGrantMs_ + kGrantSpacingMs;
            return false;
        }
    }

    if (static_cast<int>(active_.size()) >= effectiveMax_) {
        if (!preview) {
            deniedUntilMs_[channelId] = now + kAnalysisDenyMs;
            return false;
        }

        // Interactive preview wins over background analysis.  Pick the
        // least-recently-used analysis session and ask its demux to yield.
        std::string victim;
        int64_t oldest = std::numeric_limits<int64_t>::max();
        for (auto& [id, entry] : active_) {
            if (entry.preview || entry.revoked) {
                continue;
            }
            if (entry.lastUsedMs < oldest) {
                oldest = entry.lastUsedMs;
                victim = id;
            }
        }
        if (!victim.empty()) {
            active_[victim].revoked = true;
            LOG_INFO("[StreamSlot] preview {} preempts analysis {} (active={}/{})", channelId, victim,
                     active_.size(), effectiveMax_);
            auto callback = yieldCallback_;
            if (callback) {
                lock.unlock();
                callback(victim);
                lock.lock();
            }
            slotCv_.wait_for(lock, std::chrono::milliseconds(2500), [&]() {
                return static_cast<int>(active_.size()) < effectiveMax_ ||
                       active_.find(victim) == active_.end();
            });
        }

        // A demux blocked in ffmpeg may take longer than the bounded wait.  A
        // preview is still allowed to over-commit by a small amount rather
        // than failing in front of the user.
        if (static_cast<int>(active_.size()) >= effectiveMax_ + kHardPreviewOvercommit) {
            deniedUntilMs_[channelId] = now + 2000;
            return false;
        }
        if (static_cast<int>(active_.size()) >= effectiveMax_) {
            LOG_WARN("[StreamSlot] preview {} over-commits: active={}/{}", channelId, active_.size() + 1,
                     effectiveMax_);
        }
    }

    active_[channelId] = Entry{preview, false, true, now};
    ++opening_;
    deniedUntilMs_.erase(channelId);
    lastGrantMs_ = now;
    return true;
}

void StreamSlotManager::Release(const std::string& channelId) {
    if (!Enabled() || channelId.empty()) {
        return;
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = active_.find(channelId);
        if (it != active_.end()) {
            if (it->second.opening) {
                --opening_;
            }
            active_.erase(it);
        }
    }
    slotCv_.notify_all();
}

void StreamSlotManager::SetPreviewPriority(const std::string& channelId, bool preview) {
    if (!Enabled() || channelId.empty()) {
        return;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = active_.find(channelId);
    if (it == active_.end()) {
        return;
    }
    it->second.preview    = preview;
    it->second.revoked    = false;
    it->second.lastUsedMs = util::GetMilliseconds();
}

bool StreamSlotManager::ShouldYield(const std::string& channelId) const {
    if (!Enabled()) {
        return false;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = active_.find(channelId);
    return it != active_.end() && it->second.revoked;
}

bool StreamSlotManager::IsActive(const std::string& channelId) const {
    if (!Enabled()) {
        return false;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    return active_.find(channelId) != active_.end();
}

bool StreamSlotManager::IsQueued(const std::string& channelId) const {
    if (!Enabled() || channelId.empty()) {
        return false;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    if (active_.find(channelId) != active_.end()) {
        return false;
    }
    const int64_t now = util::GetMilliseconds();
    auto denied       = deniedUntilMs_.find(channelId);
    if (denied != deniedUntilMs_.end() && now < denied->second) {
        return true;
    }
    return static_cast<int>(active_.size()) >= effectiveMax_ || opening_ >= configuredMaxOpening_ ||
           now < cooldownUntilMs_;
}

void StreamSlotManager::ReportOpenSuccess(const std::string& channelId) {
    if (!Enabled() || channelId.empty()) {
        return;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    auto active = active_.find(channelId);
    if (active != active_.end() && active->second.opening) {
        active->second.opening = false;
        if (opening_ > 0) {
            --opening_;
        }
    }
    failures_.erase(channelId);
    deniedUntilMs_.erase(channelId);
    const int64_t now = util::GetMilliseconds();
    lastRecoveryMs_ = now;
}

void StreamSlotManager::ReportOpenFailure(const std::string& channelId, bool platformError) {
    if (!Enabled() || channelId.empty()) {
        return;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    const int64_t now = util::GetMilliseconds();
    lastFailureMs_    = now;
    lastRecoveryMs_   = now;
    int& failureCount = failures_[channelId];
    failureCount      = std::min(failureCount + 1, 8);
    const int backoff = std::min(60000, 1000 << std::min(failureCount - 1, 6));
    deniedUntilMs_[channelId] = now + backoff;

    // Per-channel backoff above already throttles a failing source. Do not
    // shrink the global ceiling: most Guangtie rejects come from channels the
    // platform itself reports as offline, and punishing every healthy channel
    // for them starves interactive preview.
    if (!platformError) {
        return;
    }
    lastPlatformFailureMs_ = now;
}

int StreamSlotManager::RetryDelayMs(const std::string& channelId) const {
    if (!Enabled()) {
        return 1000;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    const int64_t now = util::GetMilliseconds();
    int64_t delay     = 1000;
    auto denied       = deniedUntilMs_.find(channelId);
    if (denied != deniedUntilMs_.end()) {
        delay = std::max<int64_t>(delay, denied->second - now);
    }
    if (now < cooldownUntilMs_) {
        delay = std::max<int64_t>(delay, cooldownUntilMs_ - now);
    }
    auto failure = failures_.find(channelId);
    if (failure != failures_.end() && failure->second > 1) {
        delay = std::max<int64_t>(delay, 1000LL << std::min(failure->second - 1, 6));
    }
    return static_cast<int>(std::clamp<int64_t>(delay, 250, 60000));
}

}  // namespace cosmo::service::camera
