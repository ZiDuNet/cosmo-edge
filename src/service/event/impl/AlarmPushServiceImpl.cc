// AlarmPushServiceImpl — Alarm push service — pushes alarm events to an external HTTP

#include "service/event/impl/AlarmPushServiceImpl.h"

#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <nlohmann/json.hpp>
#include <sstream>
#include <utility>

#include "service/algorithm/IAlgorithmQuery.h"
#include "service/detail/ServiceRegistry.h"
#include "service/event/IAlarmRecordService.h"
#include "service/event/IEventNotifier.h"
#include "service/network/INetworkConfig.h"
#include "service/system/IAppInfoService.h"
#include "service/system/IConfigReadService.h"
#include "platform/WifiPlatform.h"
#include "util/CipherUtil.h"
#include "util/DateTimeFormat.h"
#include "util/FormatString.h"
#include "util/HttpUrlUtil.h"
#include "util/JsonStructUtil.h"
#include "util/Log.h"
#include "util/PathUtil.h"
#include "util/StringUtil.h"
#include "util/TimeUtil.h"
#include "util/UuidUtil.h"

namespace cosmo::service {

namespace {
    constexpr int kOfflinePushIntervalMs = 60 * 1000;           // 1 minute
    constexpr int64_t kRetryWindowMs     = 24 * 3600 * 1000LL;  // 24 hours
    constexpr int64_t kMinEventAgeMs     = 60 * 1000;           // 1 minute

    bool IsDingtalkRobot(const std::string& url) {
        return url.find("oapi.dingtalk.com") != std::string::npos &&
               url.find("/robot/send") != std::string::npos;
    }

    // Keep user-controlled text from breaking the markdown structure while
    // preserving the readable content of channel and algorithm names.
    std::string MarkdownSafe(const std::string& value) {
        std::string out;
        out.reserve(value.size());
        for (char ch : value) {
            if (ch == '\r' || ch == '\n') {
                out.push_back(' ');
            } else if (ch == '#' || ch == '*' || ch == '`' || ch == '[' || ch == ']' || ch == '|') {
                out.push_back('\\');
                out.push_back(ch);
            } else {
                out.push_back(ch);
            }
        }
        return out;
    }

    std::string VlmDecisionLabel(const std::string& decision) {
        if (decision == "yes" || decision == "confirmed")
            return "复核通过";
        if (decision == "no" || decision == "rejected")
            return "复核排除";
        if (decision == "uncertain")
            return "证据不足，转人工";
        if (decision == "failed")
            return "复核失败，保留告警";
        return "未复核";
    }

    std::string VlmSeverityLabel(const std::string& severity) {
        if (severity == "critical")
            return "严重";
        if (severity == "high")
            return "高";
        if (severity == "low")
            return "低";
        return "中";
    }

    bool IsPublicImageUrl(const std::string& value) {
        return value.rfind("http://", 0) == 0 || value.rfind("https://", 0) == 0;
    }

    std::string PublicBaseUrl() {
        if (const char* raw = std::getenv("COSMO_PUBLIC_BASE_URL"); raw != nullptr && *raw != '\0') {
            std::string value(raw);
            while (!value.empty() && value.back() == '/') {
                value.pop_back();
            }
            return value;
        }

        auto& registry = ServiceRegistry::Instance();
        if (registry.Has<INetworkConfig>()) {
            const auto host_ip = registry.Get<INetworkConfig>().GetHostIpAddress();
            if (!host_ip.empty()) {
                return "http://" + host_ip + ":10001";
            }
        }
        // Interface enumeration can miss hosts whose default route is managed
        // outside the platform layer (bridged VM, policy routing, container
        // with host networking). Resolve the source address towards the
        // default route before giving up, otherwise alarm notifications lose
        // their picture link entirely.
        const auto routed_ip = platform::AddressForPeer("8.8.8.8");
        if (!routed_ip.empty()) {
            return "http://" + routed_ip + ":10001";
        }
        return {};
    }

