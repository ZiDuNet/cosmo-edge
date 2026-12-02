// MessageEventHandler — Message Event Handler implementation.

#include "api/MessageEventHandler.h"

#include <algorithm>
#include <chrono>
#include <fstream>
#include <map>
#include <set>
#include <unordered_set>

#include "service/ai/IVisualDecisionService.h"
#include "service/ai/IVisualQuestionService.h"
#include "service/algorithm/IAlgorithmQuery.h"
#include "service/detail/ServiceRegistry.h"
#include "service/event/AlarmExport.h"
#include "service/event/IAlarmRecordService.h"
#include "service/event/LayaReviewStore.h"
#include "service/event/NotificationInboxStore.h"
#include "service/network/INetworkConfig.h"
#include "util/DateTimeFormat.h"
#include "util/ErrorCode.h"
#include "util/HttpUrlUtil.h"
#include "util/PathUtil.h"
#include "util/TimeUtil.h"
#include "util/UuidUtil.h"

namespace cosmo {

// ── Constructor ─────────────────────────────────────────────────────

MessageEventHandler::MessageEventHandler(service::IAlarmRecordService& alarm_service,
                                         service::IAlgorithmQuery& algorithm_query,
                                         service::INetworkConfig& network_config)
    : alarm_service_(alarm_service), algorithm_query_(algorithm_query), network_config_(network_config) {}

// ── Event Page Query ────────────────────────────────────────────────

Event::MsgPageSend MessageEventHandler::Handle(Event::MsgPageRecv&& data,
                                               std::error_condition& /*errc*/) const {
    Event::MsgPageSend retData{};
    retData.resData.rows = alarm_service_.QueryEvents(data, retData.resData.total);
    for (auto& event : retData.resData.rows) {
        event.algorithmName = algorithm_query_.GetAlgorithmName(event.algorithmCode);
    }
    return retData;
}

Event::MsgDeleteSend MessageEventHandler::Handle(Event::MsgDeleteRecv&& data,
                                                 std::error_condition& errc) const {
    Event::MsgDeleteSend response;
    if (data.ids.empty() || data.ids.size() > 100) {
        errc = util::ErrorEnum::InvalidParam;
        return response;
    }
    std::vector<std::string> ids;
    std::unordered_set<std::string> unique;
    for (const auto& id : data.ids) {
        if (!path::IsSafePathComponent(id)) {
            errc = util::ErrorEnum::InvalidParam;
            return response;
        }
        if (unique.insert(id).second)
            ids.push_back(id);
    }
    response.resData = alarm_service_.DeleteEvents(ids);
    return response;
}

Event::MsgSetReviewSend MessageEventHandler::Handle(Event::MsgSetReviewRecv&& data,
                                                    std::error_condition& errc) const {
    Event::MsgSetReviewSend response;
    if (data.eventId.empty() || data.eventId.size() > 128 || data.reviewStatus < 0 || data.reviewStatus > 3 ||
        data.reviewNote.size() > 500 || data.operatorName.size() > 64) {
        errc = util::ErrorEnum::InvalidParam;
        return response;
    }
    const std::string reviewer = data.operatorName.empty() ? "unknown" : data.operatorName;
    if (!alarm_service_.UpdateAlarmReview(data.eventId, data.reviewStatus, data.reviewNote, reviewer,
                                          response.resData)) {
        errc = util::ErrorEnum::NoSuchId;
    }
    return response;
}

Event::MsgLayaReviewPageSend MessageEventHandler::Handle(Event::MsgLayaReviewPageRecv&& data,
                                                         std::error_condition& errc) const {
    Event::MsgLayaReviewPageSend response;
    if (!data.format.empty() && data.format != "typed-v1") {
        errc = util::ErrorEnum::InvalidParam;
        return response;
    }
    try {
        if (data.format == "typed-v1") {
            auto& registry   = service::ServiceRegistry::Instance();
            auto& audit      = registry.Get<service::IVisualAuditService>();
            response.resData = audit.Page(data.eventId, data.requestId, data.pageNum, data.pageSize);
            response.resData["format"]              = "typed-v1";
            response.resData["audit_runtime"]       = audit.Status();
            response.resData["automatic_filtering"] = false;
            if (registry.Has<service::IVisualDecisionService>()) {
                response.resData["runtime"] = registry.Get<service::IVisualDecisionService>().Counters();
                response.resData["automatic_filtering"] =
                    response.resData["runtime"].value("automatic_filtering", false);
            }
            if (registry.Has<service::IVisualQuestionService>())
                response.resData["question_runtime"] =
                    registry.Get<service::IVisualQuestionService>().Counters();
            return response;
        }
        response.resData = LayaReviewStore::Instance().Page(data.eventId, data.pageNum, data.pageSize);
        response.resData["runtime"] = {{"state", "unavailable"}, {"automatic_filtering", false}};
        try {
            std::ifstream input("/run/cosmo-laya/status.json");
            nlohmann::json runtime;
            input >> runtime;
            const double now =
                std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
            const double age = now - runtime.at("updated_at").get<double>();
            if (age >= 0 && age < 3)
                response.resData["runtime"] = runtime;
        } catch (...) {
        }
    } catch (...) {
        errc = util::ErrorEnum::FileOpenFailed;
    }
    return response;
}

// ── Export Alarm ────────────────────────────────────────────────────

Event::MsgExportAlarmSend MessageEventHandler::Handle(Event::MsgExportAlarmRecv&& data,
                                                      std::error_condition& errc) const {
    // Determine export type from request category.
    ExportType export_type = ExportType::Behavior;
    if (!data.categorys.empty()) {
        export_type = CategoryToExportType(data.categorys[0]);
    }

    // Query all matching records (override pagination to export everything).
    int64_t total{0};
    data.pageNum  = 1;
    data.pageSize = 0;
    auto records  = alarm_service_.QueryEvents(data, total);

    // Delegate CSV generation to service layer.
    auto host_ip  = network_config_.GetHostIpAddress();
    auto file_url = ExportAlarmRecordsToCsv(records, export_type, host_ip, algorithm_query_, data.language);

    Event::MsgExportAlarmSend retData{};
    if (file_url.empty()) {
        errc = util::ErrorEnum::FileOpenFailed;
        return retData;
    }
    retData.resData.fileUrl = file_url;
    return retData;
}

// ── Passenger Flow Query — helpers ──────────────────────────────────

namespace {

