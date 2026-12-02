#include "service/model/impl/CloudModelServiceImpl.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <map>
#include <sstream>
#include <thread>
#include <utility>

#include <sys/stat.h>

#include "flow/qwen3vl/OpenAiVlmClient.h"
#include "service/camera/ICameraTaskConfig.h"
#include "service/detail/ServiceRegistry.h"
#include "service/media/IVideoFrameCodec.h"
#include "service/network/IHttpClient.h"
#include "util/CipherUtil.h"
#include "util/FileUtil.h"
#include "util/JsonFileUtil.h"
#include "util/Log.h"
#include "util/PathUtil.h"
#include "util/TimeUtil.h"
#include "util/UuidUtil.h"

namespace cosmo::service {
namespace {

    namespace fs = std::filesystem;
    using Clock = std::chrono::steady_clock;
    constexpr const char* kTag = "CloudModel ";

    std::string NowText() {
        const auto now = std::chrono::system_clock::now();
        const auto ms  = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count();
        const std::time_t seconds = ms / 1000;
        std::tm tm{};
        localtime_r(&seconds, &tm);
        char buffer[32]{};
        std::strftime(buffer, sizeof(buffer), "%Y-%m-%d %H:%M:%S", &tm);
        return buffer;
    }

    int64_t NowMs() {
        return std::chrono::duration_cast<std::chrono::milliseconds>(
                   std::chrono::system_clock::now().time_since_epoch())
            .count();
    }

    std::string TrimRightSlash(std::string value) {
        while (!value.empty() && (value.back() == '/' || value.back() == '\\')) {
            value.pop_back();
        }
        return value;
    }

    std::string NormalizeEndpointValue(std::string value) {
        if (value.empty()) {
            return "/chat/completions";
        }
        if (value.front() != '/') {
            value.insert(value.begin(), '/');
        }
        return value;
    }

    bool LooksLikeChatEndpoint(const std::string& value) {
        return value.find("/chat/completions") != std::string::npos;
    }

    std::string JoinModelsUrl(const std::string& base_url) {
        return TrimRightSlash(base_url) + "/models";
    }

    std::string ExtractErrorText(const std::string& body) {
        if (body.empty()) {
            return {};
        }
        auto doc = nlohmann::json::parse(body, nullptr, false);
        if (!doc.is_discarded() && doc.is_object()) {
            if (doc.contains("error")) {
                const auto& error = doc["error"];
                if (error.is_string()) {
                    return error.get<std::string>();
                }
                if (error.is_object()) {
                    if (error.contains("message") && error["message"].is_string()) {
                        return error["message"].get<std::string>();
                    }
                    return error.dump();
                }
            }
            if (doc.contains("message") && doc["message"].is_string()) {
                return doc["message"].get<std::string>();
            }
        }
        return body.substr(0, std::min<size_t>(body.size(), 512));
    }

    std::vector<std::string> ParseModelIds(const std::string& body) {
        std::vector<std::string> result;
        auto doc = nlohmann::json::parse(body, nullptr, false);
        if (doc.is_discarded() || !doc.is_object() || !doc.contains("data") || !doc["data"].is_array()) {
            return result;
        }
        for (const auto& item : doc["data"]) {
            if (!item.is_object()) {
                continue;
            }
            const auto id = item.value("id", std::string{});
            if (!id.empty()) {
                result.push_back(id);
            }
        }
        std::sort(result.begin(), result.end());
        result.erase(std::unique(result.begin(), result.end()), result.end());
        return result;
    }

