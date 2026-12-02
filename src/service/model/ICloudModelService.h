/// @file ICloudModelService.h
/// @brief Cloud model provider and cloud model registry.
///
/// Cloud models are configuration-only entries: they never participate in the
/// local model package lifecycle (file validation, conversion, export). API
/// keys are encrypted at rest and are never returned by list/read APIs.
#pragma once

#include <nlohmann/json.hpp>

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "util/ErrorCode.h"

namespace cosmo::service {

struct CloudProviderInfo {
    std::string id;
    std::string name;
    std::string base_url;
    std::string endpoint{"/chat/completions"};
    std::string auth_type{"bearer"};
    std::string proxy;
    int timeout_ms{60000};
    int max_concurrency{4};
    int rate_limit_per_min{0};
    bool tls_verify{true};
    bool enabled{true};
    std::vector<std::pair<std::string, std::string>> headers;
    std::string api_key;  // Write-only. Empty on reads.
    bool has_api_key{false};
    std::string api_key_mask;
    std::string status{"unchecked"};
    int64_t latency_ms{0};
    std::string last_test_at;
    std::string last_error;
};

struct CloudModelInfo {
    std::string atomic_code;
    std::string atomic_name;
    std::string model_type{"qwen3vl"};
    std::string description;
    std::string provider_ref;
    std::string provider_name;
    std::string remote_model;
    bool vision{true};
    bool text{false};
    bool json_output{true};
    bool multi_image{true};
    int max_images{4};
    int timeout_ms{60000};
    int max_tokens{1024};
    float temperature{0.2f};
    float top_p{0.8f};
    bool enabled{true};
    std::string status{"unchecked"};
    int64_t latency_ms{0};
    std::string last_test_at;
    std::string last_error;
    int64_t created_at{0};
    int64_t updated_at{0};
};

/// Resolved runtime material for TaskAlarm / cloud inference. The secret is
/// only materialized in process memory and must never be logged.
struct CloudModelRuntime {
    std::string provider_id;
    std::string model_name;
    std::string base_url;
    std::string endpoint;
    std::string api_key;
    std::string remote_model;
    std::string proxy;
    int timeout_ms{60000};
    int max_tokens{1024};
    int max_concurrency{4};
    int rate_limit_per_min{0};
    float temperature{0.2f};
    float top_p{0.8f};
    bool tls_verify{true};
    std::vector<std::pair<std::string, std::string>> headers;
};

struct CloudTestResult {
    bool ok{false};
    int64_t latency_ms{0};
    std::string error;
    std::string message;
    std::vector<std::string> models;
};

struct CloudInferRequest {
    std::string atomic_code;
    std::string camera_id;
    std::string image_url;
    std::string image_base64;
    std::string prompt;
    bool json_mode{true};
    int wait_ms{0};
};

struct CloudInferResult {
    bool ok{false};
    std::string error;
    std::string raw_text;
    nlohmann::json structured;
    int64_t latency_ms{0};
    int prompt_tokens{0};
    int completion_tokens{0};
};

struct CloudPatrolTask {
    std::string id;
    std::string name;
    std::string camera_id;
    std::string camera_name;
    std::string atomic_code;
    std::string prompt;
    int interval_minutes{60};
    bool enabled{true};
    int64_t created_at{0};
    int64_t updated_at{0};
    int64_t next_run_at{0};
    int64_t last_run_at{0};
    std::string last_status{"idle"};
    std::string last_error;
    int run_count{0};
};

struct CloudPatrolResult {
    std::string id;
    std::string task_id;
    std::string task_name;
    std::string camera_id;
    std::string camera_name;
    int64_t timestamp{0};
    bool ok{false};
    std::string error;
    std::string decision{"uncertain"};
    std::string category;
    std::string severity{"medium"};
    float confidence{0.0f};
    std::string description;
    std::vector<std::string> suggestions;
    std::vector<std::string> labels;
    int64_t latency_ms{0};
    int prompt_tokens{0};
    int completion_tokens{0};
};

struct CloudAnnotationProject {
    std::string id;
    std::string name;
    std::string camera_id;
    std::string camera_name;
    std::string atomic_code;
    std::string prompt;
    int interval_minutes{5};
    bool enabled{false};
    int64_t created_at{0};
    int64_t updated_at{0};
    int64_t next_capture_at{0};
    int64_t last_capture_at{0};
    std::string last_status{"idle"};
    std::string last_error;
    int sample_count{0};
    int pending_count{0};
    int approved_count{0};
    int rejected_count{0};
};

struct CloudAnnotationSample {
    std::string id;
    std::string project_id;
    std::string camera_id;
    std::string camera_name;
    int64_t timestamp{0};
    std::string image_url;
    std::string description;
    std::vector<std::string> labels;
    nlohmann::json vlm_result;
    std::string status{"pending"};
    std::string review_note;
    int64_t reviewed_at{0};
};

class ICloudModelService {
public:
    virtual ~ICloudModelService() = default;

