// WorkerBudget.h — process-wide inference worker admission and eviction.
//
// Every resident model instance holds one worker slot. Pools register an
// evictor that can drop an idle instance under pressure, so a host configured
// with N workers rotates N instances across any number of models instead of
// loading every model once and exhausting memory.

#pragma once

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "nlohmann/json.hpp"
#include "util/Log.h"

namespace cosmo {

class WorkerBudget {
public:
    struct Snapshot {
        size_t capacity{0};
        size_t used{0};
        size_t waiting{0};
        size_t per_model_limit{0};
        size_t evictions{0};
        size_t timeouts{0};
        int queue_timeout_ms{0};
        std::map<std::string, size_t> by_model;
    };

    class Slot {
    public:
        Slot(WorkerBudget* owner, std::string model) : owner_(owner), model_(std::move(model)) {}
        ~Slot() {
            if (owner_)
                owner_->Release(model_);
        }
        Slot(const Slot&)            = delete;
        Slot& operator=(const Slot&) = delete;

    private:
        WorkerBudget* owner_;
        std::string model_;
    };

    using SlotPtr = std::shared_ptr<Slot>;

    static WorkerBudget& Instance() {
        static WorkerBudget instance;
        return instance;
    }

    void ConfigureFromEnvironment() {
        size_t capacity = 0;
        size_t per_model = 4;
        int timeout_ms  = 1500;

        if (const char* value = std::getenv("COSMO_INFERENCE_MAX_WORKERS"))
            capacity = ParseSize(value, 0);
        if (const char* value = std::getenv("COSMO_INFERENCE_MAX_WORKERS_PER_MODEL"))
            per_model = ParseSize(value, 4);
        if (const char* value = std::getenv("COSMO_INFERENCE_QUEUE_TIMEOUT_MS"))
            timeout_ms = static_cast<int>(ParseSize(value, 1500));

        const std::string path = ConfigPath();
        std::ifstream input(path);
        if (input) {
            try {
                nlohmann::json json;
                input >> json;
                if (json.contains("max_workers") && json["max_workers"].is_number_unsigned())
                    capacity = json["max_workers"].get<size_t>();
                if (json.contains("max_workers_per_model") &&
                    json["max_workers_per_model"].is_number_unsigned())
                    per_model = json["max_workers_per_model"].get<size_t>();
                if (json.contains("queue_timeout_ms") && json["queue_timeout_ms"].is_number_integer())
                    timeout_ms = std::max(0, json["queue_timeout_ms"].get<int>());
            } catch (const std::exception& error) {
                LOG_WARN("[WorkerBudget] Invalid {}: {}", path, error.what());
            }
        }

        if (capacity == 0)
            capacity = AutoCapacity();
        if (per_model == 0)
            per_model = capacity;

        {
            std::lock_guard<std::mutex> lock(mutex_);
            capacity_      = std::max<size_t>(1, capacity);
            per_model_     = std::max<size_t>(1, per_model);
            queue_timeout_ = std::max(0, timeout_ms);
            configured_    = true;
        }
        LOG_INFO("[WorkerBudget] capacity={} per_model={} queue_timeout_ms={}", capacity_, per_model_,
                 queue_timeout_);
    }

    void SetLimits(size_t capacity, size_t per_model, int queue_timeout_ms) {
        std::lock_guard<std::mutex> lock(mutex_);
        capacity_      = std::max<size_t>(1, capacity);
        per_model_     = std::max<size_t>(1, per_model);
        queue_timeout_ = std::max(0, queue_timeout_ms);
        configured_    = true;
        condition_.notify_all();
    }

    bool SaveToDisk(size_t capacity, size_t per_model, int queue_timeout_ms) {
        const std::string path = ConfigPath();
        try {
            const auto parent = path.substr(0, path.find_last_of('/'));
            if (!parent.empty())
                std::filesystem::create_directories(parent);
            nlohmann::json json;
            json["max_workers"]           = capacity;
            json["max_workers_per_model"] = per_model;
            json["queue_timeout_ms"]      = queue_timeout_ms;
            std::ofstream output(path, std::ios::trunc);
            if (!output)
                return false;
            output << json.dump(2);
            return output.good();
        } catch (const std::exception& error) {
            LOG_WARN("[WorkerBudget] Failed to save {}: {}", path, error.what());
            return false;
        }
    }

    [[nodiscard]] size_t PerModelLimit() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return per_model_;
    }