    bool ReadRandomBytes(unsigned char* data, size_t size) {
        std::ifstream urandom("/dev/urandom", std::ios::binary);
        if (!urandom) {
            return false;
        }
        urandom.read(reinterpret_cast<char*>(data), static_cast<std::streamsize>(size));
        return static_cast<size_t>(urandom.gcount()) == size;
    }

}  // namespace

void to_json(nlohmann::json& j, const CloudProviderInfo& value) {
    j = nlohmann::json{{"id", value.id},
                       {"name", value.name},
                       {"base_url", value.base_url},
                       {"endpoint", value.endpoint},
                       {"auth_type", value.auth_type},
                       {"proxy", value.proxy},
                       {"timeout_ms", value.timeout_ms},
                       {"max_concurrency", value.max_concurrency},
                       {"rate_limit_per_min", value.rate_limit_per_min},
                       {"tls_verify", value.tls_verify},
                       {"enabled", value.enabled},
                       {"headers", value.headers},
                       {"has_api_key", value.has_api_key},
                       {"api_key_mask", value.api_key_mask},
                       {"status", value.status},
                       {"latency_ms", value.latency_ms},
                       {"last_test_at", value.last_test_at},
                       {"last_error", value.last_error}};
}

void from_json(const nlohmann::json& j, CloudProviderInfo& value) {
    value.id                 = j.value("id", value.id);
    value.name               = j.value("name", value.name);
    value.base_url           = j.value("base_url", value.base_url);
    value.endpoint           = j.value("endpoint", value.endpoint);
    value.auth_type          = j.value("auth_type", value.auth_type);
    value.proxy              = j.value("proxy", value.proxy);
    value.timeout_ms         = j.value("timeout_ms", value.timeout_ms);
    value.max_concurrency    = j.value("max_concurrency", value.max_concurrency);
    value.rate_limit_per_min = j.value("rate_limit_per_min", value.rate_limit_per_min);
    value.tls_verify         = j.value("tls_verify", value.tls_verify);
    value.enabled            = j.value("enabled", value.enabled);
    value.has_api_key        = j.value("has_api_key", value.has_api_key);
    value.api_key_mask       = j.value("api_key_mask", value.api_key_mask);
    value.status             = j.value("status", value.status);
    value.latency_ms         = j.value("latency_ms", value.latency_ms);
    value.last_test_at       = j.value("last_test_at", value.last_test_at);
    value.last_error         = j.value("last_error", value.last_error);
    value.api_key            = j.value("api_key", std::string{});
    if (j.contains("headers") && j["headers"].is_object()) {
        value.headers.clear();
        for (auto it = j["headers"].begin(); it != j["headers"].end(); ++it) {
            if (it.value().is_string()) {
                value.headers.emplace_back(it.key(), it.value().get<std::string>());
            }
        }
    } else if (j.contains("headers") && j["headers"].is_array()) {
        value.headers = j["headers"].get<std::vector<std::pair<std::string, std::string>>>();
    }
}

void to_json(nlohmann::json& j, const CloudModelInfo& value) {
    j = nlohmann::json{{"schema_version", 1},
                       {"source", "cloud"},
                       {"atomic_code", value.atomic_code},
                       {"atomic_name", value.atomic_name},
                       {"model_type", value.model_type},
                       {"description", value.description},
                       {"provider_ref", value.provider_ref},
                       {"provider_name", value.provider_name},
                       {"remote_model", value.remote_model},
                       {"capabilities",
                        {{"vision", value.vision},
                         {"text", value.text},
                         {"json", value.json_output},
                         {"multi_image", value.multi_image},
                         {"max_images", value.max_images}}},
                       {"defaults",
                        {{"timeout_ms", value.timeout_ms},
                         {"max_tokens", value.max_tokens},
                         {"temperature", value.temperature},
                         {"top_p", value.top_p}}},
                       {"enabled", value.enabled},
                       {"status", value.status},
                       {"latency_ms", value.latency_ms},
                       {"last_test_at", value.last_test_at},
                       {"last_error", value.last_error},
                       {"created_at", value.created_at},
                       {"updated_at", value.updated_at}};
}

void from_json(const nlohmann::json& j, CloudModelInfo& value) {
    value.atomic_code  = j.value("atomic_code", j.value("atomicCode", value.atomic_code));
    value.atomic_name  = j.value("atomic_name", j.value("atomicName", value.atomic_name));
    value.model_type   = j.value("model_type", j.value("modelType", value.model_type));
    value.description  = j.value("description", value.description);
    value.provider_ref = j.value("provider_ref", j.value("providerRef", value.provider_ref));
    value.remote_model = j.value("remote_model", j.value("remoteModel", value.remote_model));
    value.enabled      = j.value("enabled", value.enabled);
    if (j.contains("capabilities") && j["capabilities"].is_object()) {
        const auto& capabilities = j["capabilities"];
        value.vision       = capabilities.value("vision", value.vision);
        value.text         = capabilities.value("text", value.text);
        value.json_output  = capabilities.value("json", value.json_output);
        value.multi_image  = capabilities.value("multi_image", value.multi_image);
        value.max_images   = capabilities.value("max_images", value.max_images);
    }
    if (j.contains("defaults") && j["defaults"].is_object()) {
        const auto& defaults = j["defaults"];
        value.timeout_ms     = defaults.value("timeout_ms", value.timeout_ms);
        value.max_tokens     = defaults.value("max_tokens", value.max_tokens);
        value.temperature    = defaults.value("temperature", value.temperature);
        value.top_p          = defaults.value("top_p", value.top_p);
    }
    value.status       = j.value("status", value.status);
    value.latency_ms   = j.value("latency_ms", value.latency_ms);
    value.last_test_at = j.value("last_test_at", value.last_test_at);
    value.last_error   = j.value("last_error", value.last_error);
    value.created_at   = j.value("created_at", value.created_at);
    value.updated_at   = j.value("updated_at", value.updated_at);
}

void to_json(nlohmann::json& j, const CloudTestResult& value) {
    j = nlohmann::json{{"ok", value.ok},
                       {"latency_ms", value.latency_ms},
                       {"error", value.error},
                       {"message", value.message},
                       {"models", value.models}};
}

void to_json(nlohmann::json& j, const CloudInferResult& value) {
    j = nlohmann::json{{"ok", value.ok},
                       {"error", value.error},
                       {"raw_text", value.raw_text},
                       {"structured", value.structured},
                       {"latency_ms", value.latency_ms},
                       {"prompt_tokens", value.prompt_tokens},
                       {"completion_tokens", value.completion_tokens}};
}

void to_json(nlohmann::json& j, const CloudPatrolTask& value) {
    j = nlohmann::json{{"id", value.id},
                       {"name", value.name},
                       {"camera_id", value.camera_id},
                       {"camera_name", value.camera_name},
                       {"atomic_code", value.atomic_code},
                       {"prompt", value.prompt},
                       {"interval_minutes", value.interval_minutes},
                       {"enabled", value.enabled},
                       {"created_at", value.created_at},
                       {"updated_at", value.updated_at},
                       {"next_run_at", value.next_run_at},
                       {"last_run_at", value.last_run_at},
                       {"last_status", value.last_status},
                       {"last_error", value.last_error},
                       {"run_count", value.run_count}};
}

void from_json(const nlohmann::json& j, CloudPatrolTask& value) {
    value.id               = j.value("id", value.id);
    value.name             = j.value("name", value.name);
    value.camera_id        = j.value("camera_id", value.camera_id);
    value.camera_name      = j.value("camera_name", value.camera_name);
    value.atomic_code      = j.value("atomic_code", value.atomic_code);
    value.prompt           = j.value("prompt", value.prompt);
    value.interval_minutes = j.value("interval_minutes", value.interval_minutes);
    value.enabled          = j.value("enabled", value.enabled);
    value.created_at       = j.value("created_at", value.created_at);
    value.updated_at       = j.value("updated_at", value.updated_at);
    value.next_run_at      = j.value("next_run_at", value.next_run_at);
    value.last_run_at      = j.value("last_run_at", value.last_run_at);
    value.last_status      = j.value("last_status", value.last_status);
    value.last_error       = j.value("last_error", value.last_error);
    value.run_count        = j.value("run_count", value.run_count);
}

void to_json(nlohmann::json& j, const CloudPatrolResult& value) {
    j = nlohmann::json{{"id", value.id},
                       {"task_id", value.task_id},
                       {"task_name", value.task_name},
                       {"camera_id", value.camera_id},
                       {"camera_name", value.camera_name},
                       {"timestamp", value.timestamp},
                       {"ok", value.ok},
                       {"error", value.error},
                       {"decision", value.decision},
                       {"category", value.category},
                       {"severity", value.severity},
                       {"confidence", value.confidence},
                       {"description", value.description},
                       {"suggestions", value.suggestions},
                       {"labels", value.labels},
                       {"latency_ms", value.latency_ms},
                       {"prompt_tokens", value.prompt_tokens},
                       {"completion_tokens", value.completion_tokens}};
}

void from_json(const nlohmann::json& j, CloudPatrolResult& value) {
    value.id                = j.value("id", value.id);
    value.task_id           = j.value("task_id", value.task_id);
    value.task_name         = j.value("task_name", value.task_name);
    value.camera_id         = j.value("camera_id", value.camera_id);
    value.camera_name       = j.value("camera_name", value.camera_name);
    value.timestamp         = j.value("timestamp", value.timestamp);
    value.ok                = j.value("ok", value.ok);
    value.error             = j.value("error", value.error);
    value.decision          = j.value("decision", value.decision);
    value.category          = j.value("category", value.category);
    value.severity          = j.value("severity", value.severity);
    value.confidence        = j.value("confidence", value.confidence);
    value.description       = j.value("description", value.description);
    value.suggestions       = j.value("suggestions", value.suggestions);
    value.labels            = j.value("labels", value.labels);
    value.latency_ms        = j.value("latency_ms", value.latency_ms);
    value.prompt_tokens     = j.value("prompt_tokens", value.prompt_tokens);
    value.completion_tokens = j.value("completion_tokens", value.completion_tokens);
}

void to_json(nlohmann::json& j, const CloudAnnotationProject& value) {
    j = nlohmann::json{{"id", value.id},
                       {"name", value.name},
                       {"camera_id", value.camera_id},
                       {"camera_name", value.camera_name},
                       {"atomic_code", value.atomic_code},
                       {"prompt", value.prompt},
                       {"interval_minutes", value.interval_minutes},
                       {"enabled", value.enabled},
                       {"created_at", value.created_at},
                       {"updated_at", value.updated_at},
                       {"next_capture_at", value.next_capture_at},
                       {"last_capture_at", value.last_capture_at},
                       {"last_status", value.last_status},
                       {"last_error", value.last_error},
                       {"sample_count", value.sample_count},
                       {"pending_count", value.pending_count},
                       {"approved_count", value.approved_count},
                       {"rejected_count", value.rejected_count}};
}

void from_json(const nlohmann::json& j, CloudAnnotationProject& value) {
    value.id               = j.value("id", value.id);
    value.name             = j.value("name", value.name);
    value.camera_id        = j.value("camera_id", value.camera_id);
    value.camera_name      = j.value("camera_name", value.camera_name);
    value.atomic_code      = j.value("atomic_code", value.atomic_code);
    value.prompt           = j.value("prompt", value.prompt);
    value.interval_minutes = j.value("interval_minutes", value.interval_minutes);
    value.enabled          = j.value("enabled", value.enabled);
    value.created_at       = j.value("created_at", value.created_at);
    value.updated_at       = j.value("updated_at", value.updated_at);
    value.next_capture_at  = j.value("next_capture_at", value.next_capture_at);
    value.last_capture_at  = j.value("last_capture_at", value.last_capture_at);
    value.last_status      = j.value("last_status", value.last_status);
    value.last_error       = j.value("last_error", value.last_error);
    value.sample_count     = j.value("sample_count", value.sample_count);
    value.pending_count    = j.value("pending_count", value.pending_count);
    value.approved_count   = j.value("approved_count", value.approved_count);
    value.rejected_count   = j.value("rejected_count", value.rejected_count);
}

void to_json(nlohmann::json& j, const CloudAnnotationSample& value) {
    j = nlohmann::json{{"id", value.id},
                       {"project_id", value.project_id},
                       {"camera_id", value.camera_id},
                       {"camera_name", value.camera_name},
                       {"timestamp", value.timestamp},
                       {"image_url", value.image_url},
                       {"description", value.description},
                       {"labels", value.labels},
                       {"vlm_result", value.vlm_result},
                       {"status", value.status},
                       {"review_note", value.review_note},
                       {"reviewed_at", value.reviewed_at}};
}

void from_json(const nlohmann::json& j, CloudAnnotationSample& value) {
    value.id          = j.value("id", value.id);
    value.project_id  = j.value("project_id", value.project_id);
    value.camera_id   = j.value("camera_id", value.camera_id);
    value.camera_name = j.value("camera_name", value.camera_name);
    value.timestamp   = j.value("timestamp", value.timestamp);
    value.image_url   = j.value("image_url", value.image_url);
    value.description = j.value("description", value.description);
    value.labels      = j.value("labels", value.labels);
    value.vlm_result  = j.value("vlm_result", nlohmann::json::object());
    value.status      = j.value("status", value.status);
    value.review_note = j.value("review_note", value.review_note);
    value.reviewed_at = j.value("reviewed_at", value.reviewed_at);
}

CloudModelServiceImpl::Paths CloudModelServiceImpl::ResolvePaths() const {
    Paths paths;
    paths.root      = path::GetBaseDir();
    paths.providers = (fs::path(paths.root) / "cloud-providers").string();
    paths.models    = (fs::path(paths.root) / "cloud-models").string();
    paths.key_file  = (fs::path(paths.providers) / ".secret.key").string();
    paths.usage_file = (fs::path(paths.root) / "cloud-model-usage.json").string();
    paths.studio     = (fs::path(paths.root) / "cloud-studio").string();
    paths.patrol     = (fs::path(paths.studio) / "patrol").string();
    paths.patrol_results = (fs::path(paths.studio) / "patrol-results").string();
    paths.annotations     = (fs::path(paths.studio) / "annotations").string();
    return paths;
}

CloudModelServiceImpl::~CloudModelServiceImpl() {
    StopWorker();
}

void CloudModelServiceImpl::Init() {
    std::lock_guard<std::mutex> lock(mutex_);
    paths_ = ResolvePaths();
    std::error_code ec;
    fs::create_directories(paths_.providers, ec);
    if (ec) {
        LOG_WARN("{}create provider dir failed: {}", kTag, ec.message());
    }
    fs::create_directories(paths_.models, ec);
    if (ec) {
        LOG_WARN("{}create cloud model dir failed: {}", kTag, ec.message());
    }
    fs::create_directories(paths_.patrol, ec);
    fs::create_directories(paths_.patrol_results, ec);
    fs::create_directories(paths_.annotations, ec);
    std::string error;
    if (!LoadSecretKey(secret_key_, error)) {
        LOG_WARN("{}secret key unavailable: {}", kTag, error);
    }
    initialized_ = true;
    StartWorker();
}

void CloudModelServiceImpl::EnsureInitialized() {
    if (initialized_) {
        return;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    if (initialized_) {
        return;
    }
    paths_ = ResolvePaths();
    std::error_code ec;
    fs::create_directories(paths_.providers, ec);
    fs::create_directories(paths_.models, ec);
    fs::create_directories(paths_.patrol, ec);
    fs::create_directories(paths_.patrol_results, ec);
    fs::create_directories(paths_.annotations, ec);
    std::string error;
    LoadSecretKey(secret_key_, error);
    initialized_ = true;
    StartWorker();
}

bool CloudModelServiceImpl::LoadSecretKey(std::string& key, std::string& error) {
    std::error_code ec;
    if (fs::exists(paths_.key_file, ec)) {
        std::ifstream stream(paths_.key_file, std::ios::binary);
        if (!stream) {
            error = "cannot open local secret key";
            return false;
        }
        key.assign(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
        if (key.size() != 32) {
            key.clear();
            error = "invalid local secret key length";
            return false;
        }
        return true;
    }

    unsigned char raw[32]{};
    if (!ReadRandomBytes(raw, sizeof(raw))) {
        error = "cannot read random bytes";
        return false;
    }
    key.assign(reinterpret_cast<const char*>(raw), sizeof(raw));
    std::ofstream stream(paths_.key_file, std::ios::binary | std::ios::trunc);
    if (!stream) {
        key.clear();
        error = "cannot create local secret key";
        return false;
    }
    stream.write(key.data(), static_cast<std::streamsize>(key.size()));
    stream.close();
    chmod(paths_.key_file.c_str(), S_IRUSR | S_IWUSR);
    return true;
}

std::string CloudModelServiceImpl::EncryptSecret(const std::string& plaintext) const {
    if (plaintext.empty()) {
        return {};
    }
    if (secret_key_.size() != 32) {
        LOG_WARN("{}cannot encrypt API key: local secret key missing", kTag);
        return {};
    }
    unsigned char nonce[12]{};
    if (!ReadRandomBytes(nonce, sizeof(nonce))) {
        return {};
    }
    const std::string iv(reinterpret_cast<const char*>(nonce), sizeof(nonce));
    const auto cipher = util::EncAesGcmNoPadding(plaintext, secret_key_, iv);
    return "v1:" + util::EncBase64(iv + cipher);
}

std::string CloudModelServiceImpl::DecryptSecret(const std::string& encoded) const {
    if (encoded.rfind("v1:", 0) != 0) {
        return {};
    }
    const auto packed = util::DecBase64(encoded.substr(3));
    if (packed.size() <= 12 + 16 || secret_key_.size() != 32) {
        return {};
    }
    const std::string iv = packed.substr(0, 12);
    return util::DecAesGcmNoPadding(packed.substr(12), secret_key_, iv);
}

std::string CloudModelServiceImpl::MaskSecret(const std::string& plaintext) const {
    if (plaintext.empty()) {
        return {};
    }
    if (plaintext.size() <= 8) {
        return "********";
    }
    return plaintext.substr(0, 4) + "****" + plaintext.substr(plaintext.size() - 4);
}

bool CloudModelServiceImpl::ReadProviderFile(const std::string& file_path, CloudProviderInfo& info,
                                             std::string& error) const {
    nlohmann::json doc;
    auto result = util::JsonFileUtil::ReadJsonFile(file_path, doc);
    if (result != util::ErrorEnum::Success || !doc.is_object()) {
        error = "provider config unreadable";
        return false;
    }
    try {
        info = doc.get<CloudProviderInfo>();
    } catch (const std::exception& exception) {
        error = exception.what();
        return false;
    }
    if (doc.contains("api_key_cipher") && doc["api_key_cipher"].is_string()) {
        info.api_key = DecryptSecret(doc["api_key_cipher"].get<std::string>());
    } else if (doc.contains("api_key") && doc["api_key"].is_string()) {
        // Legacy plaintext file. It is migrated on the next save.
        info.api_key = doc["api_key"].get<std::string>();
    }
    info.has_api_key = !info.api_key.empty();
    info.api_key_mask = MaskSecret(info.api_key);
    return true;
}

bool CloudModelServiceImpl::WriteProviderFile(const CloudProviderInfo& info, std::string& error) {
    if (!path::IsSafePathComponent(info.id, 96)) {
        error = "invalid provider id";
        return false;
    }
    nlohmann::json doc = info;
    doc.erase("api_key");
    doc["api_key_cipher"] = EncryptSecret(info.api_key);
    const auto file_path  = (fs::path(paths_.providers) / (info.id + ".json")).string();
    auto result           = util::JsonFileUtil::WriteJsonFile(file_path, doc);
    if (result != util::ErrorEnum::Success) {
        error = "cannot write provider config";
        return false;
    }
    chmod(file_path.c_str(), S_IRUSR | S_IWUSR);
    return true;
}

bool CloudModelServiceImpl::ReadModelFile(const std::string& file_path, CloudModelInfo& info,
                                          std::string& error) const {
    nlohmann::json doc;
    auto result = util::JsonFileUtil::ReadJsonFile(file_path, doc);
    if (result != util::ErrorEnum::Success || !doc.is_object()) {
        error = "cloud model config unreadable";
        return false;
    }
    try {
        info = doc.get<CloudModelInfo>();
    } catch (const std::exception& exception) {
        error = exception.what();
        return false;
    }
    return true;
}

bool CloudModelServiceImpl::WriteModelFile(const CloudModelInfo& info, std::string& error) {
    if (!path::IsSafePathComponent(info.atomic_code, 128)) {
        error = "invalid cloud model code";
        return false;
    }
    const fs::path directory = fs::path(paths_.models) / info.atomic_code;
    std::error_code ec;
    fs::create_directories(directory, ec);
    if (ec) {
        error = "cannot create cloud model directory";
        return false;
    }
    nlohmann::json doc = info;
    auto result        = util::JsonFileUtil::WriteJsonFile((directory / "config.json").string(), doc);
    if (result != util::ErrorEnum::Success) {
        error = "cannot write cloud model config";
        return false;
    }
    return true;
}

std::vector<CloudProviderInfo> CloudModelServiceImpl::ListProviders() {
    EnsureInitialized();
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<CloudProviderInfo> result;
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(paths_.providers, ec)) {
        if (!entry.is_regular_file() || entry.path().extension() != ".json") {
            continue;
        }
        CloudProviderInfo info;
        std::string error;
        if (ReadProviderFile(entry.path().string(), info, error)) {
            result.push_back(std::move(info));
        } else {
            LOG_WARN("{}skip provider {}: {}", kTag, entry.path().string(), error);
        }
    }
    std::sort(result.begin(), result.end(),
              [](const auto& left, const auto& right) { return left.name < right.name; });
    return result;
}

util::ErrorEnum CloudModelServiceImpl::GetProvider(const std::string& id, CloudProviderInfo& info) {
    if (!path::IsSafePathComponent(id, 96)) {
        return util::ErrorEnum::InvalidParam;
    }
    EnsureInitialized();
    std::lock_guard<std::mutex> lock(mutex_);
    const auto file_path = (fs::path(paths_.providers) / (id + ".json")).string();
    std::error_code ec;
    if (!fs::exists(file_path, ec)) {
        return util::ErrorEnum::NoSuchId;
    }
    std::string error;
    if (!ReadProviderFile(file_path, info, error)) {
        return util::ErrorEnum::FileAnalysisFailed;
    }
    return util::ErrorEnum::Success;
}

util::ErrorEnum CloudModelServiceImpl::SaveProvider(const CloudProviderInfo& info, bool& created) {
    EnsureInitialized();
    if (!path::IsSafePathComponent(info.id, 96) || info.name.empty() || info.base_url.empty()) {
        return util::ErrorEnum::InvalidParam;
    }
    if (info.max_concurrency < 1 || info.max_concurrency > 128 || info.timeout_ms < 1000) {
        return util::ErrorEnum::InvalidParam;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    const auto file_path = (fs::path(paths_.providers) / (info.id + ".json")).string();
    std::error_code ec;
    created = !fs::exists(file_path, ec);

    CloudProviderInfo persisted = info;
    persisted.base_url          = NormalizeBaseUrl(info.base_url);
    persisted.endpoint          = NormalizeEndpoint(info.endpoint);
    if (created) {
        persisted.status       = "unchecked";
        persisted.latency_ms   = 0;
        persisted.last_error.clear();
        persisted.last_test_at.clear();
    } else {
        CloudProviderInfo existing;
        std::string error;
        if (ReadProviderFile(file_path, existing, error)) {
            if (persisted.api_key.empty()) {
                persisted.api_key = existing.api_key;
            }
            if (persisted.status == "unchecked") {
                persisted.status       = existing.status;
                persisted.latency_ms   = existing.latency_ms;
                persisted.last_test_at = existing.last_test_at;
                persisted.last_error   = existing.last_error;
            }
        }
    }
    persisted.has_api_key = !persisted.api_key.empty();
    std::string error;
    if (!WriteProviderFile(persisted, error)) {
        LOG_WARN("{}save provider {} failed: {}", kTag, info.id, error);
        return util::ErrorEnum::FileOpenFailed;
    }
    return util::ErrorEnum::Success;
}

util::ErrorEnum CloudModelServiceImpl::DeleteProvider(const std::string& id) {
    if (!path::IsSafePathComponent(id, 96)) {
        return util::ErrorEnum::InvalidParam;
    }
    EnsureInitialized();
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& entry : fs::directory_iterator(paths_.models)) {
        if (!entry.is_directory()) {
            continue;
        }
        CloudModelInfo model;
        std::string error;
        if (ReadModelFile((entry.path() / "config.json").string(), model, error) &&
            model.provider_ref == id) {
            return util::ErrorEnum::ExistedId;
        }
    }
    const auto file_path = (fs::path(paths_.providers) / (id + ".json")).string();
    std::error_code ec;
    if (!fs::exists(file_path, ec)) {
        return util::ErrorEnum::NoSuchId;
    }
    if (!fs::remove(file_path, ec) || ec) {
        return util::ErrorEnum::FileOpenFailed;
    }
    return util::ErrorEnum::Success;
}

std::string CloudModelServiceImpl::NormalizeBaseUrl(std::string value) const {
    while (!value.empty() && std::isspace(static_cast<unsigned char>(value.front()))) {
        value.erase(value.begin());
    }
    while (!value.empty() && std::isspace(static_cast<unsigned char>(value.back()))) {
        value.pop_back();
    }
    return TrimRightSlash(std::move(value));
}

std::string CloudModelServiceImpl::NormalizeEndpoint(std::string value) const {
    while (!value.empty() && std::isspace(static_cast<unsigned char>(value.front()))) {
        value.erase(value.begin());
    }
    while (!value.empty() && std::isspace(static_cast<unsigned char>(value.back()))) {
        value.pop_back();
    }
    return NormalizeEndpointValue(std::move(value));
}

std::string CloudModelServiceImpl::BuildUrl(const std::string& base_url, const std::string& path) const {
    return TrimRightSlash(base_url) + NormalizeEndpointValue(path);
}

std::vector<std::pair<std::string, std::string>> CloudModelServiceImpl::BuildHeaders(
    const CloudProviderInfo& info) const {
    auto headers = info.headers;
    if (!info.api_key.empty()) {
        headers.emplace_back("Authorization", "Bearer " + info.api_key);
    }
    return headers;
}

CloudTestResult CloudModelServiceImpl::ProbeProvider(const CloudProviderInfo& info) {
    CloudTestResult result;
    if (info.base_url.empty()) {
        result.error = "base_url is required";
        return result;
    }
    auto& registry = ServiceRegistry::Instance();
    if (!registry.Has<IHttpClient>()) {
        result.error = "http client unavailable";
        return result;
    }
    const auto started = Clock::now();
    HttpRequestOptions transport;
    transport.proxy      = info.proxy;
    transport.tls_verify = info.tls_verify;
    auto response = registry.Get<IHttpClient>().GetWithOptions(
        JoinModelsUrl(info.base_url), 5, std::max<long>(1, (info.timeout_ms + 999) / 1000),
        BuildHeaders(info), transport);
    result.latency_ms = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - started).count();
    if (response.statusCode >= 200 && response.statusCode < 300) {
        result.ok      = true;
        result.models  = ParseModelIds(response.body);
        result.message = result.models.empty() ? "连接成功，未返回模型列表" : "连接成功";
        return result;
    }
    result.error = "HTTP " + std::to_string(response.statusCode);
    const auto text = ExtractErrorText(response.body);
    if (!text.empty()) {
        result.error += ": " + text;
    }
    return result;
}

CloudTestResult CloudModelServiceImpl::ProbeRemoteModel(const CloudProviderInfo& provider,
                                                        const CloudModelInfo& model) {
    auto result = ProbeProvider(provider);
    if (!result.ok) {
        return result;
    }
    if (model.remote_model.empty()) {
        result.ok      = false;
        result.error   = "remote_model is required";
        result.message.clear();
        return result;
    }
    if (std::find(result.models.begin(), result.models.end(), model.remote_model) != result.models.end()) {
        result.ok      = true;
        result.message = "模型存在且 Provider 可访问";
        return result;
    }

    auto& registry = ServiceRegistry::Instance();
    const auto body = nlohmann::json{{"model", model.remote_model},
                                     {"messages", nlohmann::json::array({{{"role", "user"}, {"content", "ping"}}})},
                                     {"max_tokens", 8},
                                     {"temperature", 0}}
                          .dump();
    const auto started = Clock::now();
    HttpRequestOptions transport;
    transport.proxy      = provider.proxy;
    transport.tls_verify = provider.tls_verify;
    auto response = registry.Get<IHttpClient>().PostWithOptions(
        BuildUrl(provider.base_url, provider.endpoint), body, "application/json", 5,
        std::max<long>(1, (model.timeout_ms + 999) / 1000), BuildHeaders(provider), transport);
    result.latency_ms +=
        std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - started).count();
    if (response.statusCode >= 200 && response.statusCode < 300) {
        result.ok      = true;
        result.message = "模型调用成功（/models 未列出该模型）";
        return result;
    }
    result.ok = false;
    result.error = "模型不可用：HTTP " + std::to_string(response.statusCode);
    const auto text = ExtractErrorText(response.body);
    if (!text.empty()) {
        result.error += ": " + text;
    }
    result.message.clear();
    return result;
}

