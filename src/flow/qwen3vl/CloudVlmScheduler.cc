#include "flow/qwen3vl/CloudVlmScheduler.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <deque>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#include "service/detail/ServiceRegistry.h"
#include "service/model/ICloudModelService.h"
#include "service/network/IHttpClient.h"
#include "util/Log.h"

namespace cosmo {
namespace {

    using Clock = std::chrono::steady_clock;
    constexpr const char* kTag = "CloudVlm ";
    constexpr size_t kDefaultMaxQueue = 512;
    constexpr int kDefaultThreads      = 8;
    constexpr int kCircuitThreshold   = 5;
    constexpr int kCircuitOpenSeconds = 30;

    std::string TrimRightSlash(std::string value) {
        while (!value.empty() && value.back() == '/') {
            value.pop_back();
        }
        return value;
    }

    std::string NormalizeEndpoint(std::string value) {
        if (value.empty()) {
            return "/chat/completions";
        }
        if (value.front() != '/') {
            value.insert(value.begin(), '/');
        }
        return value;
    }

    std::string BuildUrl(const CloudVlmRequest& request) {
        return TrimRightSlash(request.base_url) + NormalizeEndpoint(request.endpoint);
    }

    std::string ExtractText(const nlohmann::json& response) {
        if (!response.contains("choices") || !response["choices"].is_array() ||
            response["choices"].empty()) {
            return {};
        }
        const auto& choice = response["choices"][0];
        if (choice.contains("message") && choice["message"].is_object() &&
            choice["message"].contains("content")) {
            const auto& content = choice["message"]["content"];
            if (content.is_string()) {
                return content.get<std::string>();
            }
            if (content.is_array()) {
                std::string text;
                for (const auto& item : content) {
                    if (item.is_object() && item.value("type", "") == "text" &&
                        item.contains("text") && item["text"].is_string()) {
                        if (!text.empty()) {
                            text += "\n";
                        }
                        text += item["text"].get<std::string>();
                    }
                }
                return text;
            }
        }
        if (choice.contains("text") && choice["text"].is_string()) {
            return choice["text"].get<std::string>();
        }
        return {};
    }

    std::string StripCodeFence(std::string text) {
        auto trim = [](std::string& value) {
            while (!value.empty() && std::isspace(static_cast<unsigned char>(value.front()))) {
                value.erase(value.begin());
            }
            while (!value.empty() && std::isspace(static_cast<unsigned char>(value.back()))) {
                value.pop_back();
            }
        };
        trim(text);
        if (text.rfind("```", 0) == 0) {
            const auto first_newline = text.find('\n');
            if (first_newline != std::string::npos) {
                text = text.substr(first_newline + 1);
            }
            const auto end = text.rfind("```");
            if (end != std::string::npos) {
                text = text.substr(0, end);
            }
            trim(text);
        }
        return text;
    }

    bool RetryableStatus(long status) {
        return status == 0 || status == 408 || status == 425 || status == 429 ||
               (status >= 500 && status < 600);
    }

    std::string ShortBody(const std::string& body) {
        if (body.empty()) {
            return {};
        }
        auto doc = nlohmann::json::parse(body, nullptr, false);
        if (!doc.is_discarded() && doc.is_object() && doc.contains("error")) {
            const auto& error = doc["error"];
            if (error.is_string()) {
                return error.get<std::string>();
            }
            if (error.is_object() && error.contains("message") && error["message"].is_string()) {
                return error["message"].get<std::string>();
            }
        }
        return body.substr(0, std::min<size_t>(body.size(), 512));
    }

    int ReadEnvInt(const char* name, int fallback, int minimum, int maximum) {
        const char* raw = std::getenv(name);
        if (!raw || !*raw) {
            return fallback;
        }
        char* end = nullptr;
        const long parsed = std::strtol(raw, &end, 10);
        if (end == raw || parsed < minimum || parsed > maximum) {
            return fallback;
        }
        return static_cast<int>(parsed);
    }

}  // namespace

struct CloudVlmScheduler::Impl {
    struct Job {
        CloudVlmRequest request;
        std::promise<CloudVlmCallResult> promise;
        uint64_t sequence{0};
    };

    struct ProviderState {
        int active{0};
        int consecutive_failures{0};
        Clock::time_point circuit_open_until{};
        Clock::time_point rate_window_start{};
        int rate_window_count{0};
    };

    explicit Impl(int threads) : thread_count(std::max(1, threads)) {
        workers.reserve(static_cast<size_t>(thread_count));
        for (int index = 0; index < thread_count; ++index) {
            workers.emplace_back([this] { Work(); });
        }
    }

