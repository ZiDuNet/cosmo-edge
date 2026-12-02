// AiDetectMng.cc — fps-aware instance placement for AiDetector.
//
// Hides (not overrides) MultiChannelActionMng::GetInst. Placement rules under m_mtx:
//   1) an existing channel always reuses its instance (single inference per channel);
//   2) otherwise the first existing instance that fits under the dynamic channel cap and fps budget;
//   3) else create a new instance.

#include "flow/detect/AiDetectMng.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <string>

#include "service/detail/ServiceRegistry.h"
#include "service/model/IModelPathMapping.h"
#include "service/model/impl/ModelConfigParser.h"
#include "util/Keys.h"
#include "util/Log.h"
#include "util/SafeParse.h"
#include "util/StringUtil.h"

namespace cosmo {

namespace {
    constexpr const char* kTag = "AiDetectMng";

    std::string ToLower(std::string value) {
        std::transform(value.begin(), value.end(), value.begin(),
                       [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
        return value;
    }

    bool EndsWith(const std::string& value, const std::string& suffix) {
        return value.size() >= suffix.size() &&
               value.compare(value.size() - suffix.size(), suffix.size(), suffix) == 0;
    }

    bool IsFpsPlacementKey(const std::string& raw_key, const std::string& alg_code,
                           const ActionNode& action) {
        const std::string lower_key = ToLower(std::string(util::Trim(raw_key)));
        if (lower_key.empty()) {
            return false;
        }
        if (lower_key == std::string(key::FPS) || EndsWith(lower_key, ".fps") ||
            lower_key.find(".fps.") != std::string::npos) {
            return true;
        }

        // Some pressure-test orchestrations report fps as "<model-code>=<fps>" instead of populating
        // ActionNode::initFps. Accept exact model-code keys as a placement-only fallback.
        const std::string alg_key       = ToLower(std::string(util::Trim(alg_code)));
        const std::string atomic_key    = ToLower(std::string(util::Trim(action.atomicCode)));
        const std::string atom_name_key = ToLower(std::string(util::Trim(action.atomAlgName)));
        return (!alg_key.empty() && lower_key == alg_key) ||
               (!atomic_key.empty() && lower_key == atomic_key) ||
               (!atom_name_key.empty() && lower_key == atom_name_key);
    }

    float ResolvePlacementFps(const std::string& alg_code, const ActionNode& action) {
        if (ai_detector_fps::HasConfiguredFps(action.initFps)) {
            return action.initFps;
        }

        for (const auto& param : action.configObject.params) {
            if (!IsFpsPlacementKey(param.key.ToString(), alg_code, action)) {
                continue;
            }

            const float fps = util::ParseFloat(param.value.ToString(), -1.0f);
            if (ai_detector_fps::HasConfiguredFps(fps)) {
                return fps;
            }
        }

        return action.initFps;
    }

    // Hard ceiling on detector sessions per algorithm. Sessions are not free:
    // every session owns an ONNX Runtime arena, CUDA context, and worker
    // threads. Without a cap, transient placement pressure can fan 50 channels
    // out to ~19 sessions, which wastes VRAM and CPU and leaves some channels
    // starved. 8 sessions covers 50 channels at 5 fps within the 50 fps budget.
    size_t MaxDetectorInstances() {
        static const size_t value = [] {
            const char* raw = std::getenv("COSMO_AI_DETECTOR_MAX_INSTANCES");
            if (raw == nullptr || *raw == '\0') {
                return size_t{8};
            }
            char* end     = nullptr;
            const long v = std::strtol(raw, &end, 10);
            if (end == raw || *end != '\0' || v < 1 || v > 64) {
                return size_t{8};
            }
            return static_cast<size_t>(v);
        }();
        return value;
    }
}  // namespace

// This concrete entry intentionally specializes placement; see AiDetectMng.h.
AiDetectorPtr AiDetectMng::GetDetectorForChannel(const std::string& algCode, const std::string& channelId,
                                                 const std::string& task, ActionNode& action) {
    std::string config_path, model_path;
    if (!service::ServiceRegistry::Instance().Get<service::IModelPathMapping>().GetModelCfg(
            algCode, config_path, model_path))
        return nullptr;
    const auto config = service::detail::ModelConfigParser::Parse(config_path);
    InferenceInputSize effective;
    std::string size_error;
    if (!config.valid ||
        !ResolveInferenceInputSize(config.input_sizes, action.input_size, effective, size_error)) {
        LOG_WARN("Detector input size rejected: {}", size_error);
        return nullptr;
    }
    // Canonicalize only multi-size models; legacy callers keep their original initialization path.
    if (!config.input_sizes.sizes.empty())
        action.input_size = effective;
    const float requested_fps  = ResolvePlacementFps(algCode, action);
    const float normalized_fps = ai_detector_fps::NormalizeRequestedFps(requested_fps);

    std::lock_guard<std::shared_mutex> lock(m_mtx);
    auto& algInsts = m_insts[algCode];

    auto applyParams = [&action](const AiDetectorPtr& inst, const std::string& ch, const std::string& t) {
        if (!action.configObject.params.empty()) {
            inst->ModifyParam(ch, t, action.configObject.params);
        }
    };

    // Rule 1: existing channel → reuse. Splitting one channel across instances would duplicate
    // inference and break history/overview/confidence activation, so fps budget never rejects it.
    for (size_t i = 0; i < algInsts.size(); ++i) {
        const auto& inst = algInsts[i];
        if (inst->GetInputSize() == action.input_size && inst->ChannelExist(channelId)) {
            if (!inst->AddTask(channelId, task, requested_fps)) {
                LOG_WARN("[{}] Channel:{} Task:{} Get {} Inst Failed", kTag, channelId, task, algCode);
                return nullptr;
            }
            applyParams(inst, channelId, task);
            LOG_INFO(
                "[{}] Place {} ch:{} task:{} actionInitFps:{} reqFps:{} normFps:{} -> reuse-existing "
                "idx:{} chs:{} assignedFps:{} budget:{} runtimeInFps:{}",
                kTag, algCode, channelId, task, action.initFps, requested_fps, normalized_fps, i,
                inst->ChannelCount(), inst->AssignedFps(), inst->GetInstanceFpsBudget(), inst->GetInFps());
            return inst;
        }
    }

    // Rule 2: first existing instance that fits under both the dynamic channel cap and the fps budget.
    for (size_t i = 0; i < algInsts.size(); ++i) {
        const auto& inst            = algInsts[i];
        const float assigned_before = inst->AssignedFps();
        const float delta           = inst->DeltaFpsForTask(channelId, normalized_fps);
        if (inst->GetInputSize() == action.input_size && inst->CanAccept(channelId, requested_fps)) {
            if (!inst->AddTask(channelId, task, requested_fps)) {
                LOG_WARN("[{}] Channel:{} Task:{} Get {} Inst Failed", kTag, channelId, task, algCode);
                return nullptr;
            }
            applyParams(inst, channelId, task);
            LOG_INFO(
                "[{}] Place {} ch:{} task:{} actionInitFps:{} reqFps:{} normFps:{} -> accept-existing "
                "idx:{} chs:{} assignedFpsBefore:{} delta:{} budget:{} runtimeInFps:{}",
                kTag, algCode, channelId, task, action.initFps, requested_fps, normalized_fps, i,
                inst->ChannelCount(), assigned_before, delta, inst->GetInstanceFpsBudget(), inst->GetInFps());
            return inst;
        }
    }

    // Rule 3: no existing instance fits. Respect the per-algorithm session
    // ceiling; past it, place on the least loaded instance instead of growing
    // the session count further.
    const size_t max_instances = MaxDetectorInstances();
    if (algInsts.size() >= max_instances) {
        auto least = std::min_element(
            algInsts.begin(), algInsts.end(),
            [&action](const AiDetectorPtr& lhs, const AiDetectorPtr& rhs) {
                const bool lhs_match = lhs->GetInputSize() == action.input_size;
                const bool rhs_match = rhs->GetInputSize() == action.input_size;
                if (lhs_match != rhs_match) {
                    return lhs_match;
                }
                return lhs->AssignedFps() < rhs->AssignedFps();
            });
        if (least != algInsts.end() && (*least)->GetInputSize() == action.input_size) {
            const size_t index = static_cast<size_t>(std::distance(algInsts.begin(), least));
            if ((*least)->AddTask(channelId, task, requested_fps)) {
                applyParams(*least, channelId, task);
                LOG_WARN(
                    "[{}] Place {} ch:{} task:{} -> instance-cap {} reached, forcing accept-existing idx:{} "
                    "chs:{} assignedFps:{} budget:{}",
                    kTag, algCode, channelId, task, max_instances, index, (*least)->ChannelCount(),
                    (*least)->AssignedFps(), (*least)->GetInstanceFpsBudget());
                return *least;
            }
        }
        LOG_WARN("[{}] Channel:{} Task:{} Get {} Inst Failed at instance cap {}", kTag, channelId, task,
                 algCode, max_instances);
        return nullptr;
    }

    // Rule 3: no existing instance fits → create a new one.
    auto inst = std::make_shared<AiDetector>(action);
    if (!inst->AddTask(channelId, task, requested_fps)) {
        LOG_WARN("[{}] Channel:{} Task:{} Get {} Inst Failed", kTag, channelId, task, algCode);
        return nullptr;
    }
    applyParams(inst, channelId, task);
    algInsts.push_back(inst);
    LOG_INFO(
        "[{}] Place {} ch:{} task:{} actionInitFps:{} reqFps:{} normFps:{} -> create-new idx:{} chs:{} "
        "assignedFps:{} budget:{} runtimeInFps:{}",
        kTag, algCode, channelId, task, action.initFps, requested_fps, normalized_fps, algInsts.size() - 1,
        inst->ChannelCount(), inst->AssignedFps(), inst->GetInstanceFpsBudget(), inst->GetInFps());
    return inst;
}

}  // namespace cosmo