CloudTestResult CloudModelServiceImpl::TestProvider(const std::string& id) {
    CloudProviderInfo info;
    if (GetProvider(id, info) != util::ErrorEnum::Success) {
        CloudTestResult result;
        result.error = "provider not found";
        return result;
    }
    auto result = ProbeProvider(info);
    BestEffortTouchProviderTest(info, result);
    return result;
}

CloudTestResult CloudModelServiceImpl::TestProviderConfig(const CloudProviderInfo& info) {
    CloudProviderInfo probe = info;
    if (!probe.api_key.empty()) {
        // Test the unsaved value directly; never persist it from this endpoint.
    } else if (!info.id.empty()) {
        CloudProviderInfo existing;
        if (GetProvider(info.id, existing) == util::ErrorEnum::Success) {
            probe.api_key = existing.api_key;
        }
    }
    return ProbeProvider(probe);
}

CloudTestResult CloudModelServiceImpl::ListProviderModels(const std::string& id) {
    CloudProviderInfo info;
    if (GetProvider(id, info) != util::ErrorEnum::Success) {
        CloudTestResult result;
        result.error = "provider not found";
        return result;
    }
    auto result = ProbeProvider(info);
    if (result.ok) {
        result.message = result.models.empty() ? "连接成功，未返回模型列表" : "模型列表已拉取";
    }
    return result;
}