    [[nodiscard]] int QueueTimeoutMs() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return queue_timeout_;
    }

    [[nodiscard]] size_t Capacity() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return capacity_;
    }

    /// Reserve one worker slot. timeout_ms == 0 means "do not wait"; a negative
    /// value waits until a slot becomes available.
    bool TryReserve(const void* owner_key, const std::string& model, int timeout_ms, SlotPtr& slot) {
        std::unique_lock<std::mutex> lock(mutex_);
        if (CanAdmitLocked(model)) {
            return PublishLocked(model, slot);
        }
        if (timeout_ms == 0) {
            ++timeouts_;
            return false;
        }

        const auto deadline = timeout_ms < 0
                                  ? std::chrono::steady_clock::time_point::max()
                                  : std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
        ++waiting_;

        while (!CanAdmitLocked(model)) {
            const auto found         = by_model_.find(model);
            const size_t model_used  = found == by_model_.end() ? 0 : found->second;
            const bool model_blocked = model_used >= per_model_;
            const bool global_blocked = used_ >= capacity_;
            if (!model_blocked && !global_blocked) {
                break;
            }

            std::vector<std::pair<uint64_t, std::function<bool()>>> candidates;
            candidates.reserve(evictors_.size());
            for (const auto& [key, evictor] : evictors_) {
                if (key == owner_key) {
                    continue;
                }
                // A per-model limit can only be relieved by evicting an idle
                // instance of the same model. A global limit can be relieved
                // by evicting the least-recently-used model.
                if (model_blocked && evictor.model != model) {
                    continue;
                }
                candidates.emplace_back(last_used_[evictor.model], evictor.fn);
            }
            std::sort(candidates.begin(), candidates.end(),
                      [](const auto& lhs, const auto& rhs) { return lhs.first < rhs.first; });

            lock.unlock();
            bool evicted = false;
            for (auto& [stamp, evictor] : candidates) {
                (void)stamp;
                if (evictor()) {
                    evicted = true;
                    break;
                }
            }
            lock.lock();

            if (CanAdmitLocked(model)) {
                --waiting_;
                if (evicted) {
                    ++evictions_;
                }
                return PublishLocked(model, slot);
            }
            if (std::chrono::steady_clock::now() >= deadline) {
                --waiting_;
                ++timeouts_;
                return false;
            }

            const auto slice = evicted ? std::chrono::milliseconds(1) : std::chrono::milliseconds(10);
            condition_.wait_for(lock, slice);
        }

        --waiting_;
        return PublishLocked(model, slot);
    }

    void Touch(const std::string& model) {
        std::lock_guard<std::mutex> lock(mutex_);
        last_used_[model] = ++clock_;
    }

    void RegisterEvictor(const void* owner_key, const std::string& model,
                         std::function<bool()> evictor) {
        std::lock_guard<std::mutex> lock(mutex_);
        evictors_[owner_key] = Evictor{model, std::move(evictor)};
    }

    void UnregisterEvictor(const void* owner_key) {
        std::lock_guard<std::mutex> lock(mutex_);
        evictors_.erase(owner_key);
    }

    [[nodiscard]] Snapshot Stats() const {
        std::lock_guard<std::mutex> lock(mutex_);
        Snapshot snapshot;
        snapshot.capacity        = capacity_;
        snapshot.used            = used_;
        snapshot.waiting         = waiting_;
        snapshot.per_model_limit = per_model_;
        snapshot.evictions       = evictions_;
        snapshot.timeouts        = timeouts_;
        snapshot.queue_timeout_ms = queue_timeout_;
        snapshot.by_model        = by_model_;
        return snapshot;
    }

private:
    WorkerBudget() = default;

    bool CanAdmitLocked(const std::string& model) const {
        if (!configured_) {
            return true;
        }
        if (used_ >= capacity_) {
            return false;
        }
        const auto found = by_model_.find(model);
        const size_t model_used = found == by_model_.end() ? 0 : found->second;
        return model_used < per_model_;
    }

    static std::string ConfigPath() {
        const char* data_dir = std::getenv("COSMO_DATA_DIR");
        return std::string(data_dir ? data_dir : ".") + "/config/inference_scheduler.json";
    }

    static size_t ParseSize(const char* value, size_t fallback) {
        try {
            return static_cast<size_t>(std::stoull(value));
        } catch (...) {
            return fallback;
        }
    }

    static size_t AutoCapacity() {
        const unsigned hardware = std::thread::hardware_concurrency();
        size_t capacity         = std::max<size_t>(2, hardware / 2);
        if (std::ifstream("/dev/nvidiactl").good())
            capacity = std::min<size_t>(8, std::max<size_t>(4, capacity));
        else if (std::ifstream("/dev/kfd").good())
            capacity = std::min<size_t>(8, std::max<size_t>(4, capacity));
        else
            capacity = std::min<size_t>(8, capacity);
        return capacity;
    }

    bool PublishLocked(const std::string& model, SlotPtr& slot) {
        ++used_;
        ++by_model_[model];
        last_used_[model] = ++clock_;
        slot = std::make_shared<Slot>(this, model);
        return true;
    }

    void Release(const std::string& model) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (used_ > 0)
            --used_;
        const auto iter = by_model_.find(model);
        if (iter != by_model_.end()) {
            if (iter->second > 0 && --iter->second == 0)
                by_model_.erase(iter);
        }
        condition_.notify_one();
    }

    mutable std::mutex mutex_;
    std::condition_variable condition_;
    bool configured_{false};
    size_t capacity_{1};
    size_t per_model_{4};
    size_t used_{0};
    size_t waiting_{0};
    size_t evictions_{0};
    size_t timeouts_{0};
    int queue_timeout_{1500};
    std::map<std::string, size_t> by_model_;
    struct Evictor {
        std::string model;
        std::function<bool()> fn;
    };

    std::map<const void*, Evictor> evictors_;
    std::map<std::string, uint64_t> last_used_;
    uint64_t clock_{0};
};

}  // namespace cosmo
