#pragma once

#include <chrono>
#include <cstdint>
#include <future>
#include <string>
#include <utility>
#include <vector>

#include "nlohmann/json.hpp"
#include "util/ErrorCode.h"

namespace cosmo {

/// Queue priorities are intentionally ordered from most to least urgent.
enum class CloudVlmPriority : int {
    kAlarmReview = 0,
    kAlarmEnhancement = 1,
    kInspection = 2,
    kAnnotation = 3,
};

struct CloudVlmRequest {
    std::string provider_id;
    std::string base_url;
    std::string endpoint{"/chat/completions"};
    std::string api_key;
    std::string proxy;
    std::string model;
    std::string prompt;
    std::vector<std::string> image_data_urls;
    std::vector<std::pair<std::string, std::string>> headers;
    int timeout_ms{60000};
    int max_tokens{1024};
    int max_concurrency{4};
    int rate_limit_per_min{0};
    bool tls_verify{true};
    float temperature{0.2f};
    float top_p{0.8f};
    bool json_mode{true};
    CloudVlmPriority priority{CloudVlmPriority::kAlarmReview};
    /// Absolute steady-clock deadline for queued work. A default-constructed
    /// time_point means no deadline.
    std::chrono::steady_clock::time_point deadline{};
};

struct CloudVlmCallResult {
    util::ErrorEnum error{util::ErrorEnum::Success};
    long status_code{0};
    std::string text;
    nlohmann::json json;
    std::string error_message;
    int64_t latency_ms{0};
    int prompt_tokens{0};
    int completion_tokens{0};
};

/// Process-wide bounded, priority-aware OpenAI-compatible request scheduler.
///
/// The scheduler enforces global/provider concurrency, retry/backoff, a simple
/// circuit breaker, request queue limits, and usage metrics. It never touches
/// video threads beyond the caller's own wait; all HTTP work happens on its
/// dedicated worker pool.
class CloudVlmScheduler {
public:
    static CloudVlmScheduler& Instance();

    std::future<CloudVlmCallResult> Submit(CloudVlmRequest request);
    CloudVlmCallResult SubmitSync(CloudVlmRequest request);
    nlohmann::json Metrics() const;

    CloudVlmScheduler(const CloudVlmScheduler&)            = delete;
    CloudVlmScheduler& operator=(const CloudVlmScheduler&) = delete;

private:
    CloudVlmScheduler();
    ~CloudVlmScheduler();
    struct Impl;
    Impl* impl_;
};

}  // namespace cosmo