    std::string EventImageUrl(const cosmo::CMsgOnEventsReq& event, const std::string& value) {
        if (IsPublicImageUrl(value)) {
            return value;
        }
        if (value.empty() || event.itimestamp <= 0) {
            return {};
        }
        const std::string base = PublicBaseUrl();
        if (base.empty()) {
            LOG_WARN("Alarm {} has a picture but no public base URL; set COSMO_PUBLIC_BASE_URL to "
                     "include images in notifications",
                     event.messageId);
            return {};
        }
        const std::string filename = std::filesystem::path(value).filename().string();
        if (filename.empty()) {
            return {};
        }
        std::string web_path =
            (std::filesystem::path(cosmo::path::GetEventWebPath(event.itimestamp)) / filename).string();
        if (web_path.empty()) {
            return {};
        }
        if (web_path.front() != '/') {
            web_path.insert(web_path.begin(), '/');
        }
        return base + web_path;
    }

    int NotificationLevel(const cosmo::CMsgOnEventsReq& event) {
        int level = 1;
        auto apply = [&level](const std::vector<cosmo::VlmResult>& results) {
            for (const auto& result : results) {
                if (result.severity == "critical" || result.severity == "high") {
                    level = 3;
                    return;
                }
                if (result.severity == "medium") {
                    level = std::max(level, 2);
                }
            }
        };
        apply(event.property.vlmResults);
        return level;
    }

    std::string UrlEncodeComponent(const std::string& value) {
        static constexpr char kHex[] = "0123456789ABCDEF";
        std::string encoded;
        encoded.reserve(value.size() * 3);
        for (unsigned char ch : value) {
            if (std::isalnum(ch) || ch == '-' || ch == '_' || ch == '.' || ch == '~') {
                encoded.push_back(static_cast<char>(ch));
            } else {
                encoded.push_back('%');
                encoded.push_back(kHex[ch >> 4]);
                encoded.push_back(kHex[ch & 0x0F]);
            }
        }
        return encoded;
    }

    std::string SignedDingtalkUrl(const std::string& url, const std::string& secret) {
        if (secret.empty()) {
            return url;
        }
        const std::string timestamp = std::to_string(cosmo::util::GetMilliseconds());
        const std::string sign =
            cosmo::util::HmacSha256Base64(timestamp + "\n" + secret, secret);
        return url + (url.find('?') == std::string::npos ? "?" : "&") + "timestamp=" + timestamp +
               "&sign=" + UrlEncodeComponent(sign);
    }

    bool CheckRobotResponse(const std::string& body, const std::string& channel_name,
                            std::string& error) {
        auto response = nlohmann::json::parse(body, nullptr, false);
        if (response.is_discarded()) {
            error = channel_name + " returned a non-JSON response";
            return false;
        }
        if (!response.contains("errcode")) {
            return true;
        }
        if (!response["errcode"].is_number_integer()) {
            error = channel_name + " returned an invalid errcode";
            return false;
        }
        const int code = response["errcode"].get<int>();
        if (code == 0) {
            return true;
        }
        error = channel_name + " errcode=" + std::to_string(code);
        if (response.contains("errmsg") && response["errmsg"].is_string()) {
            error += " " + response["errmsg"].get<std::string>();
        }
        return false;
    }