    ~Impl() {
        {
            std::lock_guard<std::mutex> lock(mutex);
            stopping = true;
        }
        ready.notify_all();
        for (auto& worker : workers) {
            if (worker.joinable()) {
                worker.join();
            }
        }
        std::lock_guard<std::mutex> lock(mutex);
        CloudVlmCallResult result;
        result.error         = util::ErrorEnum::ServiceNotInit;
        result.error_message = "cloud VLM scheduler stopped";
        for (auto& job : queue) {
            Fail(job, result);
        }
        queue.clear();
    }

    void Fail(const std::shared_ptr<Job>& job, const CloudVlmCallResult& result) {
        try {
            job->promise.set_value(result);
        } catch (...) {
        }
    }

    ProviderState& StateFor(const std::string& provider) {
        return providers[provider.empty() ? "__default" : provider];
    }

    bool EligibleLocked(const Job& job, Clock::time_point now) {
        auto& state = StateFor(job.request.provider_id);
        if (state.circuit_open_until > now) {
            return false;
        }
        const int capacity = std::max(1, std::min(job.request.max_concurrency, thread_count));
        if (state.active >= capacity) {
            return false;
        }
        if (job.request.rate_limit_per_min > 0) {
            if (state.rate_window_start.time_since_epoch().count() == 0 ||
                now - state.rate_window_start >= std::chrono::minutes(1)) {
                return true;
            }
            if (state.rate_window_count >= job.request.rate_limit_per_min) {
                return false;
            }
        }
        return true;
    }

    bool Expired(const Job& job, Clock::time_point now) const {
        return job.request.deadline != Clock::time_point{} && now >= job.request.deadline;
    }

    void ReapExpiredLocked(Clock::time_point now) {
        for (auto it = queue.begin(); it != queue.end();) {
            if (!Expired(**it, now)) {
                ++it;
                continue;
            }
            CloudVlmCallResult result;
            result.error         = util::ErrorEnum::ResourceLimit;
            result.error_message = "cloud VLM request expired before execution";
            Fail(*it, result);
            it = queue.erase(it);
            ++dropped;
        }
    }

    void NoteRateLocked(Job& job, Clock::time_point now) {
        auto& state = StateFor(job.request.provider_id);
        if (job.request.rate_limit_per_min <= 0) {
            return;
        }
        if (state.rate_window_start.time_since_epoch().count() == 0 ||
            now - state.rate_window_start >= std::chrono::minutes(1)) {
            state.rate_window_start = now;
            state.rate_window_count = 0;
        }
        ++state.rate_window_count;
    }

