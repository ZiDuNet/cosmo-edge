// OpenAiVlmClient — OpenAI-compatible cloud inference and structured output.

#include "flow/qwen3vl/OpenAiVlmClient.h"

#include <algorithm>
#include <chrono>
#include <cctype>
#include <future>
#include <nlohmann/json.hpp>
#include <sstream>
#include <utility>

#include "flow/common/LlmYesNoJudge.h"
#include "service/detail/ServiceRegistry.h"
#include "service/media/IVideoFrameCodec.h"
#include "service/model/ICloudModelService.h"
#include "util/CipherUtil.h"
#include "util/Log.h"

static constexpr const char* kTag = "OpenAiVlm ";

namespace cosmo {
namespace {

    std::string ToDataUrl(VideoFramePtr image) {
        auto jpeg = service::ServiceRegistry::Instance().Get<service::IVideoFrameCodec>().EncodeJpeg(image);
        if (jpeg.empty()) {
            return {};
        }
        return "data:image/jpeg;base64," + util::EncBase64Ex(jpeg.data(), jpeg.size());
    }

    CloudVlmRequest BuildRequest(const OpenAiVlmConfig& config, std::vector<std::string> images,
                                 std::string prompt, bool json_mode, CloudVlmPriority priority) {
        CloudVlmRequest request;
        request.provider_id        = config.provider_id;
        request.base_url           = config.base_url;
        request.endpoint           = config.endpoint;
        request.api_key            = config.api_key;
        request.proxy              = config.proxy;
        request.model              = config.model;
        request.prompt             = std::move(prompt);
        request.image_data_urls    = std::move(images);
        request.headers            = config.headers;
        request.timeout_ms         = config.timeout_ms;
        request.max_tokens         = config.max_tokens;
        request.max_concurrency    = config.max_concurrency;
        request.rate_limit_per_min = config.rate_limit_per_min;
        request.tls_verify         = config.tls_verify;
        request.temperature        = config.temperature;
        request.top_p              = config.top_p;
        request.json_mode          = json_mode;
        request.priority           = priority;
        return request;
    }

    std::string StructuredInstruction(const std::string& user_prompt) {
        std::ostringstream stream;
        stream << "你是视频监控告警复核助手。只输出一个 JSON 对象，不要 Markdown，不要解释。\n"
                  "JSON schema:\n"
                  "{\n"
                  "  \"schema_version\": 1,\n"
                  "  \"decision\": \"yes|no|uncertain\",\n"
                  "  \"category\": \"业务类别\",\n"
                  "  \"severity\": \"low|medium|high|critical\",\n"
                  "  \"confidence\": 0.0,\n"
                  "  \"description\": \"用一句中文描述你看到的事实\",\n"
                  "  \"suggestions\": [\"建议动作\"],\n"
                  "  \"labels\": [\"检测到的类别\"],\n"
                  "  \"need_human_review\": false\n"
                  "}\n"
                  "要求：\n"
                  "1. decision=yes 表示告警描述在画面中成立；no 表示明确不成立；无法确认时用 uncertain。\n"
                  "2. 不要编造画面中不存在的事实；置信度必须基于可见证据。\n"
                  "3. 安全类告警只有在证据明确时才回答 no。\n"
                  "4. 用户问题如下：\n";
        stream << user_prompt;
        return stream.str();
    }

