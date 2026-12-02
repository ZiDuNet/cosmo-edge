// GuangtieClient — signed client for the Guangtie Artemis open API.

#include "service/camera/GuangtieClient.h"

#include <curl/curl.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <ctime>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iomanip>
#include <locale>
#include <memory>
#include <sstream>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>

#include <cryptopp/base64.h>
#include <cryptopp/filters.h>
#include <cryptopp/hmac.h>
#include <cryptopp/sha.h>
#include <nlohmann/json.hpp>

#include "util/Log.h"
#include "util/PathUtil.h"
#include "util/TimeUtil.h"
#include "util/UuidUtil.h"

namespace cosmo::service {

namespace {

constexpr std::size_t kMaxResponseBytes = 16U * 1024U * 1024U;
constexpr int kMaxPages                 = 10000;

struct ResponseBuffer {
    std::string data;
    bool tooLarge{false};
};

std::string Trim(std::string value) {
    const auto isSpace = [](unsigned char ch) { return std::isspace(ch) != 0; };
    value.erase(value.begin(),
                std::find_if(value.begin(), value.end(), [&](char ch) {
                    return !isSpace(static_cast<unsigned char>(ch));
                }));
    value.erase(std::find_if(value.rbegin(), value.rend(),
                             [&](char ch) { return !isSpace(static_cast<unsigned char>(ch)); })
                    .base(),
                value.end());
    return value;
}

void ApplyEnvString(const char* name, std::string& target) {
    const char* value = std::getenv(name);
    if (value != nullptr && value[0] != '\0') {
        target = Trim(value);
    }
}

void ApplyEnvInt(const char* name, int& target) {
    const char* value = std::getenv(name);
    if (value == nullptr || value[0] == '\0') {
        return;
    }
    try {
        const int parsed = std::stoi(value);
        if (parsed > 0) {
            target = parsed;
        }
    } catch (const std::exception&) {
    }
}

std::string Lower(std::string value);

void ApplyEnvBool(const char* name, bool& target) {
    const char* value = std::getenv(name);
    if (value == nullptr || value[0] == '\0') {
        return;
    }
    const std::string normalized = Lower(Trim(value));
    if (normalized == "1" || normalized == "true" || normalized == "yes" || normalized == "on") {
        target = true;
    } else if (normalized == "0" || normalized == "false" || normalized == "no" ||
               normalized == "off") {
        target = false;
    }
}

std::string JsonString(const nlohmann::json& value, const char* key) {
    const auto it = value.find(key);
    if (it == value.end() || it->is_null()) {
        return {};
    }
    if (it->is_string()) {
        return it->get<std::string>();
    }
    if (it->is_number_integer()) {
        return std::to_string(it->get<long long>());
    }
    if (it->is_number_unsigned()) {
        return std::to_string(it->get<unsigned long long>());
    }
    if (it->is_boolean()) {
        return it->get<bool>() ? "true" : "false";
    }
    return it->dump();
}

int JsonInt(const nlohmann::json& value, const char* key, int fallback = 0) {
    const auto it = value.find(key);
    if (it == value.end() || it->is_null()) {
        return fallback;
    }
    try {
        if (it->is_number_integer()) {
            return it->get<int>();
        }
        if (it->is_string()) {
            return std::stoi(it->get<std::string>());
        }
    } catch (const std::exception&) {
    }
    return fallback;
}

std::string Lower(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(),
                   [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    return value;
}

bool IsOnline(const GuangtieCamera& camera) {
    // The numeric status convention is not documented by the platform. Prefer
    // the textual state and fall back to the observed status==0-online value.
    const auto name = Lower(camera.statusName);
    const bool explicitlyOffline =
        name.find("offline") != std::string::npos || camera.statusName.find("离线") != std::string::npos ||
        camera.statusName.find("不在线") != std::string::npos;
    const bool explicitlyOnline =
        name.find("online") != std::string::npos || camera.statusName.find("在线") != std::string::npos;
    return explicitlyOnline || (!explicitlyOffline && camera.status == 0);
}

std::string Rfc1123Date() {
    const std::time_t now = std::time(nullptr);
    std::tm utc{};
    gmtime_r(&now, &utc);
    std::ostringstream output;
    output.imbue(std::locale::classic());
    output << std::put_time(&utc, "%a, %d %b %Y %H:%M:%S GMT");
    return output.str();
}

std::string HmacSha256Base64(const std::string& secret, const std::string& message) {
    CryptoPP::HMAC<CryptoPP::SHA256> hmac(
        reinterpret_cast<const CryptoPP::byte*>(secret.data()), secret.size());
    std::string digest;
    CryptoPP::StringSource source(
        message, true,
        new CryptoPP::HashFilter(
            hmac, new CryptoPP::Base64Encoder(new CryptoPP::StringSink(digest), false)));
    return digest;
}

std::size_t CurlWrite(char* data, std::size_t size, std::size_t count, void* userData) {
    auto* buffer = static_cast<ResponseBuffer*>(userData);
    if (buffer == nullptr || data == nullptr) {
        return 0;
    }
    if (size != 0 && count > (kMaxResponseBytes / size)) {
        buffer->tooLarge = true;
        return 0;
    }
    const std::size_t bytes = size * count;
    if (bytes > kMaxResponseBytes || buffer->data.size() > kMaxResponseBytes - bytes) {
        buffer->tooLarge = true;
        return 0;
    }
    buffer->data.append(data, bytes);
    return bytes;
}

std::string NormalizeHost(std::string host) {
    host = Trim(std::move(host));
    while (!host.empty() && host.back() == '/') {
        host.pop_back();
    }
    return host;
}

std::string ParseErrorText(const nlohmann::json& response) {
    std::string message = JsonString(response, "msg");
    if (message.empty()) {
        message = JsonString(response, "message");
    }
    if (message.empty()) {
        message = "平台未返回错误描述";
    }
    return message;
}

void CheckPlatformResponse(const nlohmann::json& response, const std::string& operation) {
    if (!response.is_object()) {
        throw GuangtieError("INVALID_RESPONSE", operation + "失败：平台返回内容不是 JSON 对象");
    }
    const std::string code = JsonString(response, "code");
    if (code == "0") {
        return;
    }
    if (code.empty()) {
        throw GuangtieError("INVALID_RESPONSE", operation + "失败：平台响应缺少 code");
    }
    throw GuangtieError(code, operation + "失败：code=" + code + "，" + ParseErrorText(response));
}

}  // namespace

std::string BuildGuangtieStringToSign(const std::string& method, const std::string& path,
                                      const std::string& date, const std::string& nonce,
                                      const std::string& appKey) {
    return method + "\n" + "*/*" + "\n" + "application/json" + "\n" + date + "\n" +
           "x-ca-key:" + appKey + "\n" + "x-ca-nonce:" + nonce + "\n" + path;
}

std::string BuildGuangtieSignature(const std::string& appSecret, const std::string& stringToSign) {
    return HmacSha256Base64(appSecret, stringToSign);
}

std::vector<GuangtieRegion> BuildGuangtieRegionTree(std::vector<GuangtieRegion> flat) {
    std::unordered_map<std::string, std::size_t> indexByCode;
    indexByCode.reserve(flat.size());
    for (std::size_t i = 0; i < flat.size(); ++i) {
        indexByCode[flat[i].indexCode] = i;
    }

    std::vector<std::vector<std::size_t>> children(flat.size());
    std::vector<bool> hasParent(flat.size(), false);
    for (std::size_t i = 0; i < flat.size(); ++i) {
        const auto parent = indexByCode.find(flat[i].parentIndexCode);
        if (parent != indexByCode.end() && parent->second != i) {
            children[parent->second].push_back(i);
            hasParent[i] = true;
        }
    }

    std::unordered_set<std::size_t> built;
    std::function<GuangtieRegion(std::size_t, std::unordered_set<std::size_t>&)> build =
        [&](std::size_t index, std::unordered_set<std::size_t>& path) -> GuangtieRegion {
        GuangtieRegion node = flat[index];
        node.children.clear();
        if (!path.insert(index).second) {
            return node;
        }
        std::vector<std::size_t> ordered = children[index];
        std::stable_sort(ordered.begin(), ordered.end(), [&](std::size_t lhs, std::size_t rhs) {
            return flat[lhs].name < flat[rhs].name;
        });
        for (const auto child : ordered) {
            node.children.push_back(build(child, path));
        }
        path.erase(index);
        built.insert(index);
        return node;
    };

    std::vector<std::size_t> roots;
    for (std::size_t i = 0; i < flat.size(); ++i) {
        if (!hasParent[i]) {
            roots.push_back(i);
        }
    }
    std::stable_sort(roots.begin(), roots.end(), [&](std::size_t lhs, std::size_t rhs) {
        return flat[lhs].name < flat[rhs].name;
    });

    std::vector<GuangtieRegion> tree;
    tree.reserve(roots.size());
    for (const auto root : roots) {
        if (built.count(root) != 0) {
            continue;
        }
        std::unordered_set<std::size_t> path;
        tree.push_back(build(root, path));
    }

    // A cycle (or an orphan whose parent was filtered out) has no root and
    // would otherwise disappear. Surface each remaining component once.
    std::vector<std::size_t> leftovers;
    for (std::size_t i = 0; i < flat.size(); ++i) {
        if (built.count(i) == 0) {
            leftovers.push_back(i);
        }
    }
    std::stable_sort(leftovers.begin(), leftovers.end(), [&](std::size_t lhs, std::size_t rhs) {
        return flat[lhs].name < flat[rhs].name;
    });
    for (const auto index : leftovers) {
        if (built.count(index) != 0) {
            continue;
        }
        std::unordered_set<std::size_t> path;
        tree.push_back(build(index, path));
    }
    return tree;
}

GuangtieError::GuangtieError(std::string code, std::string message)
    : std::runtime_error(std::move(message)), code_(std::move(code)) {}

GuangtieConfig GuangtieConfig::Load() {
    GuangtieConfig config;
    const auto path = (std::filesystem::path(cosmo::path::GetCfgPath()) / "GuangtieConfig.json").string();
    std::ifstream input(path);
    if (input.is_open()) {
        auto document = nlohmann::json::parse(input, nullptr, false);
        if (document.is_object()) {
            const auto readString = [&](const char* key, std::string& target) {
                const auto value = JsonString(document, key);
                if (!value.empty()) {
                    target = value;
                }
            };
            readString("host", config.host);
            readString("appKey", config.appKey);
            readString("ak", config.appKey);
            readString("appSecret", config.appSecret);
            readString("sk", config.appSecret);
            readString("innerHost", config.innerHost);
            readString("publicHost", config.publicHost);
            const auto readInt = [&](const char* key, int& target) {
                const int value = JsonInt(document, key, 0);
                if (value > 0) {
                    target = value;
                }
            };
            readInt("timeoutSeconds", config.timeoutSeconds);
            readInt("pageSize", config.pageSize);
            readInt("tokenTtlSeconds", config.tokenTtlSeconds);
            readInt("cacheTtlSeconds", config.cacheTtlSeconds);
            readInt("guardIntervalSeconds", config.guardIntervalSeconds);
            if (document.contains("tlsVerify") && document["tlsVerify"].is_boolean()) {
                config.tlsVerify = document["tlsVerify"].get<bool>();
            }
        } else {
            LOG_WARN("{}", "GuangtieConfig.json is not a valid JSON object; using environment/defaults");
        }
    }

    ApplyEnvString("COSMO_GUANGTIE_HOST", config.host);
    ApplyEnvString("COSMO_GUANGTIE_AK", config.appKey);
    ApplyEnvString("COSMO_GUANGTIE_SK", config.appSecret);
    ApplyEnvString("COSMO_GUANGTIE_INNER_HOST", config.innerHost);
    ApplyEnvString("COSMO_GUANGTIE_PUBLIC_HOST", config.publicHost);
    ApplyEnvInt("COSMO_GUANGTIE_TIMEOUT_SECONDS", config.timeoutSeconds);
    ApplyEnvInt("COSMO_GUANGTIE_TOKEN_TTL_SECONDS", config.tokenTtlSeconds);
    ApplyEnvInt("COSMO_GUANGTIE_CACHE_TTL_SECONDS", config.cacheTtlSeconds);
    ApplyEnvInt("COSMO_GUANGTIE_GUARD_INTERVAL_SECONDS", config.guardIntervalSeconds);
    ApplyEnvBool("COSMO_GUANGTIE_TLS_VERIFY", config.tlsVerify);

    config.host                 = NormalizeHost(std::move(config.host));
    config.innerHost            = Trim(std::move(config.innerHost));
    config.publicHost           = Trim(std::move(config.publicHost));
    config.timeoutSeconds       = std::clamp(config.timeoutSeconds, 1, 300);
    config.pageSize             = std::clamp(config.pageSize, 1, 500);
    config.tokenTtlSeconds      = std::clamp(config.tokenTtlSeconds, 1, 3600);
    config.cacheTtlSeconds      = std::clamp(config.cacheTtlSeconds, 1, 3600);
    config.guardIntervalSeconds = std::clamp(config.guardIntervalSeconds, 1, 300);
    return config;
}

GuangtieClient::GuangtieClient(GuangtieConfig config) : config_(std::move(config)) {}

std::string GuangtieClient::Sign(const std::string& method, const std::string& path,
                                 const std::string& date, const std::string& nonce) const {
    return BuildGuangtieSignature(
        config_.appSecret,
        BuildGuangtieStringToSign(method, path, date, nonce, config_.appKey));
}

std::string GuangtieClient::Post(const std::string& path, const std::string& jsonBody) {
    if (!config_.HasCredentials()) {
        throw GuangtieError(
            "CREDENTIALS_MISSING",
            "广铁 AK/SK 未配置，请设置 COSMO_GUANGTIE_AK / COSMO_GUANGTIE_SK 或写入 GuangtieConfig.json");
    }

    const std::string date  = Rfc1123Date();
    const std::string nonce = util::GenerateUUID();
    const std::string signature = Sign("POST", path, date, nonce);

    std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> curl(curl_easy_init(), curl_easy_cleanup);
    if (!curl) {
        throw GuangtieError("HTTP_INIT_FAILED", "广铁请求失败：无法初始化 HTTP 客户端");
    }

    curl_slist* rawHeaders = nullptr;
    const auto appendHeader = [&](const std::string& value) {
        rawHeaders = curl_slist_append(rawHeaders, value.c_str());
        return rawHeaders != nullptr;
    };
    const bool headersOk =
        appendHeader("Accept: */*") && appendHeader("Content-Type: application/json") &&
        appendHeader("Date: " + date) && appendHeader("X-Ca-Key: " + config_.appKey) &&
        appendHeader("X-Ca-Nonce: " + nonce) && appendHeader("X-Ca-Signature: " + signature) &&
        appendHeader("X-Ca-Signature-Headers: x-ca-key,x-ca-nonce");
    std::unique_ptr<curl_slist, decltype(&curl_slist_free_all)> headers(rawHeaders, curl_slist_free_all);
    if (!headersOk) {
        throw GuangtieError("HTTP_INIT_FAILED", "广铁请求失败：无法构造请求头");
    }

    ResponseBuffer response;
    char errorBuffer[CURL_ERROR_SIZE] = {};
    const std::string url             = config_.host + path;
    curl_easy_setopt(curl.get(), CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl.get(), CURLOPT_POST, 1L);
    curl_easy_setopt(curl.get(), CURLOPT_POSTFIELDS, jsonBody.data());
    curl_easy_setopt(curl.get(), CURLOPT_POSTFIELDSIZE_LARGE,
                     static_cast<curl_off_t>(jsonBody.size()));
    curl_easy_setopt(curl.get(), CURLOPT_HTTPHEADER, headers.get());
    curl_easy_setopt(curl.get(), CURLOPT_CONNECTTIMEOUT, static_cast<long>(config_.timeoutSeconds));
    curl_easy_setopt(curl.get(), CURLOPT_TIMEOUT, static_cast<long>(config_.timeoutSeconds));
    curl_easy_setopt(curl.get(), CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl.get(), CURLOPT_FOLLOWLOCATION, 0L);
    curl_easy_setopt(curl.get(), CURLOPT_WRITEFUNCTION, CurlWrite);
    curl_easy_setopt(curl.get(), CURLOPT_WRITEDATA, &response);
    curl_easy_setopt(curl.get(), CURLOPT_ERRORBUFFER, errorBuffer);
    // The Guangtie deployment uses a self-signed/private certificate chain.
    // Match the reference integration: TLS transport without peer verification.
    curl_easy_setopt(curl.get(), CURLOPT_SSL_VERIFYPEER, config_.tlsVerify ? 1L : 0L);
    curl_easy_setopt(curl.get(), CURLOPT_SSL_VERIFYHOST, config_.tlsVerify ? 2L : 0L);

    const CURLcode result = curl_easy_perform(curl.get());
    if (result != CURLE_OK) {
        if (response.tooLarge) {
            throw GuangtieError("RESPONSE_TOO_LARGE", "广铁请求失败：平台响应超过 16MB");
        }
        const std::string detail = errorBuffer[0] != '\0' ? errorBuffer : curl_easy_strerror(result);
        throw GuangtieError("HTTP_FAILED", "广铁请求失败：网络错误，" + detail);
    }
    if (response.tooLarge) {
        throw GuangtieError("RESPONSE_TOO_LARGE", "广铁请求失败：平台响应超过 16MB");
    }

    long statusCode = 0;
    curl_easy_getinfo(curl.get(), CURLINFO_RESPONSE_CODE, &statusCode);
    if (statusCode < 200 || statusCode >= 300) {
        std::string body = response.data.substr(0, std::min<std::size_t>(response.data.size(), 300));
        throw GuangtieError("HTTP_" + std::to_string(statusCode),
                            "广铁请求失败：HTTP " + std::to_string(statusCode) + "，" + body);
    }

    auto document = nlohmann::json::parse(response.data, nullptr, false);
    if (document.is_discarded()) {
        throw GuangtieError("INVALID_RESPONSE", "广铁请求失败：平台返回内容不是合法 JSON");
    }
    return document.dump();
}

std::vector<GuangtieRegion> GuangtieClient::ListRegions() {
    std::vector<GuangtieRegion> result;
    const int pageSize = config_.pageSize;
    for (int page = 1; page <= kMaxPages; ++page) {
        nlohmann::json request;
        request["pageNo"]   = page;
        request["pageSize"] = pageSize;
        request["orderBy"]  = "regionName";
        request["orderType"] = "asc";
        const auto response = nlohmann::json::parse(Post("/artemis/api/resource/v1/regions", request.dump()));
        CheckPlatformResponse(response, "拉取广铁区域");
        const auto& data = response["data"];
        if (!data.is_object()) {
            throw GuangtieError("INVALID_RESPONSE", "拉取广铁区域失败：data 不是对象");
        }
        const auto& list = data["list"];
        if (!list.is_array() || list.empty()) {
            break;
        }
        for (const auto& item : list) {
            GuangtieRegion region;
            region.indexCode       = JsonString(item, "indexCode");
            region.name            = JsonString(item, "name");
            region.parentIndexCode = JsonString(item, "parentIndexCode");
            if (!region.indexCode.empty()) {
                result.push_back(std::move(region));
            }
        }
        const int total = JsonInt(data, "total", 0);
        if (static_cast<int>(list.size()) < pageSize ||
            (total > 0 && page * pageSize >= total)) {
            break;
        }
    }
    return result;
}

std::vector<GuangtieRegion> GuangtieClient::RegionTree() {
    return BuildGuangtieRegionTree(ListRegions());
}

std::vector<GuangtieCamera> GuangtieClient::ListCameras() {
    std::vector<GuangtieCamera> result;
    const int pageSize = config_.pageSize;
    for (int page = 1; page <= kMaxPages; ++page) {
        nlohmann::json request;
        request["pageNo"]   = page;
        request["pageSize"] = pageSize;
        request["orderBy"]  = "cameraName";
        request["orderType"] = "asc";
        const auto response = nlohmann::json::parse(Post("/artemis/api/resource/v1/cameras", request.dump()));
        CheckPlatformResponse(response, "拉取广铁摄像头");
        const auto& data = response["data"];
        if (!data.is_object()) {
            throw GuangtieError("INVALID_RESPONSE", "拉取广铁摄像头失败：data 不是对象");
        }
        const auto& list = data["list"];
        if (!list.is_array() || list.empty()) {
            break;
        }
        for (const auto& item : list) {
            GuangtieCamera camera;
            camera.indexCode       = JsonString(item, "cameraIndexCode");
            camera.name            = JsonString(item, "cameraName");
            camera.regionIndexCode = JsonString(item, "regionIndexCode");
            camera.status          = JsonInt(item, "status", 0);
            camera.statusName      = JsonString(item, "statusName");
            camera.installLocation = JsonString(item, "installLocation");
            camera.treatyType      = JsonString(item, "treatyType");
            camera.online          = IsOnline(camera);
            if (!camera.indexCode.empty()) {
                result.push_back(std::move(camera));
            }
        }
        const int total = JsonInt(data, "total", 0);
        if (static_cast<int>(list.size()) < pageSize ||
            (total > 0 && page * pageSize >= total)) {
            break;
        }
    }
    return result;
}

std::string GuangtieClient::PreviewUrlWithTranscode(const std::string& indexCode, int streamType,
                                                    const std::string& protocol, int transcode) {
    nlohmann::json request;
    request["cameraIndexCode"] = indexCode;
    request["streamType"]      = streamType;
    request["protocol"]        = protocol;
    request["transmode"]       = 0;
    request["expand"]          = "transcode=" + std::to_string(transcode);
    request["streamform"]      = "ps";
    const auto response =
        nlohmann::json::parse(Post("/artemis/api/video/v2/cameras/previewURLs", request.dump()));
    CheckPlatformResponse(response, "广铁取流");
    const auto& data = response["data"];
    if (!data.is_object()) {
        throw GuangtieError("INVALID_RESPONSE", "广铁取流失败：data 不是对象");
    }
    std::string url = Trim(JsonString(data, "url"));
    if (url.empty()) {
        throw GuangtieError("EMPTY_URL", "广铁取流失败：平台返回空地址");
    }
    if (!config_.innerHost.empty() && !config_.publicHost.empty()) {
        std::size_t position = 0;
        while ((position = url.find(config_.innerHost, position)) != std::string::npos) {
            url.replace(position, config_.innerHost.size(), config_.publicHost);
            position += config_.publicHost.size();
        }
    }
    return url;
}

GuangtiePreview GuangtieClient::PreviewUrl(const std::string& indexCode, int streamType,
                                           const std::string& protocol) {
    std::string url;
    try {
        // The platform may return an H.265 source for a preview URL.  Browsers
        // cannot play H.265 over HTTP-FLV, and transcoding every preview on the
        // local box is both slow and expensive at high channel counts.  Prefer
        // the platform-side H.264 transcode, matching the proven legacy
        // deployment; fall back to the original stream only when the platform
        // rejects transcoding for that camera.
        url = PreviewUrlWithTranscode(indexCode, streamType, protocol, 1);
    } catch (const GuangtieError& firstError) {
        try {
            url = PreviewUrlWithTranscode(indexCode, streamType, protocol, 0);
        } catch (const GuangtieError& secondError) {
            throw GuangtieError(firstError.Code(),
                                std::string(firstError.what()) + "；transcode=0 重试失败：" +
                                    secondError.what());
        }
    }
    GuangtiePreview preview;
    preview.url      = std::move(url);
    preview.protocol = Lower(protocol);
    preview.streamType = streamType;
    preview.tokenExpireAt =
        util::GetMilliseconds() + static_cast<int64_t>(config_.tokenTtlSeconds) * 1000;
    return preview;
}

}  // namespace cosmo::service
