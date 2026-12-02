#include "flow/output/TaskOutput.h"

#include <filesystem>

#include "service/detail/ServiceRegistry.h"
#include "service/media/IVideoFrameCodec.h"
#include "service/model/ICloudModelService.h"
#include "util/FileUtil.h"
#include "util/Log.h"
#include "util/PathUtil.h"
#include "util/TimeUtil.h"
#include "util/UuidUtil.h"
#include "util/dto/ActionCodes.h"

namespace fs = std::filesystem;

static constexpr const char* kTag = "TaskOutput ";

namespace cosmo {

TaskOutput::TaskOutput(const std::string& taskId, ActionNode& action)
    : AlgActionBase(AlgActionType::AlgActionNone, action, "", taskId, "task-output") {
    action_status = util::ErrorEnum::ActionReady;
    data_queue->SetMaxSize(6);

    if (action.actionId == BATaskSampleCollect_Code) {
        output_kind_ = "sample";
        action_type  = AlgActionType::AlgActionBATaskSampleCollect;
    } else {
        output_kind_ = "patrol";
        action_type  = AlgActionType::AlgActionBATaskPatrolOutput;
    }

    for (const auto& el : action.configObject.params) {
        const std::string key = el.key.ToString();
        if (key == "output.name") {
            output_name_ = el.value.ToString();
        } else if (key == "param.projectId" || key == "project.id" || key == "projectId") {
            project_id_ = el.value.ToString();
        }
    }
    LOG_INFO("{}Task:{} Init kind:{} projectId:{}", kTag, task_id, output_kind_, project_id_);
}

std::string TaskOutput::GetActionParam(const ActionNode& action, const std::string& key,
                                       const std::string& fallback) const {
    for (const auto& el : action.configObject.params) {
        if (el.key.ToString() == key) {
            return el.value.ToString();
        }
    }
    return fallback;
}

std::string TaskOutput::SaveJpeg(const AlgDataPtr& algData, const std::string& name_hint) {
    if (!algData || !algData->chanDataDec.frame) {
        return {};
    }
    auto& codec = service::ServiceRegistry::Instance().Get<service::IVideoFrameCodec>();
    const auto jpeg = codec.EncodeJpeg(algData->chanDataDec.frame, 92);
    if (jpeg.empty()) {
        LOG_WARN("{}Task:{} encode jpeg failed", kTag, task_id);
        return {};
    }
    const int64_t ts = algData->chanDataDec.frame->GetTimestamp() > 0
                           ? algData->chanDataDec.frame->GetTimestamp()
                           : util::GetMilliseconds();
    const auto dir = path::GetWebLocalPath(static_cast<uint64_t>(ts));
    std::error_code ec;
    fs::create_directories(dir, ec);
    const auto file_name = name_hint + "-" + util::GenerateUUID() + ".jpg";
    const auto local_path = (fs::path(dir) / file_name).string();
    if (!util::WriteFile(local_path, jpeg.data(), static_cast<int>(jpeg.size()))) {
        LOG_WARN("{}Task:{} write jpeg failed: {}", kTag, task_id, local_path);
        return {};
    }
    return (fs::path(path::GetWebAcessPath(static_cast<uint64_t>(ts))) / file_name).string();
}

void TaskOutput::PersistPatrolResult(const AlgDataPtr& algData) {
    auto& svc = service::ServiceRegistry::Instance().Get<service::ICloudModelService>();
    if (!algData->taskDataAlarm.alarmData) {
        return;
    }
    for (const auto& unit : algData->taskDataAlarm.alarmData->alarms) {
        for (const auto& answer : unit.vlmResults) {
            service::CloudPatrolResult result;
            result.id          = util::GenerateUUID();
            result.task_id     = task_id;
            result.task_name   = output_name_.empty() ? GetName() : output_name_;
            result.camera_id   = algData->channelId;
            result.camera_name = algData->channelId;
            result.timestamp   = algData->chanDataDec.frame
                                     ? algData->chanDataDec.frame->GetTimestamp()
                                     : util::GetMilliseconds();
            result.ok           = true;
            result.decision     = answer.decision;
            result.category     = answer.category;
            result.severity     = answer.severity;
            result.confidence   = answer.confidence;
            result.description  = answer.description.empty() ? answer.answer : answer.description;
            result.suggestions  = answer.suggestions;
            result.latency_ms   = static_cast<int64_t>(answer.durationMs);
            result.prompt_tokens = answer.promptTokens;
            result.completion_tokens = answer.completionTokens;
            svc.AppendPatrolResult(result);
            LOG_INFO("{}Task:{} append patrol result:{}", kTag, task_id, result.id);
        }
    }
}

void TaskOutput::PersistAnnotationSample(const AlgDataPtr& algData) {
    const std::string pid = project_id_.empty() ? task_id : project_id_;
    const auto image_url = SaveJpeg(algData, "sample");
    if (image_url.empty()) {
        LOG_WARN("{}Task:{} skip annotation sample, no image", kTag, task_id);
        return;
    }

    service::CloudAnnotationSample sample;
    sample.id          = util::GenerateUUID();
    sample.project_id  = pid;
    sample.camera_id   = algData->channelId;
    sample.camera_name = algData->channelId;
    sample.timestamp   = algData->chanDataDec.frame ? algData->chanDataDec.frame->GetTimestamp()
                                                    : util::GetMilliseconds();
    sample.image_url   = image_url;
    sample.status      = "pending";

    if (algData->taskDataAlarm.alarmData) {
        for (const auto& unit : algData->taskDataAlarm.alarmData->alarms) {
            for (const auto& answer : unit.vlmResults) {
                if (sample.description.empty()) {
                    sample.description = answer.description.empty() ? answer.answer : answer.description;
                }
                if (sample.vlm_result.is_null() && !answer.answer.empty()) {
                    sample.vlm_result = nlohmann::json{{"decision", answer.decision},
                                                       {"category", answer.category},
                                                       {"severity", answer.severity},
                                                       {"confidence", answer.confidence},
                                                       {"description", answer.description},
                                                       {"answer", answer.answer}};
                }
            }
        }
    }

    std::string error;
    auto& svc = service::ServiceRegistry::Instance().Get<service::ICloudModelService>();
    svc.AppendAnnotationSample(sample, &error);
    if (!error.empty()) {
        LOG_WARN("{}Task:{} append annotation sample failed: {}", kTag, task_id, error);
    } else {
        LOG_INFO("{}Task:{} append annotation sample:{}", kTag, task_id, sample.id);
    }
}

void TaskOutput::HandFrame(AlgDataPtr algData) {
    if (!algData) {
        return;
    }
    if (output_kind_ == "sample") {
        PersistAnnotationSample(algData);
    } else {
        PersistPatrolResult(algData);
    }
}

void TaskOutput::ActionInfo(std::vector<ActionRuntimeInfo>& actionInfos) {
    ActionRuntimeInfo actionInfoEl;
    actionInfoEl.actionId = GetActionId();
    actionInfos.push_back(actionInfoEl);
}

}  // namespace cosmo