void CloudModelServiceImpl::BestEffortTouchProviderTest(CloudProviderInfo& info,
                                                         const CloudTestResult& result) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto file_path = (fs::path(paths_.providers) / (info.id + ".json")).string();
    CloudProviderInfo persisted;
    std::string error;
    if (!ReadProviderFile(file_path, persisted, error)) {
        return;
    }
    persisted.status       = result.ok ? "available" : "error";
    persisted.latency_ms   = result.latency_ms;
    persisted.last_test_at = NowText();
    persisted.last_error   = result.ok ? "" : result.error;
    WriteProviderFile(persisted, error);
}

std::vector<CloudModelInfo> CloudModelServiceImpl::ListModels() {
    EnsureInitialized();
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<CloudModelInfo> result;
    std::error_code ec;
    std::map<std::string, CloudProviderInfo> providers;
    for (const auto& entry : fs::directory_iterator(paths_.providers, ec)) {
        if (!entry.is_regular_file() || entry.path().extension() != ".json") {
            continue;
        }
        CloudProviderInfo provider;
        std::string error;
        if (ReadProviderFile(entry.path().string(), provider, error)) {
            providers[provider.id] = provider;
        }
    }
    for (const auto& entry : fs::directory_iterator(paths_.models, ec)) {
        if (!entry.is_directory()) {
            continue;
        }
        CloudModelInfo info;
        std::string error;
        if (!ReadModelFile((entry.path() / "config.json").string(), info, error)) {
            continue;
        }
        const auto provider = providers.find(info.provider_ref);
        if (provider != providers.end()) {
            info.provider_name = provider->second.name;
            if (info.status == "unchecked") {
                info.status = provider->second.status;
            }
        }
        result.push_back(std::move(info));
    }
    std::sort(result.begin(), result.end(), [](const auto& left, const auto& right) {
        return left.atomic_name < right.atomic_name;
    });
    return result;
}