    virtual void Init() = 0;

    virtual std::vector<CloudProviderInfo> ListProviders() = 0;
    virtual cosmo::util::ErrorEnum GetProvider(const std::string& id, CloudProviderInfo& info) = 0;
    virtual cosmo::util::ErrorEnum SaveProvider(const CloudProviderInfo& info, bool& created) = 0;
    virtual cosmo::util::ErrorEnum DeleteProvider(const std::string& id) = 0;
    virtual CloudTestResult TestProvider(const std::string& id) = 0;
    virtual CloudTestResult TestProviderConfig(const CloudProviderInfo& info) = 0;
    virtual CloudTestResult ListProviderModels(const std::string& id) = 0;

    virtual std::vector<CloudModelInfo> ListModels() = 0;
    virtual cosmo::util::ErrorEnum GetModel(const std::string& code, CloudModelInfo& info) = 0;
    virtual cosmo::util::ErrorEnum SaveModel(const CloudModelInfo& info, bool& created) = 0;
    virtual cosmo::util::ErrorEnum DeleteModel(const std::string& code) = 0;
    virtual CloudTestResult TestModel(const std::string& code) = 0;

    /// Run one image through a cloud model. Exactly one of camera_id /
    /// image_url / image_base64 must be supplied. Used by the AI workbench,
    /// periodic patrol and annotation sampling.
    virtual CloudInferResult Infer(const CloudInferRequest& request) = 0;

    virtual std::vector<CloudPatrolTask> ListPatrolTasks() = 0;
    virtual cosmo::util::ErrorEnum SavePatrolTask(CloudPatrolTask& info, bool& created) = 0;
    virtual cosmo::util::ErrorEnum DeletePatrolTask(const std::string& id) = 0;
    virtual CloudPatrolResult RunPatrolTask(const std::string& id, std::string* error = nullptr) = 0;
    virtual std::vector<CloudPatrolResult> ListPatrolResults(const std::string& task_id, int limit) = 0;
    /// Append a result produced by the flow engine's "巡检结果输出" terminal
    /// action so the AI workbench and cloud-model dashboard share one view.
    virtual void AppendPatrolResult(const CloudPatrolResult& result) = 0;

    virtual std::vector<CloudAnnotationProject> ListAnnotationProjects() = 0;
    virtual cosmo::util::ErrorEnum SaveAnnotationProject(CloudAnnotationProject& info, bool& created) = 0;
    virtual cosmo::util::ErrorEnum DeleteAnnotationProject(const std::string& id) = 0;
    virtual CloudAnnotationSample CaptureAnnotation(const std::string& project_id,
                                                    std::string* error = nullptr) = 0;
    virtual std::vector<CloudAnnotationSample> ListAnnotationSamples(const std::string& project_id,
                                                                    const std::string& status, int limit) = 0;
    /// Append a sample produced by the flow engine's "样本采集输出" terminal
    /// action. The image is already stored by the flow layer; only its URL and
    /// metadata are recorded here.
    virtual CloudAnnotationSample AppendAnnotationSample(const CloudAnnotationSample& sample,
                                                         std::string* error = nullptr) = 0;
    virtual cosmo::util::ErrorEnum ReviewAnnotationSample(const std::string& project_id,
                                                          const std::string& sample_id,
                                                          const std::string& status,
                                                          const std::string& note) = 0;
    virtual nlohmann::json StudioOverview() = 0;

    /// Resolve a cloud model code into a complete inference runtime. False means
    /// the code is not a cloud model, or the provider/model is disabled.
    virtual bool ResolveRuntime(const std::string& code, CloudModelRuntime& runtime,
                                std::string* error = nullptr) = 0;

    virtual bool IsCloudModel(const std::string& code) = 0;
    virtual nlohmann::json Metrics() const = 0;
    virtual void RecordMetric(bool success, int64_t latency_ms, int status_code, bool timed_out,
                              bool retry) = 0;
};

void to_json(nlohmann::json& j, const CloudProviderInfo& value);
void from_json(const nlohmann::json& j, CloudProviderInfo& value);
void to_json(nlohmann::json& j, const CloudModelInfo& value);
void from_json(const nlohmann::json& j, CloudModelInfo& value);
void to_json(nlohmann::json& j, const CloudTestResult& value);
void to_json(nlohmann::json& j, const CloudInferResult& value);
void to_json(nlohmann::json& j, const CloudPatrolTask& value);
void from_json(const nlohmann::json& j, CloudPatrolTask& value);
void to_json(nlohmann::json& j, const CloudPatrolResult& value);
void from_json(const nlohmann::json& j, CloudPatrolResult& value);
void to_json(nlohmann::json& j, const CloudAnnotationProject& value);
void from_json(const nlohmann::json& j, CloudAnnotationProject& value);
void to_json(nlohmann::json& j, const CloudAnnotationSample& value);
void from_json(const nlohmann::json& j, CloudAnnotationSample& value);

}  // namespace cosmo::service