    std::string BuildMarkdownText(const cosmo::CMsgOnEventsReq& event) {
        const std::string channel   = event.channelName.empty() ? event.videoChannelId : event.channelName;
        const std::string algorithm = event.algorithmName.empty() ? event.algorithmCode : event.algorithmName;

        std::string when;
        if (event.itimestamp > 0) {
            auto date_time = cosmo::util::DateTime(event.itimestamp / 1000);
            when           = date_time.Date().ToYMD() + " " + date_time.Time().ToHMS();
        }

        std::ostringstream text;
        text << "### 告警通知\n\n";
        text << "- **业务算法**：" << MarkdownSafe(algorithm) << "\n";
        text << "- **监控通道**：" << MarkdownSafe(channel.empty() ? "未知通道" : channel) << "\n";
        if (!event.areaName.empty()) {
            text << "- **告警区域**：" << MarkdownSafe(event.areaName) << "\n";
        }
        if (!when.empty()) {
            text << "- **告警时间**：" << when << "\n";
        }
        if (!event.devId.empty()) {
            text << "- **设备编号**：" << MarkdownSafe(event.devId) << "\n";
        }
        if (!event.targets.empty()) {
            text << "- **检测目标**：";
            for (size_t i = 0; i < event.targets.size(); ++i) {
                if (i > 0) {
                    text << "、";
                }
                const auto& target = event.targets[i];
                text << MarkdownSafe(target.label.empty() ? "目标" : target.label);
                if (target.confidence > 0.0F) {
                    text << "(" << static_cast<int>(target.confidence * 100.0F + 0.5F) << "%)";
                }
            }
            text << "\n";
        }
        if (!event.messageId.empty()) {
            text << "- **事件编号**：" << MarkdownSafe(event.messageId) << "\n";
        }
        if (!event.property.vlmResults.empty()) {
            const auto& review = event.property.vlmResults.front();
            const std::string decision =
                review.status.empty() ? review.decision : review.status;
            text << "- **云端复核**：" << VlmDecisionLabel(decision);
            if (review.confidence > 0.0F) {
                text << "（" << static_cast<int>(review.confidence * 100.0F + 0.5F) << "%）";
            }
            text << "\n";
            if (!review.category.empty() || !review.severity.empty()) {
                text << "- **复核分类**：";
                if (!review.category.empty()) {
                    text << MarkdownSafe(review.category);
                }
                if (!review.severity.empty()) {
                    if (!review.category.empty()) {
                        text << " / ";
                    }
                    text << VlmSeverityLabel(review.severity);
                }
                text << "\n";
            }
            if (!review.description.empty()) {
                text << "- **复核说明**：" << MarkdownSafe(review.description) << "\n";
            }
            if (!review.suggestions.empty()) {
                text << "- **处置建议**：";
                for (size_t i = 0; i < review.suggestions.size(); ++i) {
                    if (i > 0) {
                        text << "；";
                    }
                    text << MarkdownSafe(review.suggestions[i]);
                }
                text << "\n";
            }
        }
        const std::string image = EventImageUrl(event, event.detectedPicture);
        const std::string full  = EventImageUrl(event, event.fullPicture);
        if (!image.empty() || !full.empty()) {
            text << "\n![" << MarkdownSafe(algorithm) << "](" << (image.empty() ? full : image)
                 << ")\n";
        } else {
            text << "\n> 现场图片与告警录像请在平台「事件中心」查看。\n";
        }

        return text.str();
    }

    nlohmann::json BuildDingtalkPayload(const cosmo::CMsgOnEventsReq& event) {
        const std::string channel   = event.channelName.empty() ? event.videoChannelId : event.channelName;
        const std::string algorithm = event.algorithmName.empty() ? event.algorithmCode : event.algorithmName;
        nlohmann::json payload;
        payload["msgtype"]           = "markdown";
        payload["markdown"]["title"] = "【告警】" +
                                       (algorithm.empty() ? std::string("检测事件") : algorithm) +
                                       (channel.empty() ? std::string() : " - " + channel);
        payload["markdown"]["text"] = BuildMarkdownText(event);
        return payload;
    }