    constexpr uint64_t HourToSecond(uint64_t value) {
        return value * 10000;
    }

    constexpr uint64_t HourToDaySecond(uint64_t value) {
        return value / 100 * 1000000;  // Clear hour portion
    }

    constexpr uint64_t HourToMonthSecond(uint64_t value) {
        return (value / 10000 * 100 + 1) * 1000000;  // Clear day portion
    }

    using TimePoint = Event::MsgQueryPassengerFlowNumberSend::TimePoint;

    void FillHourlyPoints(const std::vector<TimePoint>& src, uint64_t start_hour, uint64_t end_hour,
                          std::vector<TimePoint>& out) {
        size_t origin_idx = 0;
        auto hour_dt      = util::DateTimeFromYMDHMSInt(HourToSecond(start_hour));
        auto end_dt       = util::DateTimeFromYMDHMSInt(HourToSecond(end_hour));
        for (; hour_dt < end_dt; hour_dt = util::DateTime(hour_dt.ToTimeStamp() + 3600)) {
            TimePoint point{};
            if (origin_idx >= src.size()) {
                point.timeString = hour_dt.Time().ToHM();
            } else {
                auto origin_dt = util::DateTimeFromYMDHMSInt(HourToSecond(src[origin_idx].hour));
                if (hour_dt < origin_dt) {
                    point.timeString = hour_dt.Time().ToHM();
                } else {
                    point            = src[origin_idx++];
                    point.timeString = origin_dt.Time().ToHM();
                }
            }
            out.push_back(point);
        }
    }