util::ErrorEnum CloudModelServiceImpl::GetModel(const std::string& code, CloudModelInfo& info) {
    if (!path::IsSafePathComponent(code, 128)) {
        return util::ErrorEnum::InvalidParam;
    }
    EnsureInitialized();
    std::lock_guard<std::mutex> lock(mutex_);
    const auto file_path = (fs::path(paths_.models) / code / "config.json").string();
    std::error_code ec;
    if (!fs::exists(file_path, ec)) {
        return util::ErrorEnum::NoSuchId;
    }
    std::string error;
    if (!ReadModelFile(file_path, info, error)) {
        return util::ErrorEnum::FileAnalysisFailed;
    }
    CloudProviderInfo provider;
    if (ReadProviderFile((fs::path(paths_.providers) / (info.provider_ref + ".json")).string(), provider,
                         error)) {
        info.provider_name = provider.name;
    }
    return util::ErrorEnum::Success;
}

util::ErrorEnum CloudModelServiceImpl::SaveModel(const CloudModelInfo& info, bool& created) {
    EnsureInitialized();
    if (!path::IsSafePathComponent(info.atomic_code, 128) || info.atomic_name.empty() ||
        info.provider_ref.empty() || info.remote_model.empty() || info.model_type.empty()) {
        return util::ErrorEnum::InvalidParam;
    }
    if (info.max_images < 1 || info.max_images > 16 || info.max_tokens < 1 || info.max_tokens > 131072 ||
        info.timeout_ms < 1000) {
        return util::ErrorEnum::InvalidParam;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    CloudProviderInfo provider;
    std::string provider_error;
    if (!ReadProviderFile((fs::path(paths_.providers) / (info.provider_ref + ".json")).string(), provider,
                          provider_error)) {
        return util::ErrorEnum::NoSuchId;
    }
    const auto directory = fs::path(paths_.models) / info.atomic_code;
    std::error_code ec;
    created = !fs::exists(directory, ec);

    CloudModelInfo persisted = info;
    if (created) {
        persisted.created_at = NowMs();
        persisted.status     = "unchecked";
        persisted.latency_ms = 0;
        persisted.last_error.clear();
        persisted.last_test_at.clear();
    } else {
        CloudModelInfo existing;
        std::string error;
        if (ReadModelFile((directory / "config.json").string(), existing, error)) {
            persisted.created_at = existing.created_at;
            if (persisted.status == "unchecked") {
                persisted.status       = existing.status;
                persisted.latency_ms   = existing.latency_ms;
                persisted.last_test_at = existing.last_test_at;
                persisted.last_error   = existing.last_error;
            }
        }
    }
    persisted.updated_at = NowMs();
    std::string error;
    if (!WriteModelFile(persisted, error)) {
        LOG_WARN("{}save model {} failed: {}", kTag, info.atomic_code, error);
        return util::ErrorEnum::FileOpenFailed;
    }
    return util::ErrorEnum::Success;
}

util::ErrorEnum CloudModelServiceImpl::DeleteModel(const std::string& code) {
    if (!path::IsSafePathComponent(code, 128)) {
        return util::ErrorEnum::InvalidParam;
    }
    EnsureInitialized();
    std::lock_guard<std::mutex> lock(mutex_);
    const auto directory = fs::path(paths_.models) / code;
    std::error_code ec;
    if (!fs::exists(directory, ec)) {
        return util::ErrorEnum::NoSuchId;
    }
    fs::remove_all(directory, ec);
    return ec ? util::ErrorEnum::FileMoveFailed : util::ErrorEnum::Success;
}

CloudTestResult CloudModelServiceImpl::TestModel(const std::string& code) {
    CloudModelInfo model;
    if (GetModel(code, model) != util::ErrorEnum::Success) {
        CloudTestResult result;
        result.error = "cloud model not found";
        return result;
    }
    CloudProviderInfo provider;
    if (GetProvider(model.provider_ref, provider) != util::ErrorEnum::Success) {
        CloudTestResult result;
        result.error = "provider not found";
        return result;
    }
    auto result = ProbeRemoteModel(provider, model);
    BestEffortTouchModelTest(model, result);
    return result;
}

void CloudModelServiceImpl::BestEffortTouchModelTest(CloudModelInfo& info,
                                                      const CloudTestResult& result) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto file_path = (fs::path(paths_.models) / info.atomic_code / "config.json").string();
    CloudModelInfo persisted;
    std::string error;
    if (!ReadModelFile(file_path, persisted, error)) {
        return;
    }
    persisted.status       = result.ok ? "available" : "error";
    persisted.latency_ms   = result.latency_ms;
    persisted.last_test_at = NowText();
    persisted.last_error   = result.ok ? "" : result.error;
    persisted.updated_at   = NowMs();
    WriteModelFile(persisted, error);
}

bool CloudModelServiceImpl::ResolveRuntime(const std::string& code, CloudModelRuntime& runtime,
                                           std::string* error) {
    CloudModelInfo model;
    if (GetModel(code, model) != util::ErrorEnum::Success) {
        if (error) {
            *error = "cloud model not found";
        }
        return false;
    }
    if (!model.enabled) {
        if (error) {
            *error = "cloud model disabled";
        }
        return false;
    }
    CloudProviderInfo provider;
    if (GetProvider(model.provider_ref, provider) != util::ErrorEnum::Success) {
        if (error) {
            *error = "provider not found";
        }
        return false;
    }
    if (!provider.enabled) {
        if (error) {
            *error = "provider disabled";
        }
        return false;
    }
    runtime.provider_id         = provider.id;
    runtime.model_name          = model.atomic_name;
    runtime.base_url            = provider.base_url;
    runtime.endpoint            = provider.endpoint;
    runtime.api_key             = provider.api_key;
    runtime.remote_model        = model.remote_model;
    runtime.proxy               = provider.proxy;
    runtime.timeout_ms          = model.timeout_ms;
    runtime.max_tokens          = model.max_tokens;
    runtime.max_concurrency     = provider.max_concurrency;
    runtime.rate_limit_per_min  = provider.rate_limit_per_min;
    runtime.temperature         = model.temperature;
    runtime.top_p               = model.top_p;
    runtime.tls_verify          = provider.tls_verify;
    runtime.headers             = provider.headers;
    return true;
}

VideoFramePtr CloudModelServiceImpl::LoadInferFrame(const CloudInferRequest& request, std::string& error) {
    auto& registry = ServiceRegistry::Instance();

    if (!request.camera_id.empty()) {
        try {
            return registry.Get<ICameraTaskConfig>().CaptureImage(request.camera_id, 8000);
        } catch (const std::exception& exception) {
            error = std::string("camera capture failed: ") + exception.what();
            return nullptr;
        }
    }

    std::vector<uint8_t> jpeg;
    if (!request.image_base64.empty()) {
        jpeg = util::DecBase64Vec(request.image_base64);
    } else if (!request.image_url.empty()) {
        std::string local_path;
        const std::string& url = request.image_url;
        if (url.rfind("data:image/", 0) == 0) {
            const auto comma = url.find(',');
            if (comma != std::string::npos) {
                jpeg = util::DecBase64Vec(url.substr(comma + 1));
            }
        } else if (url.rfind("/web/", 0) == 0) {
            local_path = (fs::path(path::GetWebRootPath()) / url.substr(5)).string();
        } else if (!url.empty() && url.front() == '/') {
            local_path = (fs::path(path::GetBaseDir()) / url.substr(1)).string();
        } else {
            local_path = url;
        }
        if (jpeg.empty() && !local_path.empty()) {
            jpeg = util::ReadFileBin(local_path, 32ULL * 1024 * 1024);
        }
    }

    if (jpeg.empty()) {
        error = "camera_id, image_url or image_base64 is required";
        return nullptr;
    }
    try {
        return registry.Get<IVideoFrameCodec>().DecodeJpeg(jpeg);
    } catch (const std::exception& exception) {
        error = std::string("image decode failed: ") + exception.what();
        return nullptr;
    }
}

