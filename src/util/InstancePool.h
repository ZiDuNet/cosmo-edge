// InstancePool.h — Template-based instance pool with auto-scaling.

#pragma once

#include <algorithm>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "infer/WorkerBudget.h"
#include "util/ErrorCode.h"
#include "util/Log.h"
#include "util/TimingConstants.h"

namespace cosmo {

template <typename T, typename PTR>
class InstancePool {
public:
    explicit InstancePool(const std::string& name, size_t inst_per_tasks = 10, size_t max_inst_count = 4);
    ~InstancePool();
    PTR GetInst(const std::string& atomic_code, const std::string& cfg_path, const std::string& model_path,
                int timeout_ms = 1000);
    void ReturnInst(PTR inst);

    void CreateTask(const std::string& atomic_code, const std::string& cfg_path,
                    const std::string& model_path);
    void DeleteTask();
    void SetMaxInstCount(size_t max_inst_count);

private:
    enum class CreatePurpose { kPrewarm, kAcquire };
    enum class CreateStatus { kCreated, kSkipped, kInitFailed };

    struct CreateResult {
        CreateStatus status;
        PTR inst;
    };

    struct Entry {
        PTR inst;
        WorkerBudget::SlotPtr slot;
    };

    struct CreationReservation {
        explicit CreationReservation(InstancePool& owner) : pool_(owner) {}
        ~CreationReservation() {
            if (active_) {
                std::lock_guard<std::mutex> lock(pool_.mtx_);
                CompleteLocked();
            }
        }
        CreationReservation(const CreationReservation&)            = delete;
        CreationReservation& operator=(const CreationReservation&) = delete;

        void ReserveLocked() {
            ++pool_.creating_count_;
            active_ = true;
        }

        void CompleteLocked() {
            --pool_.creating_count_;
            active_ = false;
        }

    private:
        InstancePool& pool_;
        bool active_{false};
    };

    size_t DesiredInstCountLocked() const;
    CreateResult TryCreateInst(const std::string& atomic_code, const std::string& cfg_path,
                               const std::string& model_path, CreatePurpose purpose);
    void TrimFreeInstsLocked(std::vector<Entry>& retired);
    bool EvictOneIdle();
    void LogState() const;