    void FillDailyPoints(const std::vector<TimePoint>& src, uint64_t start_hour, uint64_t end_hour,
                         std::vector<TimePoint>& out) {
        size_t origin_idx = 0;
        auto day_dt       = util::DateTimeFromYMDHMSInt(HourToDaySecond(start_hour));
        auto end_dt       = util::DateTimeFromYMDHMSInt(HourToDaySecond(end_hour));
        for (; day_dt < end_dt; day_dt = util::DateTime(util::AddDay(day_dt.Date(), 1))) {
            TimePoint point{};
            if (origin_idx >= src.size()) {
                point.timeString = day_dt.Date().ToYMDZH();
            } else {
                auto origin_dt = util::DateTimeFromYMDHMSInt(HourToDaySecond(src[origin_idx].hour));
                if (day_dt < origin_dt) {
                    point.timeString = day_dt.Date().ToYMDZH();
                } else {
                    point            = src[origin_idx++];
                    point.timeString = origin_dt.Date().ToYMDZH();
                }
            }
            out.push_back(point);
        }
    }

    void FillWeeklyPoints(const std::vector<TimePoint>& src, uint64_t start_hour, uint64_t end_hour,
                          std::vector<TimePoint>& out) {
        size_t origin_idx = 0;
        auto day_dt       = util::DateTimeFromYMDHMSInt(HourToDaySecond(start_hour));
        auto end_dt       = util::DateTimeFromYMDHMSInt(HourToDaySecond(end_hour));

        int enter_number{0};
        int leave_number{0};

        for (; day_dt < end_dt; day_dt = util::DateTime(util::AddDay(day_dt.Date(), 1))) {
            if (origin_idx < src.size()) {
                auto origin_dt = util::DateTimeFromYMDHMSInt(HourToDaySecond(src[origin_idx].hour));
                if (!(day_dt < origin_dt)) {
                    const auto& point = src[origin_idx++];
                    enter_number += point.enterNumber;
                    leave_number += point.leaveNumber;
                }
            }

            if (day_dt.Date().WeekDay() == 0) {  // Sunday is the last day of the week
                TimePoint point{};
                point.enterNumber = enter_number;
                point.leaveNumber = leave_number;
                enter_number      = 0;
                leave_number      = 0;
                point.timeString  = util::GetYearWeek(day_dt.Date());
                out.push_back(point);
            }
        }
    }

