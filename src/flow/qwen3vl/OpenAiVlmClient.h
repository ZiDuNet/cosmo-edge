#pragma once

#include <nlohmann/json.hpp>

#include <string>
#include <utility>
#include <vector>

#include "flow/qwen3vl/CloudVlmScheduler.h"
#include "infer/Qwen3VLUnify.h"
#include "media/VideoFrame.h"
#include "util/ErrorCode.h"

namespace cosmo {

struct OpenAiVlmConfig {
    std::string provider{"local_model"};
    std::string provider_id;
    std::string cloud_model_code;
    std::string display_name;
    std::string base_url;
    std::string api_key;
    std::string proxy;
    std::string model;
    std::string endpoint{"/chat/completions"};
    int timeout_ms{60000};
    int max_tokens{256};
    float temperature{0.7f};
    float top_p{0.8f};
    int max_concurrency{4};
    int rate_limit_per_min{0};
    bool tls_verify{true};
    bool json_output{false};
    std::vector<std::pair<std::string, std::string>> headers;
    CloudVlmPriority priority{CloudVlmPriority::kAlarmReview};

    bool Enabled() const {
        return provider == "openai_vlm" || provider == "openai" || provider == "openai_compatible" ||
               provider == "cloud";
    }
};

struct OpenAiVlmStructuredResult {
    util::ErrorEnum error{util::ErrorEnum::Success};
    std::string error_message;
    std::string raw_text;
    nlohmann::json raw;
    std::string decision{"uncertain"};
    std::string category;
    std::string severity{"medium"};
    float confidence{0.0f};
    std::string description;
    std::vector<std::string> suggestions;
    std::vector<std::string> labels;
    bool need_human_review{false};
    int64_t latency_ms{0};
    int prompt_tokens{0};
    int completion_tokens{0};
    bool parsed{false};
};

/// Resolve a model code from the cloud model registry into an OpenAI-compatible
/// configuration. Manual OpenAI settings and native local models are left
/// untouched. Returns false only when the code is a cloud model but its
/// provider/model is unavailable, so task creation can fail instead of silently
/// falling back to local inference.
bool ApplyCloudModelConfig(const std::string& model_code, OpenAiVlmConfig& config,
                           CloudVlmPriority priority, std::string* error = nullptr);

class OpenAiVlmClient {
public:
    static util::ErrorEnum Generate(const OpenAiVlmConfig& config, const std::vector<VideoFramePtr>& images,
                                    const std::vector<std::string>& prompts,
                                    const Qwen3VLGenerationParam& gen_param,
                                    std::vector<Qwen3VLResult>& results);

    /// Structured mode always requests a JSON object from the cloud model and
    /// normalizes the response into the decision schema. Local models fall back
    /// to the existing text path and are parsed with the same normalizer.
    static OpenAiVlmStructuredResult GenerateStructured(
        const OpenAiVlmConfig& config, const std::vector<VideoFramePtr>& images, const std::string& prompt,
        const Qwen3VLGenerationParam& gen_param, CloudVlmPriority priority = CloudVlmPriority::kAlarmReview,
        int wait_ms = 0);

    static OpenAiVlmStructuredResult ParseStructuredResult(const std::string& text);
};

}  // namespace cosmo