    CloudVlmCallResult Call(Job& job) {
        CloudVlmCallResult result;
        if (job.request.base_url.empty() || job.request.model.empty()) {
            result.error         = util::ErrorEnum::InvalidParam;
            result.error_message = "base_url and model are required";
            return result;
        }

        auto& registry = service::ServiceRegistry::Instance();
        if (!registry.Has<service::IHttpClient>()) {
            result.error         = util::ErrorEnum::ServiceNotInit;
            result.error_message = "http client unavailable";
            return result;
        }

        std::vector<std::pair<std::string, std::string>> headers = job.request.headers;
        if (!job.request.api_key.empty()) {
            headers.emplace_back("Authorization", "Bearer " + job.request.api_key);
        }
        service::HttpRequestOptions transport;
        transport.proxy      = job.request.proxy;
        transport.tls_verify = job.request.tls_verify;

        nlohmann::json content = nlohmann::json::array();
        content.push_back({{"type", "text"}, {"text", job.request.prompt}});
        for (const auto& image : job.request.image_data_urls) {
            content.push_back({{"type", "image_url"}, {"image_url", {{"url", image}}}});
        }
        auto body = nlohmann::json{{"model", job.request.model},
                                   {"messages",
                                    nlohmann::json::array(
                                        {{{"role", "user"}, {"content", std::move(content)}}})},
                                   {"max_tokens", std::max(1, job.request.max_tokens)},
                                   {"temperature", job.request.temperature},
                                   {"top_p", job.request.top_p}};
        if (job.request.json_mode) {
            body["response_format"] = {{"type", "json_object"}};
        }

        const auto started = Clock::now();
        int effective_timeout_ms = std::max(job.request.timeout_ms, 1000);
        if (job.request.deadline != Clock::time_point{}) {
            const auto remaining =
                std::chrono::duration_cast<std::chrono::milliseconds>(job.request.deadline - Clock::now())
                    .count();
            if (remaining <= 0) {
                result.error         = util::ErrorEnum::ResourceLimit;
                result.error_message = "cloud VLM request expired before HTTP execution";
                return result;
            }
            effective_timeout_ms =
                std::min(effective_timeout_ms, static_cast<int>(std::max<int64_t>(1000, remaining)));
        }
        const long timeout_seconds = std::max<long>(1, (effective_timeout_ms + 999) / 1000);
        for (int attempt = 0; attempt < 3; ++attempt) {
            const bool retry = attempt > 0;
            if (retry) {
                std::this_thread::sleep_for(std::chrono::milliseconds(200 * (1 << attempt)));
            }
            auto response = registry.Get<service::IHttpClient>().PostWithOptions(
                BuildUrl(job.request), body.dump(), "application/json", 5, timeout_seconds, headers,
                transport);
            result.status_code = response.statusCode;

            // Some OpenAI-compatible gateways reject response_format. Retry the
            // same request without it instead of treating a transport mismatch
            // as a model failure.
            if (response.statusCode == 400 && body.contains("response_format") &&
                response.body.find("response_format") != std::string::npos && attempt < 2) {
                body.erase("response_format");
                continue;
            }

            if (response.statusCode >= 200 && response.statusCode < 300) {
                auto json = nlohmann::json::parse(response.body, nullptr, false);
                if (json.is_discarded() || !json.is_object()) {
                    result.error         = util::ErrorEnum::AI_PARSE_OUTPUT_FAILED;
                    result.error_message = "response is not valid JSON";
                } else {
                    result.error = util::ErrorEnum::Success;
                    result.json  = std::move(json);
                    result.text  = StripCodeFence(ExtractText(result.json));
                    if (result.json.contains("usage") && result.json["usage"].is_object()) {
                        const auto& usage = result.json["usage"];
                        result.prompt_tokens     = usage.value("prompt_tokens", 0);
                        result.completion_tokens = usage.value("completion_tokens", 0);
                    }
                    if (result.text.empty()) {
                        result.error         = util::ErrorEnum::AI_PARSE_OUTPUT_FAILED;
                        result.error_message = "response contains no text";
                    }
                }
                result.latency_ms =
                    std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - started).count();
                return result;
            }

            if (!RetryableStatus(response.statusCode) || attempt == 2) {
                result.error         = util::ErrorEnum::AI_FORWARD_FAILED;
                result.status_code   = response.statusCode;
                result.error_message = "HTTP " + std::to_string(response.statusCode) + ": " +
                                       ShortBody(response.body);
                result.latency_ms =
                    std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - started).count();
                return result;
            }
        }
        result.error         = util::ErrorEnum::AI_FORWARD_FAILED;
        result.error_message = "request failed";
        result.latency_ms =
            std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - started).count();
        return result;
    }

    void Work() {
        while (true) {
            std::shared_ptr<Job> job;
            {
                std::unique_lock<std::mutex> lock(mutex);
                while (!stopping) {
                    const auto now = Clock::now();
                    ReapExpiredLocked(now);
                    size_t selected = queue.size();
                    for (size_t index = 0; index < queue.size(); ++index) {
                        if (!EligibleLocked(*queue[index], now)) {
                            continue;
                        }
                        if (selected == queue.size() ||
                            static_cast<int>(queue[index]->request.priority) <
                                static_cast<int>(queue[selected]->request.priority) ||
                            (queue[index]->request.priority == queue[selected]->request.priority &&
                             queue[index]->sequence < queue[selected]->sequence)) {
                            selected = index;
                        }
                    }
                    if (selected < queue.size()) {
                        job = queue[selected];
                        queue.erase(queue.begin() + static_cast<std::ptrdiff_t>(selected));
                        auto& state = StateFor(job->request.provider_id);
                        ++state.active;
                        NoteRateLocked(*job, now);
                        break;
                    }
                    ready.wait_for(lock, std::chrono::milliseconds(150));
                }
                if (stopping && !job) {
                    return;
                }
            }

            auto result = Call(*job);
            {
                std::lock_guard<std::mutex> lock(mutex);
                auto& state = StateFor(job->request.provider_id);
                --state.active;
                if (result.error == util::ErrorEnum::Success) {
                    state.consecutive_failures = 0;
                    state.circuit_open_until   = {};
                } else {
                    ++state.consecutive_failures;
                    if (state.consecutive_failures >= kCircuitThreshold) {
                        state.circuit_open_until =
                            Clock::now() + std::chrono::seconds(kCircuitOpenSeconds);
                        state.consecutive_failures = 0;
                        LOG_WARN("{}provider {} circuit opened for {}s", kTag,
                                 job->request.provider_id, kCircuitOpenSeconds);
                    }
                }
                if (result.error == util::ErrorEnum::Success) {
                    ++success_success;
                } else {
                    ++success_failed;
                }
            }
            ready.notify_all();

            auto& registry = service::ServiceRegistry::Instance();
            if (registry.Has<service::ICloudModelService>()) {
                registry.Get<service::ICloudModelService>().RecordMetric(
                    result.error == util::ErrorEnum::Success, result.latency_ms,
                    static_cast<int>(result.status_code),
                    result.error_message.find("timeout") != std::string::npos,
                    result.status_code == 429 || result.status_code >= 500);
            }
            Fail(job, result);
        }
    }

    std::mutex mutex;
    std::condition_variable ready;
    std::vector<std::shared_ptr<Job>> queue;
    std::unordered_map<std::string, ProviderState> providers;
    std::vector<std::thread> workers;
    int thread_count{1};
    uint64_t next_sequence{0};
    size_t max_queue{kDefaultMaxQueue};
    bool stopping{false};
    uint64_t success_success{0};
    uint64_t success_failed{0};
    uint64_t dropped{0};
};