CloudInferResult CloudModelServiceImpl::InferFrame(const CloudInferRequest& request,
                                                   const VideoFramePtr& frame,
                                                   CloudVlmPriority priority) {
    CloudInferResult result;
    if (!VideoFrameValid(frame)) {
        result.error = "image frame is invalid";
        return result;
    }

    CloudModelRuntime runtime;
    std::string runtime_error;
    if (!ResolveRuntime(request.atomic_code, runtime, &runtime_error)) {
        result.error = runtime_error.empty() ? "cloud model is unavailable" : runtime_error;
        return result;
    }

    OpenAiVlmConfig config;
    config.provider          = "cloud";
    config.provider_id       = runtime.provider_id;
    config.cloud_model_code  = request.atomic_code;
    config.display_name      = runtime.model_name;
    config.base_url          = runtime.base_url;
    config.api_key           = runtime.api_key;
    config.proxy             = runtime.proxy;
    config.model             = runtime.remote_model;
    config.endpoint          = runtime.endpoint;
    config.timeout_ms        = runtime.timeout_ms;
    config.max_tokens        = runtime.max_tokens;
    config.temperature       = runtime.temperature;
    config.top_p             = runtime.top_p;
    config.max_concurrency   = runtime.max_concurrency;
    config.rate_limit_per_min = runtime.rate_limit_per_min;
    config.tls_verify        = runtime.tls_verify;
    config.headers           = runtime.headers;
    config.json_output       = request.json_mode;

    Qwen3VLGenerationParam generation;
    generation.temperature = runtime.temperature;
    generation.top_p       = runtime.top_p;

    const std::string prompt = request.prompt.empty()
                                   ? "请描述画面内容，并给出是否发现异常、类别、严重度、置信度和处置建议。"
                                   : request.prompt;
    const int wait_ms = request.wait_ms > 0 ? request.wait_ms : runtime.timeout_ms;
    auto structured = OpenAiVlmClient::GenerateStructured(
        config, {frame}, prompt, generation, priority, wait_ms);

    result.ok                = structured.error == util::ErrorEnum::Success;
    result.error             = structured.error_message;
    result.raw_text          = structured.raw_text;
    result.latency_ms        = structured.latency_ms;
    result.prompt_tokens     = structured.prompt_tokens;
    result.completion_tokens = structured.completion_tokens;
    result.structured        = nlohmann::json{{"decision", structured.decision},
                                              {"category", structured.category},
                                              {"severity", structured.severity},
                                              {"confidence", structured.confidence},
                                              {"description", structured.description},
                                              {"suggestions", structured.suggestions},
                                              {"labels", structured.labels},
                                              {"need_human_review", structured.need_human_review},
                                              {"parsed", structured.parsed}};
    if (!structured.raw.is_null()) {
        result.structured["raw"] = structured.raw;
    }
    return result;
}

CloudInferResult CloudModelServiceImpl::Infer(const CloudInferRequest& request) {
    if (!path::IsSafePathComponent(request.atomic_code, 128)) {
        CloudInferResult result;
        result.error = "invalid atomic_code";
        return result;
    }
    std::string error;
    auto frame = LoadInferFrame(request, error);
    if (!frame) {
        CloudInferResult result;
        result.error = error.empty() ? "failed to load image frame" : error;
        return result;
    }
    return InferFrame(request, frame);
}

std::string CloudModelServiceImpl::PatrolResultPath(const std::string& task_id) const {
    return (fs::path(paths_.patrol_results) / (task_id + ".json")).string();
}

std::string CloudModelServiceImpl::AnnotationSamplePath(const std::string& project_id) const {
    return (fs::path(paths_.annotations) / project_id / "samples.json").string();
}

nlohmann::json CloudModelServiceImpl::ReadJsonArrayBestEffort(const std::string& path) const {
    nlohmann::json doc = nlohmann::json::array();
    std::error_code ec;
    if (!fs::exists(path, ec)) {
        return doc;
    }
    if (util::JsonFileUtil::ReadJsonArray(path, doc) != util::ErrorEnum::Success ||
        !doc.is_array()) {
        doc = nlohmann::json::array();
    }
    return doc;
}

bool CloudModelServiceImpl::WriteJsonArrayBestEffort(const std::string& path,
                                                     const nlohmann::json& array) {
    const auto parent = fs::path(path).parent_path();
    if (!parent.empty()) {
        std::error_code ec;
        fs::create_directories(parent, ec);
    }
    return util::JsonFileUtil::WriteJsonFile(path, array) == util::ErrorEnum::Success;
}

bool CloudModelServiceImpl::ReadPatrolTaskFile(const std::string& path, CloudPatrolTask& info) const {
    nlohmann::json doc;
    if (util::JsonFileUtil::ReadJsonFile(path, doc) != util::ErrorEnum::Success ||
        !doc.is_object()) {
        return false;
    }
    try {
        info = doc.get<CloudPatrolTask>();
        return !info.id.empty();
    } catch (const std::exception&) {
        return false;
    }
}

bool CloudModelServiceImpl::WritePatrolTaskFile(const CloudPatrolTask& info) {
    nlohmann::json doc = info;
    const auto path = (fs::path(paths_.patrol) / (info.id + ".json")).string();
    return util::JsonFileUtil::WriteJsonFile(path, doc) == util::ErrorEnum::Success;
}

bool CloudModelServiceImpl::ReadAnnotationProjectFile(const std::string& path,
                                                      CloudAnnotationProject& info) const {
    nlohmann::json doc;
    if (util::JsonFileUtil::ReadJsonFile(path, doc) != util::ErrorEnum::Success ||
        !doc.is_object()) {
        return false;
    }
    try {
        info = doc.get<CloudAnnotationProject>();
        return !info.id.empty();
    } catch (const std::exception&) {
        return false;
    }
}

bool CloudModelServiceImpl::WriteAnnotationProjectFile(const CloudAnnotationProject& info) {
    nlohmann::json doc = info;
    const auto path = (fs::path(paths_.annotations) / (info.id + ".json")).string();
    return util::JsonFileUtil::WriteJsonFile(path, doc) == util::ErrorEnum::Success;
}

void CloudModelServiceImpl::RefreshAnnotationCounts(CloudAnnotationProject& project,
                                                    const nlohmann::json& samples) const {
    project.sample_count   = 0;
    project.pending_count  = 0;
    project.approved_count = 0;
    project.rejected_count = 0;
    for (const auto& item : samples) {
        if (!item.is_object()) {
            continue;
        }
        ++project.sample_count;
        const auto status = item.value("status", std::string{"pending"});
        if (status == "approved") {
            ++project.approved_count;
        } else if (status == "rejected") {
            ++project.rejected_count;
        } else {
            ++project.pending_count;
        }
    }
}

void CloudModelServiceImpl::AppendPatrolResult(const CloudPatrolResult& result) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto doc = ReadJsonArrayBestEffort(PatrolResultPath(result.task_id));
    doc.push_back(result);
    while (doc.size() > 200) {
        doc.erase(doc.begin());
    }
    WriteJsonArrayBestEffort(PatrolResultPath(result.task_id), doc);
}

CloudAnnotationSample CloudModelServiceImpl::AppendAnnotationSample(const CloudAnnotationSample& sample,
                                                                    std::string* error) {
    if (sample.id.empty() || sample.project_id.empty()) {
        if (error) {
            *error = "sample id and project_id are required";
        }
        return {};
    }
    std::lock_guard<std::mutex> lock(mutex_);
    const auto sample_path = AnnotationSamplePath(sample.project_id);
    auto samples = ReadJsonArrayBestEffort(sample_path);
    samples.push_back(sample);
    while (samples.size() > 2000) {
        samples.erase(samples.begin());
    }
    if (!WriteJsonArrayBestEffort(sample_path, samples)) {
        if (error) {
            *error = "failed to write annotation samples";
        }
        return {};
    }
    const auto project_path = (fs::path(paths_.annotations) / (sample.project_id + ".json")).string();
    CloudAnnotationProject project;
    if (ReadAnnotationProjectFile(project_path, project)) {
        RefreshAnnotationCounts(project, samples);
        project.last_capture_at = sample.timestamp;
        project.next_capture_at = sample.timestamp +
                                  static_cast<int64_t>(project.interval_minutes) * 60 * 1000;
        project.last_status = "success";
        project.updated_at  = sample.timestamp;
        WriteAnnotationProjectFile(project);
    }
    return sample;
}

std::vector<CloudPatrolTask> CloudModelServiceImpl::ListPatrolTasks() {
    EnsureInitialized();
    std::vector<CloudPatrolTask> tasks;
    std::error_code ec;
    std::lock_guard<std::mutex> lock(mutex_);
    if (!fs::exists(paths_.patrol, ec)) {
        return tasks;
    }
    for (const auto& entry : fs::directory_iterator(paths_.patrol, ec)) {
        if (ec || !entry.is_regular_file() || entry.path().extension() != ".json") {
            continue;
        }
        CloudPatrolTask task;
        if (ReadPatrolTaskFile(entry.path().string(), task)) {
            tasks.push_back(std::move(task));
        }
    }
    std::sort(tasks.begin(), tasks.end(), [](const auto& lhs, const auto& rhs) {
        return lhs.created_at > rhs.created_at;
    });
    return tasks;
}

util::ErrorEnum CloudModelServiceImpl::SavePatrolTask(CloudPatrolTask& info, bool& created) {
    EnsureInitialized();
    if (info.name.empty() || info.camera_id.empty() || info.atomic_code.empty()) {
        return util::ErrorEnum::InvalidParam;
    }
    if (info.id.empty()) {
        info.id = util::GenerateUUID();
    }
    if (!path::IsSafePathComponent(info.id, 128)) {
        return util::ErrorEnum::InvalidParam;
    }
    info.interval_minutes = std::clamp(info.interval_minutes, 1, 1440);
    const int64_t now = util::GetMilliseconds();
    std::lock_guard<std::mutex> lock(mutex_);
    const auto path = (fs::path(paths_.patrol) / (info.id + ".json")).string();
    std::error_code ec;
    created = !fs::exists(path, ec);
    if (created) {
        info.created_at = now;
    }
    if (info.next_run_at <= 0) {
        info.next_run_at = now + static_cast<int64_t>(info.interval_minutes) * 60 * 1000;
    }
    info.updated_at = now;
    if (!WritePatrolTaskFile(info)) {
        return util::ErrorEnum::FileOpenFailed;
    }
    worker_cv_.notify_all();
    return util::ErrorEnum::Success;
}