    void FillMonthlyPoints(const std::vector<TimePoint>& src, uint64_t start_hour, uint64_t end_hour,
                           std::vector<TimePoint>& out) {
        size_t origin_idx = 0;
        auto mon_dt       = util::DateTimeFromYMDHMSInt(HourToMonthSecond(start_hour));
        auto end_dt       = util::DateTimeFromYMDHMSInt(HourToMonthSecond(end_hour));
        for (; mon_dt < end_dt; mon_dt = util::DateTime(util::AddMonth(mon_dt.Date(), 1))) {
            TimePoint point{};
            if (origin_idx >= src.size()) {
                point.timeString = mon_dt.Date().ToYMZH();
            } else {
                auto origin_dt = util::DateTimeFromYMDHMSInt(HourToMonthSecond(src[origin_idx].hour));
                if (mon_dt < origin_dt) {
                    point.timeString = mon_dt.Date().ToYMZH();
                } else {
                    point            = src[origin_idx++];
                    point.timeString = origin_dt.Date().ToYMZH();
                }
            }
            out.push_back(point);
        }
    }

}  // namespace

// ── Passenger Flow Query ────────────────────────────────────────────

Event::MsgQueryPassengerFlowNumberSend MessageEventHandler::Handle(
    Event::MsgQueryPassengerFlowNumberRecv&& data, std::error_condition& /*errc*/) const {
    Event::MsgQueryPassengerFlowNumberSend retData{};

    service::FlowQueryCondition condition;
    condition.cameraId       = data.channelId;
    condition.algorithm_code = data.algorithmCode;
    condition.type           = static_cast<service::FlowTimeGranularity>(data.type);
    condition.startHour      = util::DateTime(data.startTime).ToYMDHMSInt() / 10000;
    condition.endHour        = util::DateTime(data.endTime).ToYMDHMSInt() / 10000;
    condition.reported       = data.reported;
    data.startHour           = condition.startHour;
    data.endHour             = condition.endHour;

    auto sql_data = alarm_service_.QueryPassengerFlow(condition);

    // Convert service-layer DTOs to API response DTOs.
    std::vector<TimePoint> number_list;
    number_list.reserve(sql_data.numberList.size());
    for (const auto& unit : sql_data.numberList) {
        TimePoint web_unit;
        web_unit.enterNumber = unit.enterNumber;
        web_unit.leaveNumber = unit.leaveNumber;
        web_unit.hour        = unit.hour;
        number_list.push_back(web_unit);
    }

    // Fill gaps with zero-value time points based on the requested granularity.
    switch (static_cast<int>(data.type)) {
        case 1:
            FillHourlyPoints(number_list, data.startHour, data.endHour, retData.resData.numberList);
            break;
        case 2:
            FillDailyPoints(number_list, data.startHour, data.endHour, retData.resData.numberList);
            break;
        case 3:
            FillWeeklyPoints(number_list, data.startHour, data.endHour, retData.resData.numberList);
            break;
        case 4:
            FillMonthlyPoints(number_list, data.startHour, data.endHour, retData.resData.numberList);
            break;
        default:
            break;
    }

    retData.resData.totalCount = retData.resData.numberList.size();
    return retData;
}

namespace {
    nlohmann::json NotificationJson(const service::NotificationItem& item) {
        return {{"id", item.id},
                {"eventKey", item.id},
                {"type", item.type},
                {"level", item.level},
                {"title", item.title},
                {"body", item.body},
                {"taskId", item.taskId},
                {"channelId", item.channelId},
                {"channelName", item.channelName},
                {"algorithmCode", item.algorithmCode},
                {"areaName", item.areaName},
                {"detectedPicture", item.detectedPicture},
                {"fullPicture", item.fullPicture},
                {"video", item.video},
                {"timestamp", item.timestamp},
                {"read", item.readAt > 0},
                {"readAt", item.readAt}};
    }

    nlohmann::json ChannelJson(const service::NotificationChannel& channel) {
        return {{"id", channel.id},
                {"name", channel.name},
                {"type", channel.type},
                {"url", channel.url},
                {"secret", ""},
                {"hasSecret", !channel.secret.empty()},
                {"enabled", channel.enabled},
                {"categories", channel.categories},
                {"minLevel", channel.minLevel},
                {"cooldownSeconds", channel.cooldownSeconds},
                {"createdAt", channel.createdAt},
                {"updatedAt", channel.updatedAt}};
    }

    nlohmann::json PolicyJson(const service::NotificationPolicy& policy) {
        return {{"taskId", policy.taskId},
                {"enabled", policy.enabled},
                {"channelIds", policy.channelIds},
                {"minLevel", policy.minLevel},
                {"cooldownSeconds", policy.cooldownSeconds},
                {"updatedAt", policy.updatedAt}};
    }