CloudVlmScheduler::CloudVlmScheduler() {
    const int threads = ReadEnvInt("COSMO_CLOUD_VLM_THREADS", kDefaultThreads, 1, 64);
    impl_             = new Impl(threads);
    impl_->max_queue  = static_cast<size_t>(
        std::max(16, ReadEnvInt("COSMO_CLOUD_VLM_QUEUE", static_cast<int>(kDefaultMaxQueue), 16, 8192)));
}

CloudVlmScheduler::~CloudVlmScheduler() {
    delete impl_;
    impl_ = nullptr;
}

CloudVlmScheduler& CloudVlmScheduler::Instance() {
    static CloudVlmScheduler instance;
    return instance;
}

std::future<CloudVlmCallResult> CloudVlmScheduler::Submit(CloudVlmRequest request) {
    auto job    = std::make_shared<Impl::Job>();
    auto future = job->promise.get_future();
    job->request  = std::move(request);
    if (job->request.base_url.empty() || job->request.model.empty()) {
        CloudVlmCallResult result;
        result.error         = util::ErrorEnum::InvalidParam;
        result.error_message = "base_url and model are required";
        job->promise.set_value(std::move(result));
        return future;
    }
    if (job->request.deadline != Clock::time_point{} && Clock::now() >= job->request.deadline) {
        CloudVlmCallResult result;
        result.error         = util::ErrorEnum::ResourceLimit;
        result.error_message = "cloud VLM request expired before queueing";
        job->promise.set_value(std::move(result));
        return future;
    }
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        if (impl_->stopping) {
            CloudVlmCallResult result;
            result.error         = util::ErrorEnum::ServiceNotInit;
            result.error_message = "scheduler stopped";
            job->promise.set_value(std::move(result));
            return future;
        }
        if (impl_->queue.size() >= impl_->max_queue) {
            size_t worst = 0;
            for (size_t index = 1; index < impl_->queue.size(); ++index) {
                if (static_cast<int>(impl_->queue[index]->request.priority) >
                    static_cast<int>(impl_->queue[worst]->request.priority)) {
                    worst = index;
                }
            }
            const auto* worst_job = impl_->queue[worst].get();
            if (static_cast<int>(job->request.priority) >=
                static_cast<int>(worst_job->request.priority)) {
                CloudVlmCallResult result;
                result.error         = util::ErrorEnum::ResourceLimit;
                result.error_message = "cloud VLM queue is full";
                ++impl_->dropped;
                job->promise.set_value(std::move(result));
                return future;
            }
            CloudVlmCallResult dropped_result;
            dropped_result.error         = util::ErrorEnum::ResourceLimit;
            dropped_result.error_message = "dropped by a higher-priority request";
            impl_->Fail(impl_->queue[worst], dropped_result);
            impl_->queue.erase(impl_->queue.begin() + static_cast<std::ptrdiff_t>(worst));
            ++impl_->dropped;
        }
        job->sequence = impl_->next_sequence++;
        impl_->queue.push_back(job);
    }
    impl_->ready.notify_one();
    return future;
}

CloudVlmCallResult CloudVlmScheduler::SubmitSync(CloudVlmRequest request) {
    auto future = Submit(std::move(request));
    return future.get();
}

nlohmann::json CloudVlmScheduler::Metrics() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    size_t active = 0;
    for (const auto& [id, state] : impl_->providers) {
        active += static_cast<size_t>(std::max(0, state.active));
    }
    return nlohmann::json{{"threads", impl_->thread_count},
                          {"queue", impl_->queue.size()},
                          {"max_queue", impl_->max_queue},
                          {"active", active},
                          {"success", impl_->success_success},
                          {"failed", impl_->success_failed},
                          {"dropped", impl_->dropped}};
}

}  // namespace cosmo