    nlohmann::json BuildWecomPayload(const cosmo::CMsgOnEventsReq& event) {
        nlohmann::json payload;
        payload["msgtype"]             = "markdown";
        payload["markdown"]["content"] = BuildMarkdownText(event);
        return payload;
    }
}  // namespace

AlarmPushServiceImpl::AlarmPushServiceImpl() : event_post_que_("HTTP EVENT POST QUE", 100) {
    auto cfg_path = (std::filesystem::path(cosmo::path::GetCfgPath()) / conf_file_name_).string();
    AlarmPushParam loaded;
    if (!cosmo::util::LoadStructFromJsonFile(cfg_path, loaded)) {
        LOG_WARN("Failed to load alarm push config from {}", cfg_path);
    } else if ((loaded.is_open && loaded.url.empty()) ||
               (!loaded.url.empty() && !cosmo::util::IsValidHttpUrl(loaded.url))) {
        LOG_WARN("Reject invalid alarm push config from {}", cfg_path);
    } else {
        config_ = std::move(loaded);
    }
}

AlarmPushServiceImpl::~AlarmPushServiceImpl() {
    AlarmPushServiceImpl::Stop();
}

void AlarmPushServiceImpl::Init() {
    std::lock_guard<std::mutex> lifecycle_lock(lifecycle_mtx_);
    if (stop_requested_ || timer_) {
        return;
    }
    if (ServiceRegistry::Instance().Get<IConfigReadService>().IsNetworkModel()) {
        return;
    }

    timer_ = std::make_unique<cosmo::PeriodicTimer>("HTTP OFFLINE PUSH");
    timer_->Start();
    offline_push_task_id_ = timer_->Schedule([this]() { OfflinePush(); }, kOfflinePushIntervalMs);

    event_post_que_.SetProcessor([this](cosmo::CMsgOnEventsReq&& data) { OnEvents(std::move(data)); });
    event_post_que_.SetChecker([this](const cosmo::CMsgOnEventsReq& data, const std::string& key) {
        return (key == data.messageId);
    });

    ServiceRegistry::Instance().Get<IEventNotifier>().SetEventPostQue(event_post_que_);
}

void AlarmPushServiceImpl::Stop() {
    std::unique_lock<std::mutex> lifecycle_lock(lifecycle_mtx_);
    if (stop_requested_) {
        return;
    }
    stop_requested_ = true;

    if (timer_) {
        timer_->Cancel(offline_push_task_id_);
        offline_push_task_id_ = cosmo::kInvalidTaskId;
        timer_->Destroy();
        timer_.reset();
    }

    auto& registry = ServiceRegistry::Instance();
    try {
        if (registry.Has<IEventNotifier>()) {
            registry.Get<IEventNotifier>().ClearEventPostQue(event_post_que_);
        }
    } catch (const std::exception& ex) {
        LOG_WARN("Failed to clear alarm event queue binding during shutdown: {}", ex.what());
    }

    // AsyncQueue::Stop() rejects new input and waits for a currently running
    // processor to release its callback lock; Thread::stop() then joins it.
    event_post_que_.Stop();
    event_post_que_.stop();
}

bool AlarmPushServiceImpl::IsEnabled() {
    return GetInfo().is_open;
}

std::string AlarmPushServiceImpl::GetUrl() {
    return GetInfo().url;
}

cosmo::util::ErrorEnum AlarmPushServiceImpl::SetPush(bool enable, const std::string& url) {
    if ((enable || !url.empty()) && !cosmo::util::IsValidHttpUrl(url)) {
        return cosmo::util::ErrorEnum::InvalidParam;
    }
    AlarmPushParam info;
    info.is_open = enable;
    info.url     = url;

    std::lock_guard<std::shared_mutex> lock(mtx_);
    if ((info.is_open != config_.is_open) || (info.url != config_.url)) {
        if (!SaveCfg(info)) {
            return cosmo::util::ErrorEnum::SysErr;
        }
        config_ = std::move(info);
    }
    return cosmo::util::ErrorEnum::Success;
}

bool AlarmPushServiceImpl::SaveCfg(const AlarmPushParam& config) {
    auto path = (std::filesystem::path(cosmo::path::GetCfgPath()) / conf_file_name_).string();
    if (!cosmo::util::SaveStructToJsonFile(path, config)) {
        LOG_WARN("Failed to save alarm push config to {}", path);
        return false;
    }
    return true;
}

bool AlarmPushServiceImpl::OfflinePushData(AlarmEventRecord& data) {
    if (event_post_que_.KeyInQueue(data.id)) {
        cosmo::AsyncQueueInfo status;
        event_post_que_.Status(status);
        LOG_INFO("Push {} But It Already In Queue {}, Len:{} Size:{}", data.id, status.name, status.queLength,
                 status.queSize);
        return true;
    }

    cosmo::CMsgOnEventsReq unit;
    unit.messageId      = data.id;
    unit.videoChannelId = data.cameraId;
    unit.timestamp      = std::to_string(data.timestamp);
    unit.itimestamp     = data.timestamp;
    unit.algorithmId    = data.algorithm_code;
    unit.algorithmCode  = data.algorithm_code;
    unit.algorithmName =
        ServiceRegistry::Instance().Get<IAlgorithmQuery>().GetAlgorithmName(unit.algorithmCode);
    unit.areaId   = data.areaId;
    unit.areaName = data.areaName;
    unit.category = data.category;
    unit.recordId = data.trackId;
    if (!data.property.empty()) {
        if (cosmo::util::DecodeJson(data.property, unit.property)) {
            unit.bHaveProperty = true;
        }
    }
    if (!data.targets.empty() && !cosmo::util::DecodeJson(data.targets, unit.targets)) {
        LOG_WARN("Failed to decode targets for event {}", data.id);
    }
    std::vector<std::string> files;
    if (!cosmo::util::DecodeJson(data.extraFiles, files)) {
        LOG_WARN("Failed to decode extraFiles for event {}", data.id);
    }
    std::string local_file_path     = cosmo::path::GetEventPath(data.timestamp);
    std::string local_file_path_pre = (std::filesystem::path(local_file_path) / data.id).string();
    for (auto& file : files) {
        if (std::string::npos != file.find("full.")) {
            unit.fullPicture = local_file_path_pre + file;
        }
        if (std::string::npos != file.find("detect.")) {
            unit.detectedPicture = local_file_path_pre + file;
        }
        if (std::string::npos != file.find("orig.")) {
            unit.orignalPicture = local_file_path_pre + file;
        }
    }
    if (static_cast<int>(cosmo::EventRecordFlag::EventRecordVideoFlagHave) == data.videoFlag) {
        auto video_path = local_file_path_pre + "_video.mp4";
        if (cosmo::util::FileExist(video_path)) {
            unit.video           = local_file_path_pre + "_video.mp4";
            unit.videostructured = local_file_path_pre + ".json";
        }
    }
    unit.isRetryMessage = true;
    auto date_time      = cosmo::util::DateTime(unit.itimestamp / 1000);
    LOG_INFO("Retry Event [{}] Time:{} {} ", unit.messageId, date_time.Date().ToYMD(),
             date_time.Time().ToHMS());
    return OnEvents(std::move(unit));
}

void AlarmPushServiceImpl::OfflinePush() {
    AlarmPushParam param = GetInfo();
    const auto channels  = NotificationInboxStore::Instance().ListChannels();
    const bool has_channel =
        std::any_of(channels.begin(), channels.end(), [](const auto& channel) { return channel.enabled; });
    if (!param.is_open && !has_channel) {
        return;
    }

    AlarmQueryCondition condition;
    auto now                    = cosmo::util::GetMilliseconds();
    condition.timeBegin         = now - kRetryWindowMs;
    condition.timeEnd           = now - kMinEventAgeMs;
    condition.pageNum           = 1;
    condition.pageSize          = 10;  // small batch to reduce peak memory
    condition.bExportTotalCount = false;
    condition.reportStatus      = 0;  // not yet reported
    auto rest = ServiceRegistry::Instance().Get<IAlarmRecordService>().QueryAlarmRecords(condition, 1);

    int fail_count = 0;
    for (auto& unit : rest.behaviorList) {
        // Skip remaining records after 3 consecutive failures (target server may be unreachable)
        if (fail_count >= 3) {
            LOG_WARN("OfflinePush: {} consecutive failures, skipping remaining records", fail_count);
            break;
        }
        if (!OfflinePushData(unit)) {
            fail_count++;
        } else {
            fail_count = 0;
        }
    }
}

AlarmPushParam AlarmPushServiceImpl::GetInfo() {
    std::shared_lock<std::shared_mutex> lock(mtx_);
    return config_;
}

void AlarmPushServiceImpl::AppendHeader(cosmo::network::http::HttpRequest& hrt) {
    hrt.SetContentType("application/json");
    std::string request_id("AIBOX_AAE_");
    request_id += cosmo::util::GenerateUUID();
    hrt.AppendHeader("RequestId", request_id);
}

template <typename IN, typename OUT>
bool AlarmPushServiceImpl::Submit(std::string url, IN& rgtIn, OUT& rgtOut, int timeout_sec) {
    cosmo::network::http::HttpStringHandler http_handler{};
    cosmo::network::http::HttpRequest http_req(url, &http_handler);

    AppendHeader(http_req);
    std::string json_result{};
    if (!cosmo::util::EncodeJson(rgtIn, json_result)) {
        LOG_ERRO("{}", "Alarm HTTP request EncodeJson failed");
        return false;
    }

    LOG_DEBUG("Alarm HTTP request_bytes:{}", json_result.size());
    http_req.SetData(json_result);
    http_req.SetTimeout(timeout_sec);

    auto ret = http_req.Submit(cosmo::network::http::HttpRequestMethod::kPost);
    if (200 != ret) {
        LOG_ERRO("Alarm HTTP submit failed, status:{} response_bytes:{}", ret, http_handler.GetData().size());
        return false;
    }
    LOG_DEBUG("Alarm HTTP completed, status:{} response_bytes:{}", ret, http_handler.GetData().size());

    if (!cosmo::util::DecodeJson(http_handler.GetData(), rgtOut)) {
        LOG_ERRO("Alarm HTTP response DecodeJson failed, response_bytes:{}", http_handler.GetData().size());
        return false;
    }
    return true;
}

bool AlarmPushServiceImpl::SubmitRaw(std::string url, const nlohmann::json& payload,
                                     std::string& body, std::string& error, int timeout_sec) {
    cosmo::network::http::HttpStringHandler http_handler{};
    cosmo::network::http::HttpRequest http_req(url, &http_handler);

    AppendHeader(http_req);
    http_req.SetData(payload.dump());
    http_req.SetTimeout(timeout_sec);

    const auto status = http_req.Submit(cosmo::network::http::HttpRequestMethod::kPost);
    if (200 != status) {
        error = "HTTP status " + std::to_string(status);
        LOG_ERRO("Notification submit failed, status:{} response_bytes:{}", status,
                 http_handler.GetData().size());
        return false;
    }
    body = http_handler.GetData();
    return true;
}

std::string AlarmPushServiceImpl::ReadFileBase64(std::string file_name, size_t file_min_size,
                                                 size_t file_max_size) {
    if (file_name.empty()) {
        return "";
    }

    auto content = cosmo::util::ReadFile(file_name);
    if (content.size() < file_min_size) {
        return "";
    }

    if (content.size() > file_max_size) {
        LOG_WARN("File {} Size Is Large", file_name);
        return "";
    }
    return cosmo::util::EncBase64(content);
}

bool AlarmPushServiceImpl::SendChannel(const NotificationChannel& channel, cosmo::CMsgOnEventsReq req_event,
                                       std::string& error) {
    error.clear();
    if (channel.url.empty() || !cosmo::util::IsValidHttpUrl(channel.url)) {
        error = "无效的通知地址";
        return false;
    }

    cosmo::CMsgOnEventsRsp rsp;
    if (channel.type == "dingtalk" || IsDingtalkRobot(channel.url)) {
        auto payload = BuildDingtalkPayload(req_event);
        std::string body;
        std::string submit_error;
        if (!SubmitRaw(SignedDingtalkUrl(channel.url, channel.secret), payload, body, submit_error)) {
            error = "钉钉机器人投递失败: " + submit_error;
            return false;
        }
        if (!CheckRobotResponse(body, "钉钉机器人", error)) {
            return false;
        }
        return true;
    }
    if (channel.type == "wecom") {
        auto payload = BuildWecomPayload(req_event);
        std::string body;
        std::string submit_error;
        if (!SubmitRaw(channel.url, payload, body, submit_error)) {
            error = "企业微信机器人投递失败: " + submit_error;
            return false;
        }
        if (!CheckRobotResponse(body, "企业微信机器人", error)) {
            return false;
        }
        return true;
    }

    req_event.orignalPicture                = ReadFileBase64(req_event.orignalPicture);
    req_event.fullPicture                   = ReadFileBase64(req_event.fullPicture);
    req_event.detectedPicture               = ReadFileBase64(req_event.detectedPicture);
    req_event.property.face.image           = ReadFileBase64(req_event.property.face.image);
    req_event.property.recognition.LibImage = ReadFileBase64(req_event.property.recognition.LibImage);
    if (!Submit(channel.url, req_event, rsp)) {
        error = "HTTP 接口投递失败";
        return false;
    }
    return true;
}

bool AlarmPushServiceImpl::OnEvents(cosmo::CMsgOnEventsReq&& reqEvent) {
    AlarmPushParam param = GetInfo();
    reqEvent.devId       = ServiceRegistry::Instance().Get<IAppInfoService>().DevId();
    LOG_DEBUG("Alarm push {} pictures: detected='{}' full='{}' orig='{}' ts={}", reqEvent.messageId,
              reqEvent.detectedPicture, reqEvent.fullPicture, reqEvent.orignalPicture, reqEvent.itimestamp);

    const int event_level = NotificationLevel(reqEvent);
    std::vector<NotificationChannel> channels =
        NotificationInboxStore::Instance().SelectChannels(reqEvent.taskId, reqEvent.category, event_level);
    if (param.is_open && !param.url.empty()) {
        NotificationChannel legacy;
        legacy.id              = "legacy-http";
        legacy.name            = "HTTP 接口推送";
        legacy.type            = "webhook";
        legacy.url             = param.url;
        legacy.enabled         = true;
        legacy.minLevel        = 1;
        legacy.cooldownSeconds = 0;
        channels.push_back(std::move(legacy));
    }
    if (channels.empty()) {
        return false;
    }

    std::size_t delivered         = 0;
    std::size_t skipped_cooldown  = 0;
    std::size_t skipped_delivered = 0;
    std::size_t failed             = 0;
    const auto now                 = cosmo::util::GetMilliseconds();
    for (const auto& channel : channels) {
        if (NotificationInboxStore::Instance().HasSuccessfulDelivery(reqEvent.messageId, channel.id)) {
            LOG_INFO("Msg:{} channel:{} already delivered, skipped", reqEvent.messageId, channel.id);
            ++skipped_delivered;
            continue;
        }
        if (channel.cooldownSeconds > 0) {
            std::lock_guard<std::mutex> lock(cooldown_mtx_);
            const auto found = last_delivery_ms_.find(channel.id);
            if (found != last_delivery_ms_.end() &&
                now - found->second < static_cast<int64_t>(channel.cooldownSeconds) * 1000) {
                LOG_INFO("Msg:{} channel:{} within cooldown, skipped", reqEvent.messageId, channel.id);
                NotificationDelivery delivery;
                delivery.eventId     = reqEvent.messageId;
                delivery.channelId   = channel.id;
                delivery.channelName = channel.name;
                delivery.status      = "skipped";
                delivery.createdAt   = now;
                delivery.lastError   = "cooldown";
                NotificationInboxStore::Instance().RecordDelivery(delivery);
                ++skipped_cooldown;
                continue;
            }
        }

        NotificationDelivery delivery;
        delivery.eventId     = reqEvent.messageId;
        delivery.channelId   = channel.id;
        delivery.channelName = channel.name;
        delivery.status      = "pending";
        delivery.createdAt   = now;
        NotificationInboxStore::Instance().RecordDelivery(delivery);

        std::string error;
        const bool success = SendChannel(channel, reqEvent, error);
        delivery.status    = success ? "success" : "failed";
        delivery.attempts  = reqEvent.isRetryMessage ? 2 : 1;
        delivery.lastError = success ? "" : error;
        NotificationInboxStore::Instance().RecordDelivery(delivery);
        if (success) {
            LOG_INFO("Msg:{} channel:{} push OK", reqEvent.messageId, channel.id);
            ++delivered;
            if (channel.cooldownSeconds > 0) {
                std::lock_guard<std::mutex> lock(cooldown_mtx_);
                last_delivery_ms_[channel.id] = now;
            }
        } else {
            LOG_WARN("Msg:{} channel:{} push failed: {}", reqEvent.messageId, channel.id, error);
            ++failed;
        }
    }

    if (failed == 0 && (delivered > 0 || (skipped_delivered > 0 && skipped_cooldown == 0))) {
        ServiceRegistry::Instance().Get<IAlarmRecordService>().UpdateAlarmReportStatus(reqEvent.messageId,
                                                                                       true);
    }
    LOG_INFO("Msg:{} level:{} delivered:{} skipped(cooldown):{} skipped(delivered):{} failed:{}",
             reqEvent.messageId, event_level, delivered, skipped_cooldown, skipped_delivered, failed);
    return failed == 0;
}

}  // namespace cosmo::service

#include <nlohmann/json.hpp>

#include "util/LimitedTypeJson.h"

// Auto-generated JSON serialization
namespace cosmo::service {
void from_json(const nlohmann::json& j, AlarmPushParam& v) {
    if (j.contains("bOpen") && !j["bOpen"].is_null())
        j.at("bOpen").get_to(v.is_open);
    if (j.contains("url") && !j["url"].is_null())
        j.at("url").get_to(v.url);
}

void to_json(nlohmann::json& j, const AlarmPushParam& v) {
    j["bOpen"] = v.is_open;
    j["url"]   = v.url;
}

}  // namespace cosmo::service
