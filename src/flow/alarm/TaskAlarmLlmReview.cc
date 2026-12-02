// TaskAlarmLlmReview.cc — LLM-based alarm review and structured result output.

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <nlohmann/json.hpp>
#include <sstream>

#include "flow/alarm/AlarmReviewRoi.h"
#include "flow/alarm/TaskAlarm.h"
#include "flow/alarm/TaskAlarmInternalTypes.h"
#include "flow/common/LlmYesNoJudge.h"
#include "flow/qwen3vl/OpenAiVlmClient.h"
#include "media/VideoFrame.h"
#include "service/ai/ILlmInferService.h"
#include "service/detail/ServiceRegistry.h"
#include "service/model/ICloudModelService.h"
#include "util/Log.h"

static constexpr const char* kTag = "TaskAlarm ";

namespace cosmo {

static const Qwen3VLGenerationParam kLlmReviewGenParam{
    true,  // do_sample
    10,    // top_k
    0.7f,  // top_p
    0.3f   // temperature
};

namespace {

    int CloudReviewWaitMs() {
        const char* raw = std::getenv("COSMO_CLOUD_VLM_REVIEW_WAIT_MS");
        if (!raw || !*raw) {
            return 8000;
        }
        char* end = nullptr;
        const long parsed = std::strtol(raw, &end, 10);
        if (end == raw || parsed < 1 || parsed > 60000) {
            return 8000;
        }
        return static_cast<int>(parsed);
    }

}  // namespace

bool TaskAlarm::ResolveCloudLlmConfig() {
    if (m_param.llmAtomicCode.empty()) {
        return false;
    }
    auto& registry = service::ServiceRegistry::Instance();
    if (!registry.Has<service::ICloudModelService>()) {
        return false;
    }
    service::CloudModelRuntime runtime;
    std::string error;
    if (!registry.Get<service::ICloudModelService>().ResolveRuntime(m_param.llmAtomicCode, runtime, &error)) {
        LOG_WARN("{}[{}] cloud LLM {} unavailable: {}", kTag, task_id, m_param.llmAtomicCode, error);
        return false;
    }
    auto& config              = m_param.llmOpenAiConfig;
    config.provider           = "cloud";
    config.provider_id        = runtime.provider_id;
    config.cloud_model_code   = m_param.llmAtomicCode;
    config.display_name       = runtime.model_name;
    config.base_url           = runtime.base_url;
    config.endpoint           = runtime.endpoint;
    config.api_key            = runtime.api_key;
    config.proxy              = runtime.proxy;
    config.model              = runtime.remote_model;
    config.timeout_ms         = runtime.timeout_ms;
    config.max_tokens         = runtime.max_tokens;
    config.max_concurrency    = runtime.max_concurrency;
    config.rate_limit_per_min = runtime.rate_limit_per_min;
    config.temperature        = runtime.temperature;
    config.top_p              = runtime.top_p;
    config.tls_verify         = runtime.tls_verify;
    config.headers            = runtime.headers;
    config.priority           = CloudVlmPriority::kAlarmReview;
    m_param.llmStructuredOutput = true;
    m_cloudLlmConfigResolvedAt  = std::chrono::steady_clock::now();
    LOG_INFO("{}[{}] cloud LLM resolved. provider:{} model:{}", kTag, task_id, runtime.provider_id,
             runtime.remote_model);
    return true;
}

bool TaskAlarm::InitLlmReviewer() {
    // A cloud model is configuration-only. Re-resolve it periodically so API
    // key rotation, endpoint edits, and model disablement take effect without
    // restarting the task. Never keep using stale credentials after a failed
    // refresh; the caller fails open and keeps the original alarm.
    if (!m_param.llmAtomicCode.empty()) {
        auto& registry = service::ServiceRegistry::Instance();
        if (registry.Has<service::ICloudModelService>() &&
            registry.Get<service::ICloudModelService>().IsCloudModel(m_param.llmAtomicCode)) {
            const auto now = std::chrono::steady_clock::now();
            const bool stale =
                m_cloudLlmConfigResolvedAt.time_since_epoch().count() == 0 ||
                now - m_cloudLlmConfigResolvedAt >= std::chrono::seconds(60) ||
                !m_param.llmOpenAiConfig.Enabled() ||
                m_param.llmOpenAiConfig.cloud_model_code != m_param.llmAtomicCode;
            if (stale) {
                if (ResolveCloudLlmConfig()) {
                    return true;
                }
                LOG_WARN("{}[{}] LLM Review: cloud config refresh failed, skip (allow alarm)", kTag,
                         task_id);
                return false;
            }
            return true;
        }
    }
    if (m_param.llmOpenAiConfig.Enabled()) {
        if (!m_param.llmOpenAiConfig.base_url.empty() && !m_param.llmOpenAiConfig.model.empty()) {
            return true;
        }
        if (!m_param.llmAtomicCode.empty() && ResolveCloudLlmConfig()) {
            return true;
        }
        LOG_WARN("{}[{}] LLM Review: OpenAI config incomplete, baseUrl/model required", kTag, task_id);
        return false;
    }
    if (!m_param.llmAtomicCode.empty() && ResolveCloudLlmConfig()) {
        return true;
    }
    if (m_param.llmAtomicCode.empty()) {
        LOG_WARN("{}[{}] LLM Review: llmAtomicCode is empty", kTag, task_id);
        return false;
    }
    bool ok = service::ServiceRegistry::Instance().Get<service::ILlmInferService>().EnsureInit(
        m_param.llmAtomicCode);
    if (ok)
        LOG_INFO("{}[{}] LLM Review: shared instance ready. AtomicCode:{}", kTag, task_id,
                 m_param.llmAtomicCode);
    else
        LOG_WARN("{}[{}] LLM Review: shared instance init failed. AtomicCode:{}", kTag, task_id,
                 m_param.llmAtomicCode);
    return ok;
}

std::string TaskAlarm::BuildLlmReviewPrompt(const DataAlarmUnit& alarmUnit, bool structured) {
    std::string subject;
    if (!m_param.llmReviewContent.empty()) {
        subject = m_param.llmReviewContent;
    } else if (!alarmUnit.confidence.empty() && !alarmUnit.confidence[0].label.empty()) {
        subject = alarmUnit.confidence[0].label;
    } else if (!alarmUnit.attrRsts.empty() && !alarmUnit.attrRsts[0].label.empty()) {
        subject = alarmUnit.attrRsts[0].label;
    } else {
        subject = GetAlgName();
    }

    std::ostringstream ss;
    ss << "告警审核。图片为按告警框裁剪后的目标图。";
    if (subject.empty()) {
        ss << "判断图片中是否存在有效目标或对应行为。";
    } else {
        ss << "判断图片中是否存在【" << subject << "】目标或对应行为。";
    }
    if (structured) {
        ss << "只依据画面可见证据给出结论；无法确认时使用 uncertain，不得编造画面中不存在的事实。";
    } else {
        ss << "回答是或者否,不要换行，不要其他内容。";
    }
    return ss.str();
}

TaskAlarm::LlmReviewResult TaskAlarm::ParseLlmReviewResult(const std::string& text) {
    LlmReviewResult result;
    switch (ParseJudgeYesNo(text)) {
        case LlmJudgeYesNo::Yes:
            result.is_valid     = true;
            result.parseSuccess = true;
            return result;
        case LlmJudgeYesNo::No:
            result.is_valid     = false;
            result.parseSuccess = true;
            return result;
        case LlmJudgeYesNo::Unknown:
        default:
            LOG_WARN("{}LLM Review: Unrecognized answer (expected 是/否): {}", kTag, text);
            return result;
    }
}

namespace {