util::ErrorEnum CloudModelServiceImpl::DeletePatrolTask(const std::string& id) {
    EnsureInitialized();
    if (!path::IsSafePathComponent(id, 128)) {
        return util::ErrorEnum::InvalidParam;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    std::error_code ec;
    const auto path = (fs::path(paths_.patrol) / (id + ".json")).string();
    if (!fs::exists(path, ec)) {
        return util::ErrorEnum::NoSuchId;
    }
    fs::remove(path, ec);
    fs::remove(PatrolResultPath(id), ec);
    return util::ErrorEnum::Success;
}

CloudPatrolResult CloudModelServiceImpl::RunPatrolTask(const std::string& id, std::string* error) {
    CloudPatrolTask task;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto path = (fs::path(paths_.patrol) / (id + ".json")).string();
        if (!ReadPatrolTaskFile(path, task)) {
            if (error) {
                *error = "patrol task not found";
            }
            return {};
        }
    }

    CloudPatrolResult result;
    result.id          = util::GenerateUUID();
    result.task_id     = task.id;
    result.task_name   = task.name;
    result.camera_id   = task.camera_id;
    result.camera_name = task.camera_name;
    result.timestamp   = util::GetMilliseconds();

    CloudInferRequest request;
    request.atomic_code = task.atomic_code;
    request.camera_id   = task.camera_id;
    request.prompt      = task.prompt;
    auto inferred       = Infer(request);
    result.ok           = inferred.ok;
    result.error        = inferred.error;
    result.latency_ms   = inferred.latency_ms;
    result.prompt_tokens = inferred.prompt_tokens;
    result.completion_tokens = inferred.completion_tokens;
    if (inferred.structured.is_object()) {
        result.decision    = inferred.structured.value("decision", result.decision);
        result.category    = inferred.structured.value("category", result.category);
        result.severity    = inferred.structured.value("severity", result.severity);
        result.confidence  = inferred.structured.value("confidence", result.confidence);
        result.description = inferred.structured.value("description", result.description);
        result.suggestions = inferred.structured.value("suggestions", result.suggestions);
        result.labels      = inferred.structured.value("labels", result.labels);
    }
    if (!result.ok && result.error.empty()) {
        result.error = "cloud inference failed";
    }

    AppendPatrolResult(result);

    {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto path = (fs::path(paths_.patrol) / (task.id + ".json")).string();
        CloudPatrolTask persisted;
        if (ReadPatrolTaskFile(path, persisted)) {
            persisted.last_run_at = result.timestamp;
            persisted.next_run_at = result.timestamp +
                                    static_cast<int64_t>(persisted.interval_minutes) * 60 * 1000;
            persisted.last_status = result.ok ? "success" : "failed";
            persisted.last_error  = result.ok ? "" : result.error;
            persisted.run_count   = persisted.run_count + 1;
            persisted.updated_at  = result.timestamp;
            WritePatrolTaskFile(persisted);
        }
    }

    if (!result.ok && error) {
        *error = result.error;
    }
    return result;
}

std::vector<CloudPatrolResult> CloudModelServiceImpl::ListPatrolResults(const std::string& task_id,
                                                                        int limit) {
    EnsureInitialized();
    limit = std::clamp(limit, 1, 200);
    std::vector<CloudPatrolResult> results;
    std::vector<std::string> paths;
    if (!task_id.empty()) {
        paths.push_back(PatrolResultPath(task_id));
    } else {
        std::error_code ec;
        std::lock_guard<std::mutex> lock(mutex_);
        if (fs::exists(paths_.patrol_results, ec)) {
            for (const auto& entry : fs::directory_iterator(paths_.patrol_results, ec)) {
                if (!ec && entry.is_regular_file()) {
                    paths.push_back(entry.path().string());
                }
            }
        }
    }
    for (const auto& path : paths) {
        auto doc = ReadJsonArrayBestEffort(path);
        for (const auto& item : doc) {
            try {
                results.push_back(item.get<CloudPatrolResult>());
            } catch (const std::exception&) {
            }
        }
    }
    std::sort(results.begin(), results.end(), [](const auto& lhs, const auto& rhs) {
        return lhs.timestamp > rhs.timestamp;
    });
    if (results.size() > static_cast<size_t>(limit)) {
        results.resize(limit);
    }
    return results;
}

std::vector<CloudAnnotationProject> CloudModelServiceImpl::ListAnnotationProjects() {
    EnsureInitialized();
    std::vector<CloudAnnotationProject> projects;
    std::error_code ec;
    std::lock_guard<std::mutex> lock(mutex_);
    if (!fs::exists(paths_.annotations, ec)) {
        return projects;
    }
    for (const auto& entry : fs::directory_iterator(paths_.annotations, ec)) {
        if (ec || !entry.is_regular_file() || entry.path().extension() != ".json") {
            continue;
        }
        CloudAnnotationProject project;
        if (ReadAnnotationProjectFile(entry.path().string(), project)) {
            projects.push_back(std::move(project));
        }
    }
    std::sort(projects.begin(), projects.end(), [](const auto& lhs, const auto& rhs) {
        return lhs.created_at > rhs.created_at;
    });
    return projects;
}

util::ErrorEnum CloudModelServiceImpl::SaveAnnotationProject(CloudAnnotationProject& info,
                                                             bool& created) {
    EnsureInitialized();
    if (info.name.empty() || info.camera_id.empty()) {
        return util::ErrorEnum::InvalidParam;
    }
    if (info.id.empty()) {
        info.id = util::GenerateUUID();
    }
    if (!path::IsSafePathComponent(info.id, 128)) {
        return util::ErrorEnum::InvalidParam;
    }
    info.interval_minutes = std::clamp(info.interval_minutes, 1, 1440);
    const int64_t now = util::GetMilliseconds();
    std::lock_guard<std::mutex> lock(mutex_);
    const auto path = (fs::path(paths_.annotations) / (info.id + ".json")).string();
    std::error_code ec;
    created = !fs::exists(path, ec);
    if (created) {
        info.created_at = now;
        fs::create_directories(fs::path(paths_.annotations) / info.id, ec);
    }
    if (info.next_capture_at <= 0) {
        info.next_capture_at = now + static_cast<int64_t>(info.interval_minutes) * 60 * 1000;
    }
    info.updated_at = now;
    if (!WriteAnnotationProjectFile(info)) {
        return util::ErrorEnum::FileOpenFailed;
    }
    worker_cv_.notify_all();
    return util::ErrorEnum::Success;
}

util::ErrorEnum CloudModelServiceImpl::DeleteAnnotationProject(const std::string& id) {
    EnsureInitialized();
    if (!path::IsSafePathComponent(id, 128)) {
        return util::ErrorEnum::InvalidParam;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    std::error_code ec;
    const auto path = (fs::path(paths_.annotations) / (id + ".json")).string();
    if (!fs::exists(path, ec)) {
        return util::ErrorEnum::NoSuchId;
    }
    fs::remove_all(fs::path(paths_.annotations) / id, ec);
    fs::remove(path, ec);
    return util::ErrorEnum::Success;
}

CloudAnnotationSample CloudModelServiceImpl::CaptureAnnotation(const std::string& project_id,
                                                               std::string* error) {
    CloudAnnotationProject project;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto path = (fs::path(paths_.annotations) / (project_id + ".json")).string();
        if (!ReadAnnotationProjectFile(path, project)) {
            if (error) {
                *error = "annotation project not found";
            }
            return {};
        }
    }

    CloudInferRequest request;
    request.atomic_code = project.atomic_code;
    request.camera_id   = project.camera_id;
    request.prompt      = project.prompt;

    std::string frame_error;
    auto frame = LoadInferFrame(request, frame_error);
    CloudAnnotationSample sample;
    sample.id          = util::GenerateUUID();
    sample.project_id  = project.id;
    sample.camera_id   = project.camera_id;
    sample.camera_name = project.camera_name;
    sample.timestamp   = util::GetMilliseconds();

    if (!frame) {
        sample.status = "failed";
        if (error) {
            *error = frame_error.empty() ? "failed to capture frame" : frame_error;
        }
    } else {
        auto& codec = ServiceRegistry::Instance().Get<IVideoFrameCodec>();
        auto jpeg = codec.EncodeJpeg(frame, 92);
        if (jpeg.empty()) {
            sample.status = "failed";
            if (error) {
                *error = "failed to encode sample image";
            }
        } else {
            const auto web_dir = path::GetWebLocalPath(sample.timestamp);
            std::error_code ec;
            fs::create_directories(web_dir, ec);
            const auto file_name = sample.id + ".jpg";
            const auto local_path = (fs::path(web_dir) / file_name).string();
            if (!util::WriteFile(local_path, jpeg.data(), static_cast<int>(jpeg.size()))) {
                sample.status = "failed";
                if (error) {
                    *error = "failed to save sample image";
                }
            } else {
                sample.image_url = (fs::path(path::GetWebAcessPath(sample.timestamp)) / file_name).string();
                sample.status    = "pending";
            }
        }
    }

    if (sample.status == "pending" && !project.atomic_code.empty()) {
        auto inferred = InferFrame(request, frame, CloudVlmPriority::kAnnotation);
        if (inferred.structured.is_object()) {
            sample.vlm_result  = inferred.structured;
            sample.description = inferred.structured.value("description", std::string{});
            sample.labels      = inferred.structured.value("labels", std::vector<std::string>{});
        }
    }

    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto samples = ReadJsonArrayBestEffort(AnnotationSamplePath(project.id));
        samples.push_back(sample);
        while (samples.size() > 2000) {
            samples.erase(samples.begin());
        }
        WriteJsonArrayBestEffort(AnnotationSamplePath(project.id), samples);
        const auto path = (fs::path(paths_.annotations) / (project.id + ".json")).string();
        CloudAnnotationProject persisted;
        if (ReadAnnotationProjectFile(path, persisted)) {
            persisted.last_capture_at = sample.timestamp;
            persisted.next_capture_at = sample.timestamp +
                                        static_cast<int64_t>(persisted.interval_minutes) * 60 * 1000;
            persisted.last_status = sample.status == "failed" ? "failed" : "success";
            persisted.last_error  = sample.status == "failed" ? (error ? *error : "capture failed") : "";
            persisted.updated_at  = sample.timestamp;
            RefreshAnnotationCounts(persisted, samples);
            WriteAnnotationProjectFile(persisted);
        }
    }
    return sample;
}