    std::string Lower(std::string value) {
        std::transform(value.begin(), value.end(), value.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return value;
    }

    std::string Trim(std::string value) {
        while (!value.empty() && std::isspace(static_cast<unsigned char>(value.front()))) {
            value.erase(value.begin());
        }
        while (!value.empty() && std::isspace(static_cast<unsigned char>(value.back()))) {
            value.pop_back();
        }
        return value;
    }

    std::string NormalizeDecision(const std::string& raw) {
        const auto value = Lower(Trim(raw));
        if (value == "yes" || value == "true" || value == "是" || value == "1" || value == "valid" ||
            value == "confirm" || value == "confirmed") {
            return "yes";
        }
        if (value == "no" || value == "false" || value == "否" || value == "0" || value == "invalid" ||
            value == "reject" || value == "rejected") {
            return "no";
        }
        return "uncertain";
    }

    std::string NormalizeSeverity(const std::string& raw) {
        const auto value = Lower(Trim(raw));
        if (value == "critical" || value == "严重" || value == "致命") {
            return "critical";
        }
        if (value == "high" || value == "高" || value == "高优") {
            return "high";
        }
        if (value == "low" || value == "低") {
            return "low";
        }
        return "medium";
    }

    std::vector<std::string> StringArray(const nlohmann::json& value) {
        std::vector<std::string> result;
        if (value.is_array()) {
            for (const auto& item : value) {
                if (item.is_string() && !item.get<std::string>().empty()) {
                    result.push_back(item.get<std::string>());
                }
            }
        } else if (value.is_string() && !value.get<std::string>().empty()) {
            result.push_back(value.get<std::string>());
        }
        return result;
    }

    std::string ExtractJsonObject(const std::string& text) {
        auto trimmed = Trim(text);
        if (!trimmed.empty() && trimmed.front() == '{') {
            return trimmed;
        }
        const auto begin = trimmed.find('{');
        const auto end   = trimmed.rfind('}');
        if (begin != std::string::npos && end != std::string::npos && end > begin) {
            return trimmed.substr(begin, end - begin + 1);
        }
        return {};
    }

}  // namespace

bool ApplyCloudModelConfig(const std::string& model_code, OpenAiVlmConfig& config,
                           CloudVlmPriority priority, std::string* error) {
    // Explicit manual OpenAI settings always win. Local and laya_v providers
    // must not be overridden by a cloud model entry of the same name.
    if (config.provider == "openai_vlm" || config.provider == "openai" ||
        config.provider == "openai_compatible" || config.provider == "laya_v") {
        return true;
    }
    if (model_code.empty()) {
        return true;
    }

    auto& registry = service::ServiceRegistry::Instance();
    if (!registry.Has<service::ICloudModelService>()) {
        return true;
    }
    auto& cloud_models = registry.Get<service::ICloudModelService>();
    if (!cloud_models.IsCloudModel(model_code)) {
        return true;
    }

    service::CloudModelRuntime runtime;
    std::string resolve_error;
    if (!cloud_models.ResolveRuntime(model_code, runtime, &resolve_error)) {
        if (error) {
            *error = resolve_error.empty() ? "cloud model unavailable" : resolve_error;
        }
        LOG_WARN("{} cloud model {} unavailable: {}", kTag, model_code, resolve_error);
        return false;
    }

    config.provider           = "cloud";
    config.provider_id        = runtime.provider_id;
    config.cloud_model_code   = model_code;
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
    config.priority           = priority;
    LOG_INFO("{} resolved cloud model {} via provider {} ({})", kTag, model_code, runtime.provider_id,
             runtime.remote_model);
    return true;
}

util::ErrorEnum OpenAiVlmClient::Generate(const OpenAiVlmConfig& config,
                                          const std::vector<VideoFramePtr>& images,
                                          const std::vector<std::string>& prompts,
                                          const Qwen3VLGenerationParam& gen_param,
                                          std::vector<Qwen3VLResult>& results) {
    (void)gen_param;
    if (!config.Enabled()) {
        return util::ErrorEnum::InvalidParam;
    }
    if (config.base_url.empty() || config.model.empty()) {
        LOG_WARN("{}missing base_url or model", kTag);
        return util::ErrorEnum::InvalidParam;
    }
    if (images.size() != prompts.size()) {
        LOG_WARN("{}images size({}) != prompts size({})", kTag, images.size(), prompts.size());
        return util::ErrorEnum::InvalidParam;
    }

    std::vector<std::future<CloudVlmCallResult>> futures;
    futures.reserve(images.size());
    for (size_t index = 0; index < images.size(); ++index) {
        if (!VideoFrameValid(images[index])) {
            return util::ErrorEnum::InvalidParam;
        }
        auto image_url = ToDataUrl(images[index]);
        if (image_url.empty()) {
            LOG_WARN("{}EncodeJpeg failed for image {}", kTag, index);
            return util::ErrorEnum::EncodeFailed;
        }
        auto effective_prompt = prompts[index];
        auto request = BuildRequest(config, {std::move(image_url)}, std::move(effective_prompt),
                                    config.json_output, config.priority);
        request.deadline =
            std::chrono::steady_clock::now() +
            std::chrono::milliseconds(std::max(1000, config.timeout_ms));
        futures.push_back(CloudVlmScheduler::Instance().Submit(std::move(request)));
    }

    for (size_t index = 0; index < futures.size(); ++index) {
        auto call = futures[index].get();
        if (call.error != util::ErrorEnum::Success) {
            LOG_WARN("{}request failed. status:{} error:{}", kTag, call.status_code, call.error_message);
            return call.error;
        }
        Qwen3VLResult result;
        result.text        = call.text;
        result.frame_index = static_cast<int64_t>(images[index]->GetFrameIndex());
        result.timestamp   = images[index]->GetTimestamp();
        result.duration_ms = static_cast<double>(call.latency_ms);
        results.push_back(std::move(result));
    }
    return util::ErrorEnum::Success;
}

OpenAiVlmStructuredResult OpenAiVlmClient::ParseStructuredResult(const std::string& text) {
    OpenAiVlmStructuredResult result;
    result.raw_text = text;
    auto json_text  = ExtractJsonObject(text);
    if (!json_text.empty()) {
        auto parsed = nlohmann::json::parse(json_text, nullptr, false);
        if (!parsed.is_discarded() && parsed.is_object()) {
            result.raw    = parsed;
            result.parsed = true;

            result.decision = NormalizeDecision(parsed.value("decision", std::string{}));
            if (result.decision == "uncertain") {
                const auto yes_no = ParseJudgeYesNo(text);
                if (yes_no == LlmJudgeYesNo::Yes) {
                    result.decision = "yes";
                } else if (yes_no == LlmJudgeYesNo::No) {
                    result.decision = "no";
                }
            }
            result.category     = parsed.value("category", std::string{});
            result.severity     = NormalizeSeverity(parsed.value("severity", std::string{"medium"}));
            result.description  = parsed.value("description", parsed.value("answer", std::string{}));
            result.suggestions  = StringArray(parsed.value("suggestions", nlohmann::json::array()));
            result.labels       = StringArray(parsed.value("labels", nlohmann::json::array()));
            result.need_human_review =
                parsed.value("need_human_review", result.decision == "uncertain");
            if (parsed.contains("confidence")) {
                const auto& confidence = parsed["confidence"];
                if (confidence.is_number()) {
                    result.confidence = confidence.get<float>();
                } else if (confidence.is_string()) {
                    try {
                        result.confidence = std::stof(confidence.get<std::string>());
                    } catch (...) {
                        result.confidence = 0.0f;
                    }
                }
                // Accept both ratios (0..1) and percentages (0..100). Small
                // overshoots such as 1.2 are treated as an over-confident ratio
                // instead of being mistaken for 1.2 percent.
                if (result.confidence >= 2.0f && result.confidence <= 100.0f) {
                    result.confidence /= 100.0f;
                }
                result.confidence = std::clamp(result.confidence, 0.0f, 1.0f);
            }
            return result;
        }
    }

    const auto yes_no = ParseJudgeYesNo(text);
    if (yes_no == LlmJudgeYesNo::Yes) {
        result.decision = "yes";
    } else if (yes_no == LlmJudgeYesNo::No) {
        result.decision = "no";
    } else {
        result.error         = util::ErrorEnum::AI_PARSE_OUTPUT_FAILED;
        result.error_message = "structured output is not valid JSON or yes/no";
    }
    result.description       = Trim(text);
    result.severity          = "medium";
    result.need_human_review = result.decision == "uncertain";
    return result;
}

OpenAiVlmStructuredResult OpenAiVlmClient::GenerateStructured(
    const OpenAiVlmConfig& config, const std::vector<VideoFramePtr>& images, const std::string& prompt,
    const Qwen3VLGenerationParam& gen_param, CloudVlmPriority priority, int wait_ms) {
    OpenAiVlmStructuredResult result;
    if (!config.Enabled()) {
        result.error         = util::ErrorEnum::InvalidParam;
        result.error_message = "cloud provider is not enabled";
        return result;
    }
    if (config.base_url.empty() || config.model.empty()) {
        result.error         = util::ErrorEnum::InvalidParam;
        result.error_message = "base_url and model are required";
        return result;
    }
    if (images.empty()) {
        result.error         = util::ErrorEnum::InvalidParam;
        result.error_message = "at least one image is required";
        return result;
    }

    std::vector<std::string> image_urls;
    image_urls.reserve(images.size());
    for (const auto& image : images) {
        if (!VideoFrameValid(image)) {
            result.error         = util::ErrorEnum::InvalidParam;
            result.error_message = "invalid image frame";
            return result;
        }
        auto data_url = ToDataUrl(image);
        if (data_url.empty()) {
            result.error         = util::ErrorEnum::EncodeFailed;
            result.error_message = "failed to encode image";
            return result;
        }
        image_urls.push_back(std::move(data_url));
    }

    auto request = BuildRequest(config, std::move(image_urls), StructuredInstruction(prompt), true, priority);
    const int deadline_ms =
        wait_ms > 0 ? std::clamp(wait_ms, 1, 60000) : std::max(1000, config.timeout_ms);
    request.deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(deadline_ms);
    auto future  = CloudVlmScheduler::Instance().Submit(std::move(request));
    if (wait_ms > 0 &&
        future.wait_for(std::chrono::milliseconds(std::clamp(wait_ms, 1, 60000))) !=
            std::future_status::ready) {
        result.error         = util::ErrorEnum::ResourceLimit;
        result.error_message = "cloud VLM review wait timeout";
        result.latency_ms    = std::clamp(wait_ms, 1, 60000);
        return result;
    }
    auto call = future.get();
    result.error         = call.error;
    result.error_message = call.error_message;
    result.latency_ms    = call.latency_ms;
    result.prompt_tokens = call.prompt_tokens;
    result.completion_tokens = call.completion_tokens;
    if (call.error != util::ErrorEnum::Success) {
        return result;
    }

    auto parsed = ParseStructuredResult(call.text);
    parsed.latency_ms        = call.latency_ms;
    parsed.prompt_tokens     = call.prompt_tokens;
    parsed.completion_tokens = call.completion_tokens;
    parsed.raw_text          = call.text;
    (void)gen_param;
    return parsed;
}

}  // namespace cosmo