    mutable std::mutex mtx_;
    std::string name_;
    size_t inst_per_tasks_{10};
    size_t max_inst_count_{1};
    int64_t task_count_{0};
    size_t creating_count_{0};
    std::vector<Entry> using_insts_;
    std::vector<Entry> free_insts_;
    size_t pending_acquires_{0};
};

template <typename T, typename PTR>
InstancePool<T, PTR>::InstancePool(const std::string& name, size_t inst_per_tasks, size_t max_inst_count)
    : name_(name), inst_per_tasks_(inst_per_tasks), max_inst_count_(max_inst_count) {
    LOG_INFO("{} inst_per_tasks:{} max_inst_count:{}", name_, inst_per_tasks_, max_inst_count_);
    WorkerBudget::Instance().RegisterEvictor(this, name_, [this]() { return EvictOneIdle(); });
}

template <typename T, typename PTR>
InstancePool<T, PTR>::~InstancePool() {
    WorkerBudget::Instance().UnregisterEvictor(this);
    std::vector<Entry> retired;
    {
        std::lock_guard<std::mutex> lock(mtx_);
        retired.swap(free_insts_);
        retired.insert(retired.end(), using_insts_.begin(), using_insts_.end());
        using_insts_.clear();
    }
}

template <typename T, typename PTR>
void InstancePool<T, PTR>::CreateTask(const std::string& atomic_code, const std::string& cfg_path,
                                      const std::string& model_path) {
    {
        std::lock_guard<std::mutex> lock(mtx_);
        ++task_count_;
    }
    TryCreateInst(atomic_code, cfg_path, model_path, CreatePurpose::kPrewarm);
    LogState();
}

template <typename T, typename PTR>
void InstancePool<T, PTR>::DeleteTask() {
    std::vector<Entry> retired;
    bool excess_delete = false;
    {
        std::lock_guard<std::mutex> lock(mtx_);
        if (task_count_ > 0) {
            --task_count_;
        } else {
            excess_delete = true;
        }
        TrimFreeInstsLocked(retired);
    }
    retired.clear();
    if (excess_delete) {
        LOG_WARN("{} DeleteTask without a registered task", name_);
    }
    LogState();
}

template <typename T, typename PTR>
void InstancePool<T, PTR>::SetMaxInstCount(size_t max_inst_count) {
    std::vector<Entry> retired;
    {
        std::lock_guard<std::mutex> lock(mtx_);
        max_inst_count_ = std::max<size_t>(1, max_inst_count);
        TrimFreeInstsLocked(retired);
    }
    retired.clear();
    LogState();
}

template <typename T, typename PTR>
size_t InstancePool<T, PTR>::DesiredInstCountLocked() const {
    if (task_count_ == 0) {
        return 0;
    }
    if (inst_per_tasks_ == 0) {
        return max_inst_count_;
    }
    const auto tasks   = static_cast<uint64_t>(task_count_);
    const auto desired = tasks / inst_per_tasks_ + (tasks % inst_per_tasks_ != 0);
    return static_cast<size_t>(std::min<uint64_t>(max_inst_count_, desired));
}

template <typename T, typename PTR>
typename InstancePool<T, PTR>::CreateResult InstancePool<T, PTR>::TryCreateInst(
    const std::string& atomic_code, const std::string& cfg_path, const std::string& model_path,
    CreatePurpose purpose) {
    // Unpublished models are destroyed before their reservation is released.
    CreationReservation reservation(*this);
    PTR inst;
    std::vector<Entry> retired;
    {
        std::lock_guard<std::mutex> lock(mtx_);
        const auto reserved = using_insts_.size() + free_insts_.size() + creating_count_;
        if (reserved >= max_inst_count_) {
            return {CreateStatus::kSkipped, nullptr};
        }
        size_t desired = DesiredInstCountLocked();
        if (desired == 0 && purpose == CreatePurpose::kAcquire) {
            // Callers that do not register a task (for example face-library
            // one-shot inference) may still borrow up to the model cap.
            desired = max_inst_count_;
        }
        if (reserved >= desired) {
            return {CreateStatus::kSkipped, nullptr};
        }
        reservation.ReserveLocked();
    }

    WorkerBudget::SlotPtr slot;
    const int timeout = purpose == CreatePurpose::kAcquire ? WorkerBudget::Instance().QueueTimeoutMs() : 0;
    if (!WorkerBudget::Instance().TryReserve(this, name_, timeout, slot)) {
        std::lock_guard<std::mutex> lock(mtx_);
        reservation.CompleteLocked();
        return {CreateStatus::kSkipped, nullptr};
    }

    inst           = std::make_shared<T>(atomic_code, cfg_path, model_path);
    const auto ret = inst->Init();
    if (ret != util::ErrorEnum::Success) {
        LOG_WARN("{} Create Inst Failed. ret:{}", name_, ret);
        return {CreateStatus::kInitFailed, nullptr};
    }

    {
        std::lock_guard<std::mutex> lock(mtx_);
        if (purpose == CreatePurpose::kPrewarm) {
            // Prefer a completed model over other, still unverified creations.
            if (using_insts_.size() + free_insts_.size() >= DesiredInstCountLocked()) {
                return {CreateStatus::kSkipped, nullptr};
            }
            free_insts_.push_back({inst, slot});
        } else {
            // Complete the requested borrow even if its registration has ended.
            // Allocate retirement storage before publishing to keep failure atomic.
            retired.reserve(free_insts_.size());
            using_insts_.push_back({inst, slot});
            TrimFreeInstsLocked(retired);
        }
        reservation.CompleteLocked();
    }
    retired.clear();
    // No potentially throwing logging after publishing a borrow to its caller.
    return {CreateStatus::kCreated, purpose == CreatePurpose::kAcquire ? std::move(inst) : PTR{}};
}

template <typename T, typename PTR>
void InstancePool<T, PTR>::TrimFreeInstsLocked(std::vector<Entry>& retired) {
    const auto desired = DesiredInstCountLocked();
    const auto keep    = desired > using_insts_.size() ? desired - using_insts_.size() : 0;
    if (free_insts_.size() <= keep) {
        return;
    }
    // Each caller supplies an empty retirement vector.
    if (keep == 0) {
        retired.swap(free_insts_);
        return;
    }
    retired.reserve(free_insts_.size() - keep);
    while (free_insts_.size() > keep) {
        retired.push_back(std::move(free_insts_.back()));
        free_insts_.pop_back();
    }
}

template <typename T, typename PTR>
bool InstancePool<T, PTR>::EvictOneIdle() {
    Entry retired;
    {
        std::lock_guard<std::mutex> lock(mtx_);
        if (pending_acquires_ > 0 || free_insts_.empty())
            return false;
        retired = std::move(free_insts_.back());
        free_insts_.pop_back();
    }
    // The instance and its worker slot are released after the pool lock.
    retired.inst.reset();
    retired.slot.reset();
    LogState();
    return true;
}

template <typename T, typename PTR>
void InstancePool<T, PTR>::LogState() const {
    int64_t tasks;
    size_t instances;
    size_t creating;
    size_t max_instances;
    {
        std::lock_guard<std::mutex> lock(mtx_);
        tasks         = task_count_;
        instances     = using_insts_.size() + free_insts_.size();
        creating      = creating_count_;
        max_instances = max_inst_count_;
    }
    LOG_INFO("{} inst_per_tasks:{} max_inst_count:{} TaskCount:{} InstCount:{} CreatingCount:{}", name_,
             inst_per_tasks_, max_instances, tasks, instances, creating);
}

template <typename T, typename PTR>
PTR InstancePool<T, PTR>::GetInst(const std::string& atomic_code, const std::string& cfg_path,
                                  const std::string& model_path, int timeout_ms) {
    int count = 1;
    if (timeout_ms < 0) {
        count = 100000000;
    } else if (timeout_ms > 10) {
        count = timeout_ms / 10;
    }

    int index = 0;
    {
        std::lock_guard<std::mutex> lock(mtx_);
        ++pending_acquires_;
    }
    struct PendingGuard {
        InstancePool& pool;
        ~PendingGuard() {
            std::lock_guard<std::mutex> lock(pool.mtx_);
            if (pool.pending_acquires_ > 0)
                --pool.pending_acquires_;
        }
    } guard{*this};

    while (index++ < count) {
        bool needs_creation = false;
        {
            std::lock_guard<std::mutex> lock(mtx_);
            if (!free_insts_.empty()) {
                auto entry = free_insts_.back();
                using_insts_.push_back(entry);
                free_insts_.pop_back();
                WorkerBudget::Instance().Touch(name_);
                return entry.inst;
            }
            const size_t resident = using_insts_.size() + free_insts_.size();
            size_t desired        = DesiredInstCountLocked();
            if (desired == 0)
                desired = max_inst_count_;
            needs_creation = creating_count_ == 0 && resident < desired && resident < max_inst_count_;
        }
        if (needs_creation) {
            auto result = TryCreateInst(atomic_code, cfg_path, model_path, CreatePurpose::kAcquire);
            if (result.status == CreateStatus::kCreated) {
                return std::move(result.inst);
            }
            if (result.status == CreateStatus::kInitFailed) {
                return nullptr;
            }
        }
        std::this_thread::sleep_for(timing::kFastPollInterval);
    }

    return nullptr;
}

template <typename T, typename PTR>
void InstancePool<T, PTR>::ReturnInst(PTR inst) {
    if (!inst) {
        return;
    }
    std::vector<Entry> retired;
    bool found    = false;
    bool released = false;
    {
        std::lock_guard<std::mutex> lock(mtx_);
        const auto iter = std::find_if(using_insts_.begin(), using_insts_.end(),
                                       [&inst](const Entry& entry) { return entry.inst == inst; });
        if (iter != using_insts_.end()) {
            WorkerBudget::Instance().Touch(name_);
            found                = true;
            const auto remaining = using_insts_.size() + free_insts_.size() - 1;
            if (remaining < DesiredInstCountLocked()) {
                free_insts_.push_back(*iter);
            } else {
                retired.reserve(free_insts_.size());
                released = true;
                retired.push_back(*iter);
            }
            using_insts_.erase(iter);
            TrimFreeInstsLocked(retired);
        }
    }
    if (!found) {
        LOG_WARN("{} Inst Not Found", name_);
    } else if (released || !retired.empty()) {
        LogState();
    }
}

}  // namespace cosmo