    void SetCommonVlmFields(VlmResult& target, const std::string& node_id, const DataAlarmUnit& alarm_unit,
                            const std::string& prompt, const VideoFramePtr& frame, double duration_ms) {
        target.nodeId     = node_id;
        target.targetId   = alarm_unit.strTrackId;
        target.question   = prompt;
        target.durationMs = duration_ms;
        target.batchSize  = 1;
        if (frame) {
            target.frameIndex = std::to_string(frame->GetFrameIndex());
            target.timestamp  = std::to_string(frame->GetTimestamp());
        }
    }

}  // namespace

bool TaskAlarm::LlmReviewAlarm(DataAlarmUnit& alarmUnit, const VideoFramePtr& frame) {
    if (!frame || !frame->Active()) {
        LOG_WARN("{}[{}] LLM Review: frame is null, skip review (allow alarm)", kTag, task_id);
        return true;
    }
    if (!InitLlmReviewer()) {
        LOG_WARN("{}[{}] LLM Review: Init failed, skip review (allow alarm)", kTag, task_id);
        return true;
    }

    auto roi      = PrepareAlarmReviewRoi(frame, alarmUnit.box);
    auto bgrFrame = roi.frame;
    if (!VideoFrameValid(bgrFrame)) {
        LOG_WARN("{}[{}] LLM Review: ROI preparation failed, skip (allow alarm)", kTag, task_id);
        return true;
    }

    const bool cloud_structured =
        m_param.llmOpenAiConfig.Enabled() && !m_param.llmOpenAiConfig.cloud_model_code.empty();
    std::string prompt = BuildLlmReviewPrompt(alarmUnit, cloud_structured);
    LOG_INFO("{}[{}] LLM Review: prompt:{}", kTag, task_id, prompt);
    std::vector<VideoFramePtr> images = {bgrFrame};

    if (cloud_structured) {
        auto structured = OpenAiVlmClient::GenerateStructured(
            m_param.llmOpenAiConfig, images, prompt, kLlmReviewGenParam, CloudVlmPriority::kAlarmReview,
            CloudReviewWaitMs());
        VlmResult record;
        SetCommonVlmFields(record, GetFlowActionId(), alarmUnit, prompt, frame, structured.latency_ms);
        record.modelCode        = m_param.llmAtomicCode;
        record.modelName        = m_param.llmOpenAiConfig.display_name.empty()
                                      ? m_param.llmOpenAiConfig.model
                                      : m_param.llmOpenAiConfig.display_name;
        record.provider         = m_param.llmOpenAiConfig.provider_id;
        record.answer           = structured.description.empty() ? structured.raw_text : structured.description;
        record.description      = structured.description;
        record.decision         = structured.decision;
        record.category         = structured.category;
        record.severity         = structured.severity;
        record.confidence       = structured.confidence;
        record.suggestions      = structured.suggestions;
        const bool wait_timeout =
            structured.error == util::ErrorEnum::ResourceLimit &&
            structured.error_message.find("wait timeout") != std::string::npos;
        const bool queue_skipped =
            structured.error == util::ErrorEnum::ResourceLimit && !wait_timeout;
        record.needHumanReview = structured.need_human_review || structured.decision == "uncertain" ||
                                 structured.error != util::ErrorEnum::Success;
        record.promptTokens     = structured.prompt_tokens;
        record.completionTokens = structured.completion_tokens;
        record.status           = structured.error == util::ErrorEnum::Success
                                      ? (structured.decision == "yes"      ? "confirmed"
                                         : structured.decision == "no"    ? "rejected"
                                                                          : "uncertain")
                                      : (wait_timeout ? "timeout" : queue_skipped ? "skipped" : "failed");
        if (structured.error != util::ErrorEnum::Success && record.description.empty()) {
            record.description = wait_timeout ? "云端复核等待超时，已按未复核放行"
                                               : "云端复核未完成，已按未复核放行";
        }
        alarmUnit.vlmResults.push_back(record);
        if (structured.error != util::ErrorEnum::Success) {
            LOG_WARN("{}[{}] cloud structured review failed: {}; allow alarm", kTag, task_id,
                     structured.error_message);
            return true;
        }
        if (structured.decision == "no" && structured.confidence >= 0.60f) {
            LOG_INFO("{}[{}] cloud review rejected alarm (confidence {})", kTag, task_id,
                     structured.confidence);
            return false;
        }
        LOG_INFO("{}[{}] cloud review retained alarm. decision:{} confidence:{}", kTag, task_id,
                 structured.decision, structured.confidence);
        return true;
    }

    std::vector<std::string> prompts = {prompt};
    std::vector<Qwen3VLResult> results;
    auto ret =
        m_param.llmOpenAiConfig.Enabled()
            ? OpenAiVlmClient::Generate(m_param.llmOpenAiConfig, images, prompts, kLlmReviewGenParam, results)
            : service::ServiceRegistry::Instance().Get<service::ILlmInferService>().Generate(
                  images, prompts, kLlmReviewGenParam, results);
    if (ret != util::ErrorEnum::Success || results.empty()) {
        LOG_WARN("{}[{}] LLM Review: Generate failed, error:{}, skip (allow alarm)", kTag, task_id,
                 static_cast<int>(ret));
        return true;
    }
    auto reviewResult = ParseLlmReviewResult(results[0].text);
    VlmResult record;
    SetCommonVlmFields(record, GetFlowActionId(), alarmUnit, prompt, frame, results[0].duration_ms);
    record.modelCode       = m_param.llmAtomicCode;
    record.modelName       = m_param.llmOpenAiConfig.model;
    record.provider        = m_param.llmOpenAiConfig.Enabled() ? m_param.llmOpenAiConfig.provider_id
                                                               : "local_model";
    record.answer          = results[0].text;
    record.decision        = reviewResult.parseSuccess ? (reviewResult.is_valid ? "yes" : "no") : "uncertain";
    record.description     = results[0].text;
    record.status          = record.decision == "yes"   ? "confirmed"
                             : record.decision == "no"  ? "rejected"
                                                        : "uncertain";
    record.needHumanReview = record.decision == "uncertain";
    alarmUnit.vlmResults.push_back(record);
    LOG_INFO("{}[{}] LLM Review: is_valid={} (determines whether to report)", kTag, task_id,
             reviewResult.is_valid);
    return reviewResult.is_valid;
}

}  // namespace cosmo