std::vector<CloudAnnotationSample> CloudModelServiceImpl::ListAnnotationSamples(
    const std::string& project_id, const std::string& status, int limit) {
    EnsureInitialized();
    limit = std::clamp(limit, 1, 500);
    std::vector<CloudAnnotationSample> samples;
    auto doc = ReadJsonArrayBestEffort(AnnotationSamplePath(project_id));
    for (const auto& item : doc) {
        try {
            auto sample = item.get<CloudAnnotationSample>();
            if (status.empty() || sample.status == status) {
                samples.push_back(std::move(sample));
            }
        } catch (const std::exception&) {
        }
    }
    std::sort(samples.begin(), samples.end(), [](const auto& lhs, const auto& rhs) {
        return lhs.timestamp > rhs.timestamp;
    });
    if (samples.size() > static_cast<size_t>(limit)) {
        samples.resize(limit);
    }
    return samples;
}

util::ErrorEnum CloudModelServiceImpl::ReviewAnnotationSample(const std::string& project_id,
                                                              const std::string& sample_id,
                                                              const std::string& status,
                                                              const std::string& note) {
    EnsureInitialized();
    if (status != "approved" && status != "rejected" && status != "pending") {
        return util::ErrorEnum::InvalidParam;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    const auto sample_path = AnnotationSamplePath(project_id);
    auto samples = ReadJsonArrayBestEffort(sample_path);
    bool found = false;
    for (auto& item : samples) {
        if (item.value("id", std::string{}) == sample_id) {
            item["status"]      = status;
            item["review_note"] = note;
            item["reviewed_at"] = util::GetMilliseconds();
            found = true;
            break;
        }
    }
    if (!found) {
        return util::ErrorEnum::NoSuchId;
    }
    if (!WriteJsonArrayBestEffort(sample_path, samples)) {
        return util::ErrorEnum::FileOpenFailed;
    }
    const auto project_path = (fs::path(paths_.annotations) / (project_id + ".json")).string();
    CloudAnnotationProject project;
    if (ReadAnnotationProjectFile(project_path, project)) {
        RefreshAnnotationCounts(project, samples);
        project.updated_at = util::GetMilliseconds();
        WriteAnnotationProjectFile(project);
    }
    return util::ErrorEnum::Success;
}

void CloudModelServiceImpl::StartWorker() {
    // The production data path is now the flow engine. Periodic patrol and
    // annotation sampling no longer run on an independent thread; the AI
    // workbench keeps only test/config/query APIs. See 系统梳理与统一架构.md.
    LOG_INFO("{} periodic patrol/annotation worker disabled; use flow tasks instead", kTag);
}

void CloudModelServiceImpl::StopWorker() {
    if (!worker_running_.exchange(false)) {
        return;
    }
    worker_stop_.store(true);
    worker_cv_.notify_all();
    if (worker_.joinable()) {
        worker_.join();
    }
}

void CloudModelServiceImpl::WorkerLoop() {
    while (!worker_stop_.load()) {
        std::unique_lock<std::mutex> lock(worker_mutex_);
        worker_cv_.wait_for(lock, std::chrono::seconds(5), [this]() { return worker_stop_.load(); });
        lock.unlock();
        if (worker_stop_.load()) {
            break;
        }
        RunDueTasks();
    }
}

void CloudModelServiceImpl::RunDueTasks() {
    if (task_running_.exchange(true)) {
        return;
    }
    struct Guard {
        std::atomic<bool>& flag;
        ~Guard() { flag.store(false); }
    } guard{task_running_};

    const int64_t now = util::GetMilliseconds();
    for (auto& task : ListPatrolTasks()) {
        if (!task.enabled || task.next_run_at > now) {
            continue;
        }
        std::string error;
        RunPatrolTask(task.id, &error);
    }
    for (auto& project : ListAnnotationProjects()) {
        if (!project.enabled || project.next_capture_at > now) {
            continue;
        }
        std::string error;
        CaptureAnnotation(project.id, &error);
    }
}

nlohmann::json CloudModelServiceImpl::StudioOverview() {
    const auto providers = ListProviders();
    const auto models    = ListModels();
    const auto patrols   = ListPatrolTasks();
    const auto projects  = ListAnnotationProjects();

    int enabled_patrols = 0;
    for (const auto& task : patrols) {
        if (task.enabled) {
            ++enabled_patrols;
        }
    }
    int enabled_projects = 0;
    int pending_samples  = 0;
    for (const auto& project : projects) {
        if (project.enabled) {
            ++enabled_projects;
        }
        pending_samples += project.pending_count;
    }

    return nlohmann::json{{"providers", providers.size()},
                          {"cloud_models", models.size()},
                          {"patrol_tasks", patrols.size()},
                          {"enabled_patrol_tasks", enabled_patrols},
                          {"annotation_projects", projects.size()},
                          {"enabled_annotation_projects", enabled_projects},
                          {"pending_samples", pending_samples},
                          {"metrics", Metrics()},
                          {"scheduler", CloudVlmScheduler::Instance().Metrics()},
                          {"recent_patrol_results", ListPatrolResults("", 20)}};
}

bool CloudModelServiceImpl::IsCloudModel(const std::string& code) {
    if (!path::IsSafePathComponent(code, 128)) {
        return false;
    }
    EnsureInitialized();
    std::lock_guard<std::mutex> lock(mutex_);
    std::error_code ec;
    return fs::exists(fs::path(paths_.models) / code / "config.json", ec);
}

nlohmann::json CloudModelServiceImpl::Metrics() const {
    std::lock_guard<std::mutex> lock(metric_mutex_);
    auto latencies = recent_latencies_;
    std::sort(latencies.begin(), latencies.end());
    auto percentile = [&](double value) -> int64_t {
        if (latencies.empty()) {
            return 0;
        }
        const auto index = static_cast<size_t>(
            std::min<double>(static_cast<double>(latencies.size() - 1),
                             std::max<double>(0, value * static_cast<double>(latencies.size() - 1))));
        return latencies[index];
    };
    const auto success_rate = total_ == 0 ? 0.0 : static_cast<double>(success_) / static_cast<double>(total_);
    return nlohmann::json{{"total", total_},
                          {"success", success_},
                          {"failed", failed_},
                          {"timeout", timed_out_},
                          {"retried", retried_},
                          {"throttled", throttled_},
                          {"success_rate", success_rate},
                          {"last_latency_ms", last_latency_ms_},
                          {"p50_ms", percentile(0.50)},
                          {"p95_ms", percentile(0.95)},
                          {"recent_calls", latencies.size()}};
}

void CloudModelServiceImpl::RecordMetric(bool success, int64_t latency_ms, int status_code,
                                         bool timed_out, bool retry) {
    std::lock_guard<std::mutex> lock(metric_mutex_);
    ++total_;
    if (success) {
        ++success_;
    } else {
        ++failed_;
    }
    if (timed_out) {
        ++timed_out_;
    }
    if (retry) {
        ++retried_;
    }
    if (status_code == 429) {
        ++throttled_;
    }
    last_latency_ms_ = latency_ms;
    recent_latencies_.push_back(latency_ms);
    while (recent_latencies_.size() > 256) {
        recent_latencies_.pop_front();
    }
}

}  // namespace cosmo::service
