// AiDetectorTask.cc — Channel/Task lifecycle management for AiDetector.
// Split from AiDetector.cc to reduce file size (DEBT-007).

#include "flow/detect/AiDetector.h"

#include <algorithm>
#include <cmath>

#include "util/Log.h"

static constexpr const char* kTag = "AI-DETECTER ";
namespace cosmo {

bool AiDetector::ChannelExist(const std::string& channel_id) const {
    auto iter_find = std::find_if(
        channel_list_.begin(), channel_list_.end(),
        [&](const AiDetectorChannel& channel_node) { return channel_node.channel == channel_id; });

    if (iter_find != channel_list_.end()) {
        return true;
    }

    return false;
}

bool AiDetector::TaskExist(const std::string& channel_id, const std::string& task) const {
    for (const auto& channel_node : channel_list_) {
        if (channel_id == channel_node.channel) {
            return std::any_of(channel_node.tasks.begin(), channel_node.tasks.end(),
                               [&task](const auto& t) { return task == t.task; });
        }
    }
    return false;
}

bool AiDetector::TaskIsFull() const {
    if (channel_list_.size() >= max_reuse_count_) {
        return true;
    }

    return false;
}

bool AiDetector::TaskIsEmpty() const {
    return channel_list_.empty();
}

size_t AiDetector::ChannelCount() const {
    return channel_list_.size();
}

size_t AiDetector::TaskCount() const {
    size_t task_count = 0;
    for (const auto& channel_node : channel_list_) {
        task_count += channel_node.tasks.size();
    }
    return task_count;
}

float AiDetector::NormalizeRequestedFps(float fps) const {
    return ai_detector_fps::NormalizeRequestedFps(fps);
}

float AiDetector::AssignedFps() const {
    return ai_detector_fps::AssignedFps(channel_list_);
}

float AiDetector::DeltaFpsForTask(const std::string& channel_id, float requested_fps) const {
    return ai_detector_fps::DeltaFpsForTask(channel_list_, channel_id, requested_fps);
}

bool AiDetector::CanAccept(const std::string& channel_id, float requested_fps) const {
    // Placement must use the configured budget, not the adaptive measured
    // capacity. A busy instance reporting a lower measured budget would
    // otherwise reject every new channel and the manager keeps creating new
    // ONNX Runtime sessions (observed: 19 sessions for 50 channels). The
    // measured value still drives queue depth and backpressure.
    return ai_detector_fps::CanAccept(channel_list_, channel_id, requested_fps, max_reuse_count_,
                                      instance_fps_budget_, reuse_profile_);
}

float AiDetector::MeasuredCapacityFps() const {
    const auto stats = duration_stat.ComputeStats(15000);
    if (stats.count < 30 || stats.duration_ns <= 0) {
        return 0.0f;
    }

    const float avg_ms =
        static_cast<float>(stats.duration_ns) / static_cast<float>(stats.count) / 1000000.0f;
    // Ignore windows polluted by model load / first-run graph construction.
    if (avg_ms <= 0.0f || avg_ms > 200.0f) {
        return 0.0f;
    }
    return 1000.0f / avg_ms;
}

float AiDetector::GetInstanceFpsBudget() const {
    float budget = instance_fps_budget_;
    const float measured = MeasuredCapacityFps();
    if (measured > 0.0f) {
        budget = std::min(budget, measured * 0.90f);
    }
    return std::max(budget, 1.0f);
}

bool AiDetector::AddTask(const std::string& channel_id, const std::string& task) {
    // Legacy entry point: fps unconfigured. NormalizeRequestedFps maps <=0 to the conservative estimate.
    return AddTask(channel_id, task, -1.0f);
}

bool AiDetector::AddTask(const std::string& channel_id, const std::string& task, float requested_fps) {
    const float binding_fps = NormalizeRequestedFps(requested_fps);
    for (auto& channel_node : channel_list_) {
        if (channel_id == channel_node.channel) {
            if (std::any_of(channel_node.tasks.begin(), channel_node.tasks.end(),
                            [&task](const auto& t) { return task == t.task; })) {
                LOG_WARN("{}[{} {}] [{} {}] Add Task. But Task Is Exist", kTag, name_, uuid, channel_id,
                         task);
                return true;
            }
            channel_node.tasks.push_back({task, binding_fps});
            AddOverviewTask(task);
            {
                std::lock_guard<std::shared_mutex> lock(mtx);
                task_histories_[task];
            }
            LOG_INFO("{}[{} {}] Add Task[{}] To Channel:{} Fps:{}.", kTag, name_, uuid, task, channel_id,
                     binding_fps);
            SetProcQueSize();
            return true;
        }
    }

    AiDetectorChannel newChannel;
    newChannel.channel = channel_id;
    newChannel.tasks.push_back({task, binding_fps});
    channel_list_.push_back(newChannel);

    AddOverviewTask(task);
    {
        std::lock_guard<std::shared_mutex> lock(mtx);
        task_histories_[task];
    }

    LOG_INFO("{}[{} {}] Add New Task[{}] To Channel:{} Fps:{}.", kTag, name_, uuid, task, channel_id,
             binding_fps);
    SetProcQueSize();
    return true;
}

bool AiDetector::RemoveTask(const std::string& channel_id, const std::string& task) {
    for (auto chIt = channel_list_.begin(); chIt != channel_list_.end(); ++chIt) {
        if (chIt->channel == channel_id) {
            for (auto taskIt = chIt->tasks.begin(); taskIt != chIt->tasks.end(); ++taskIt) {
                if (taskIt->task == task) {
                    chIt->tasks.erase(taskIt);
                    LOG_INFO("{}[{} {}] Remove Task Channel:{} Task:{} left:{}", kTag, name_, uuid,
                             channel_id, task, chIt->tasks.size());

                    if (chIt->tasks.empty()) {
                        channel_list_.erase(chIt);
                        LOG_INFO("{}[{} {}] Remove Channel:{}", kTag, name_, uuid, channel_id);
                    }
                    {
                        std::lock_guard<std::shared_mutex> lock(mtx);
                        task_histories_.erase(task);
                        task_areas_.erase(task);
                        overview_rec_insts_.erase(task);
                    }
                    SetProcQueSize();
                    return true;
                }
            }
            LOG_WARN("{}[{} {}] [{} {}] Remove Task. But Task Is Not Exist", kTag, name_, uuid, channel_id,
                     task);
            return false;
        }
    }

    LOG_WARN("{}[{} {}] [{} {}] Remove Task. But Channel Is Not Exist", kTag, name_, uuid, channel_id, task);
    return false;
}

void AiDetector::SetProcQueSize() {
    // Bound detector backlog by the instance's configured load, not by a
    // constant that grows independently of channel count. At 5 fps per
    // channel a 250 ms buffer keeps latency low while leaving enough slack
    // for short inference stalls. A larger fixed queue only hides overload
    // and pins one full-resolution I420 frame per slot.
    constexpr float kQueueBufferSeconds = 0.25f;
    constexpr size_t kMinQueueDepth     = 4;
    constexpr size_t kMaxQueueDepth     = 24;
    const float assigned_fps            = AssignedFps();
    const auto target_depth =
        static_cast<size_t>(std::ceil(std::max(0.0f, assigned_fps) * kQueueBufferSeconds));
    // The queue keeps at most one pending frame per channel (newest wins), so
    // it must be able to hold every channel at once; otherwise a channel can
    // still be evicted before the scheduler sees it.
    const size_t per_channel =
        std::max<size_t>(kMinQueueDepth, channel_list_.size() + channel_list_.size() / 2);
    const size_t que_max_size = std::clamp(std::max(target_depth, per_channel), kMinQueueDepth,
                                           kMaxQueueDepth);
    data_queue->SetMaxSize(que_max_size);
}

}  // namespace cosmo