    nlohmann::json DeliveryJson(const service::NotificationDelivery& delivery) {
        return {{"id", delivery.id},
                {"eventId", delivery.eventId},
                {"channelId", delivery.channelId},
                {"channelName", delivery.channelName},
                {"status", delivery.status},
                {"attempts", delivery.attempts},
                {"lastError", delivery.lastError},
                {"createdAt", delivery.createdAt},
                {"updatedAt", delivery.updatedAt}};
    }
}  // namespace

Event::MsgNotificationPageSend MessageEventHandler::Handle(Event::MsgNotificationPageRecv&& data,
                                                           std::error_condition& errc) const {
    Event::MsgNotificationPageSend result;
    if (data.pageNum < 1 || data.pageNum > 100000 || data.pageSize < 1 || data.pageSize > 200) {
        errc = util::ErrorEnum::InvalidParam;
        return result;
    }
    auto page =
        service::NotificationInboxStore::Instance().Page(data.pageNum, data.pageSize, data.unreadOnly);
    nlohmann::json rows = nlohmann::json::array();
    for (const auto& item : page.rows) {
        rows.push_back(NotificationJson(item));
    }
    result.resData = {{"total", page.total}, {"unread", page.unread}, {"rows", std::move(rows)}};
    return result;
}

Event::MsgNotificationUnreadSend MessageEventHandler::Handle(Event::MsgNotificationUnreadRecv&& /*data*/,
                                                             std::error_condition& /*errc*/) const {
    Event::MsgNotificationUnreadSend result;
    result.resData = {{"count", service::NotificationInboxStore::Instance().UnreadCount()}};
    return result;
}

Event::MsgNotificationMarkReadSend MessageEventHandler::Handle(Event::MsgNotificationMarkReadRecv&& data,
                                                               std::error_condition& errc) const {
    Event::MsgNotificationMarkReadSend result;
    if (data.ids.empty() || data.ids.size() > 200) {
        errc = util::ErrorEnum::InvalidParam;
        return result;
    }
    std::set<std::string> ids;
    for (const auto& id : data.ids) {
        if (id.empty() || id.size() > 128) {
            errc = util::ErrorEnum::InvalidParam;
            return result;
        }
        ids.insert(id);
    }
    result.resData = {
        {"updated", service::NotificationInboxStore::Instance().MarkRead({ids.begin(), ids.end()})}};
    return result;
}

Event::MsgNotificationMarkAllReadSend MessageEventHandler::Handle(
    Event::MsgNotificationMarkAllReadRecv&& /*data*/, std::error_condition& /*errc*/) const {
    Event::MsgNotificationMarkAllReadSend result;
    result.resData = {{"updated", service::NotificationInboxStore::Instance().MarkAllRead()}};
    return result;
}

Event::MsgNotificationClearSend MessageEventHandler::Handle(Event::MsgNotificationClearRecv&& /*data*/,
                                                            std::error_condition& errc) const {
    Event::MsgNotificationClearSend result;
    if (!service::NotificationInboxStore::Instance().Clear()) {
        errc = util::ErrorEnum::SysErr;
        return result;
    }
    result.resData = {{"cleared", true}};
    return result;
}

Event::MsgNotificationChannelListSend MessageEventHandler::Handle(
    Event::MsgNotificationChannelListRecv&& /*data*/, std::error_condition& /*errc*/) const {
    Event::MsgNotificationChannelListSend result;
    nlohmann::json channels = nlohmann::json::array();
    for (const auto& channel : service::NotificationInboxStore::Instance().ListChannels()) {
        channels.push_back(ChannelJson(channel));
    }
    result.resData = {{"rows", std::move(channels)}};
    return result;
}

Event::MsgNotificationChannelSaveSend MessageEventHandler::Handle(
    Event::MsgNotificationChannelSaveRecv&& data, std::error_condition& errc) const {
    Event::MsgNotificationChannelSaveSend result;
    if (data.name.empty() || data.name.size() > 64 || data.url.empty() || data.url.size() > 1024 ||
        data.secret.size() > 1024 || data.categories.size() > 32 ||
        (data.type != "webhook" && data.type != "dingtalk" && data.type != "wecom") ||
        !util::IsValidHttpUrl(data.url)) {
        errc = util::ErrorEnum::InvalidParam;
        return result;
    }
    for (const auto& category : data.categories) {
        if (category.empty() || category.size() > 32) {
            errc = util::ErrorEnum::InvalidParam;
            return result;
        }
    }
    if ((!data.id.empty() && !path::IsSafePathComponent(data.id, 64))) {
        errc = util::ErrorEnum::InvalidParam;
        return result;
    }
    service::NotificationChannel channel;
    channel.id              = data.id.empty() ? util::GenerateUUID() : data.id;
    channel.name            = data.name;
    channel.type            = data.type;
    channel.url             = data.url;
    if (data.secret.empty() && !data.id.empty()) {
        for (const auto& existing : service::NotificationInboxStore::Instance().ListChannels()) {
            if (existing.id == data.id) {
                channel.secret = existing.secret;
                break;
            }
        }
    } else {
        channel.secret = data.secret;
    }
    channel.enabled         = data.enabled;
    channel.categories      = data.categories;
    channel.minLevel        = std::clamp(data.minLevel, 1, 3);
    channel.cooldownSeconds = std::clamp(data.cooldownSeconds, 0, 86400);
    if (!service::NotificationInboxStore::Instance().SaveChannel(channel)) {
        errc = util::ErrorEnum::SysErr;
        return result;
    }
    for (const auto& saved : service::NotificationInboxStore::Instance().ListChannels()) {
        if (saved.id == channel.id) {
            result.resData = ChannelJson(saved);
            return result;
        }
    }
    result.resData = ChannelJson(channel);
    return result;
}

Event::MsgNotificationChannelDeleteSend MessageEventHandler::Handle(
    Event::MsgNotificationChannelDeleteRecv&& data, std::error_condition& errc) const {
    Event::MsgNotificationChannelDeleteSend result;
    if (data.id.empty() || !path::IsSafePathComponent(data.id, 64)) {
        errc = util::ErrorEnum::InvalidParam;
        return result;
    }
    if (!service::NotificationInboxStore::Instance().DeleteChannel(data.id)) {
        errc = util::ErrorEnum::NoSuchId;
        return result;
    }
    result.resData = {{"deleted", true}, {"id", data.id}};
    return result;
}

Event::MsgNotificationPolicyListSend MessageEventHandler::Handle(
    Event::MsgNotificationPolicyListRecv&& /*data*/, std::error_condition& /*errc*/) const {
    Event::MsgNotificationPolicyListSend result;
    nlohmann::json policies = nlohmann::json::array();
    for (const auto& policy : service::NotificationInboxStore::Instance().ListPolicies()) {
        policies.push_back(PolicyJson(policy));
    }
    result.resData = {{"rows", std::move(policies)}};
    return result;
}

Event::MsgNotificationPolicySaveSend MessageEventHandler::Handle(Event::MsgNotificationPolicySaveRecv&& data,
                                                                 std::error_condition& errc) const {
    Event::MsgNotificationPolicySaveSend result;
    if (data.taskId.empty() || data.taskId.size() > 128 || data.channelIds.size() > 64) {
        errc = util::ErrorEnum::InvalidParam;
        return result;
    }
    for (const auto& id : data.channelIds) {
        if (id.empty() || !path::IsSafePathComponent(id, 64)) {
            errc = util::ErrorEnum::InvalidParam;
            return result;
        }
    }
    service::NotificationPolicy policy;
    policy.taskId          = data.taskId;
    policy.enabled         = data.enabled;
    policy.channelIds      = data.channelIds;
    policy.minLevel        = std::clamp(data.minLevel, 1, 3);
    policy.cooldownSeconds = std::clamp(data.cooldownSeconds, 0, 86400);
    if (!service::NotificationInboxStore::Instance().SavePolicy(policy)) {
        errc = util::ErrorEnum::SysErr;
        return result;
    }
    result.resData = PolicyJson(policy);
    return result;
}

Event::MsgNotificationPolicyDeleteSend MessageEventHandler::Handle(
    Event::MsgNotificationPolicyDeleteRecv&& data, std::error_condition& errc) const {
    Event::MsgNotificationPolicyDeleteSend result;
    if (data.taskId.empty() || data.taskId.size() > 128) {
        errc = util::ErrorEnum::InvalidParam;
        return result;
    }
    if (!service::NotificationInboxStore::Instance().DeletePolicy(data.taskId)) {
        errc = util::ErrorEnum::NoSuchId;
        return result;
    }
    result.resData = {{"deleted", true}, {"taskId", data.taskId}};
    return result;
}

Event::MsgNotificationDeliveryPageSend MessageEventHandler::Handle(
    Event::MsgNotificationDeliveryPageRecv&& data, std::error_condition& errc) const {
    Event::MsgNotificationDeliveryPageSend result;
    if (data.pageNum < 1 || data.pageNum > 100000 || data.pageSize < 1 || data.pageSize > 200 ||
        (!data.status.empty() && data.status != "pending" && data.status != "success" &&
         data.status != "failed" && data.status != "retrying")) {
        errc = util::ErrorEnum::InvalidParam;
        return result;
    }
    auto page = service::NotificationInboxStore::Instance().PageDeliveries(data.pageNum, data.pageSize,
                                                                           data.channelId, data.status);
    nlohmann::json rows = nlohmann::json::array();
    for (const auto& delivery : page.rows) {
        rows.push_back(DeliveryJson(delivery));
    }
    result.resData = {{"total", page.total}, {"counts", page.counts}, {"rows", std::move(rows)}};
    return result;
}

Event::MsgNotificationOverviewSend MessageEventHandler::Handle(Event::MsgNotificationOverviewRecv&& data,
                                                               std::error_condition& errc) const {
    Event::MsgNotificationOverviewSend result;
    if (data.days < 1 || data.days > 30) {
        errc = util::ErrorEnum::InvalidParam;
        return result;
    }
    auto& store   = service::NotificationInboxStore::Instance();
    auto inbox    = store.Page(1, 1, false);
    auto channels = store.ListChannels();
    auto delivery = store.PageDeliveries(1, 1, "", "");
    auto alarms   = alarm_service_.QueryOverviewStats(data.days);
    auto daily    = store.DailyStats(data.days);
    size_t enabled_channels =
        std::count_if(channels.begin(), channels.end(), [](const auto& channel) { return channel.enabled; });

    std::map<std::string, service::NotificationDailyStats> notification_by_date;
    for (auto& day : daily) {
        notification_by_date[day.date] = std::move(day);
    }
    nlohmann::json trend = nlohmann::json::array();
    for (const auto& day : alarms.daily) {
        const auto found     = notification_by_date.find(day.date);
        nlohmann::json point = {
            {"date", day.date},
            {"alarms", day.total},
            {"pendingReview", day.pendingReview},
            {"confirmed", day.confirmed},
            {"falsePositive", day.falsePositive},
            {"ignored", day.ignored},
            {"inbox", 0},
            {"delivered", 0},
            {"failed", 0},
            {"pending", 0},
            {"retrying", 0},
        };
        if (found != notification_by_date.end()) {
            point["inbox"]     = found->second.inbox;
            point["delivered"] = found->second.success;
            point["failed"]    = found->second.failed;
            point["pending"]   = found->second.pending;
            point["retrying"]  = found->second.retrying;
        }
        trend.push_back(std::move(point));
    }

    int64_t delivery_success = 0;
    int64_t delivery_failed  = 0;
    for (const auto& [status, count] : delivery.counts) {
        if (status == "success") {
            delivery_success = count;
        } else if (status == "failed") {
            delivery_failed = count;
        }
    }
    const int64_t delivery_finished = delivery_success + delivery_failed;
    const double delivery_rate =
        delivery_finished > 0 ? static_cast<double>(delivery_success) * 100.0 / delivery_finished : 0.0;
    const auto latest = trend.empty() ? nlohmann::json::object() : trend.back();

    result.resData = {
        {"inbox", {{"total", inbox.total}, {"unread", inbox.unread}}},
        {"channels", {{"total", channels.size()}, {"enabled", enabled_channels}}},
        {"policies", {{"total", store.ListPolicies().size()}}},
        {"deliveries",
         {{"total", delivery.total}, {"counts", delivery.counts}, {"successRate", delivery_rate}}},
        {"review",
         {{"total", alarms.total},
          {"pending", alarms.pendingReview},
          {"confirmed", alarms.confirmed},
          {"falsePositive", alarms.falsePositive},
          {"ignored", alarms.ignored}}},
        {"today",
         {{"alarms", latest.value("alarms", 0)},
          {"inbox", latest.value("inbox", 0)},
          {"delivered", latest.value("delivered", 0)},
          {"failed", latest.value("failed", 0)}}},
        {"trend", std::move(trend)}};
    return result;
}

}  // namespace cosmo
