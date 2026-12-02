#include "service/event/dto/NotificationDto.h"

#include "util/JsonFieldOpt.h"

namespace cosmo::Event {

namespace {
    template <typename T>
    void SerializeEmptyRequest(nlohmann::json& j, const T& value) {
        to_json(j, static_cast<const MsgRecvHead&>(value));
    }

    template <typename T>
    void DeserializeEmptyRequest(const nlohmann::json& j, T& value) {
        from_json(j, static_cast<MsgRecvHead&>(value));
    }

    template <typename T>
    void SerializeJsonResponse(nlohmann::json& j, const T& value) {
        to_json(j, static_cast<const MsgSendHead&>(value));
        j["resData"] = value.resData;
    }
}  // namespace

void to_json(nlohmann::json& j, const MsgNotificationPageRecv& v) {
    to_json(j, static_cast<const MsgRecvHead&>(v));
    j["pageNum"]    = v.pageNum;
    j["pageSize"]   = v.pageSize;
    j["unreadOnly"] = v.unreadOnly;
}
void from_json(const nlohmann::json& j, MsgNotificationPageRecv& v) {
    from_json(j, static_cast<MsgRecvHead&>(v));
    JSON_OPT(j, v, pageNum);
    JSON_OPT(j, v, pageSize);
    JSON_OPT(j, v, unreadOnly);
}
void to_json(nlohmann::json& j, const MsgNotificationPageSend& v) {
    SerializeJsonResponse(j, v);
}

void to_json(nlohmann::json& j, const MsgNotificationUnreadRecv& v) {
    SerializeEmptyRequest(j, v);
}
void from_json(const nlohmann::json& j, MsgNotificationUnreadRecv& v) {
    DeserializeEmptyRequest(j, v);
}
void to_json(nlohmann::json& j, const MsgNotificationUnreadSend& v) {
    SerializeJsonResponse(j, v);
}

void to_json(nlohmann::json& j, const MsgNotificationMarkReadRecv& v) {
    to_json(j, static_cast<const MsgRecvHead&>(v));
    j["ids"] = v.ids;
}
void from_json(const nlohmann::json& j, MsgNotificationMarkReadRecv& v) {
    from_json(j, static_cast<MsgRecvHead&>(v));
    JSON_OPT(j, v, ids);
}
void to_json(nlohmann::json& j, const MsgNotificationMarkReadSend& v) {
    SerializeJsonResponse(j, v);
}

void to_json(nlohmann::json& j, const MsgNotificationMarkAllReadRecv& v) {
    SerializeEmptyRequest(j, v);
}
void from_json(const nlohmann::json& j, MsgNotificationMarkAllReadRecv& v) {
    DeserializeEmptyRequest(j, v);
}
void to_json(nlohmann::json& j, const MsgNotificationMarkAllReadSend& v) {
    SerializeJsonResponse(j, v);
}

void to_json(nlohmann::json& j, const MsgNotificationClearRecv& v) {
    SerializeEmptyRequest(j, v);
}
void from_json(const nlohmann::json& j, MsgNotificationClearRecv& v) {
    DeserializeEmptyRequest(j, v);
}
void to_json(nlohmann::json& j, const MsgNotificationClearSend& v) {
    SerializeJsonResponse(j, v);
}

void to_json(nlohmann::json& j, const MsgNotificationChannelListRecv& v) {
    SerializeEmptyRequest(j, v);
}
void from_json(const nlohmann::json& j, MsgNotificationChannelListRecv& v) {
    DeserializeEmptyRequest(j, v);
}
void to_json(nlohmann::json& j, const MsgNotificationChannelListSend& v) {
    SerializeJsonResponse(j, v);
}

void to_json(nlohmann::json& j, const MsgNotificationChannelSaveRecv& v) {
    to_json(j, static_cast<const MsgRecvHead&>(v));
    j["id"]              = v.id;
    j["name"]            = v.name;
    j["type"]            = v.type;
    j["url"]             = v.url;
    j["secret"]          = v.secret;
    j["enabled"]         = v.enabled;
    j["categories"]      = v.categories;
    j["minLevel"]        = v.minLevel;
    j["cooldownSeconds"] = v.cooldownSeconds;
}
void from_json(const nlohmann::json& j, MsgNotificationChannelSaveRecv& v) {
    from_json(j, static_cast<MsgRecvHead&>(v));
    JSON_OPT(j, v, id);
    JSON_OPT(j, v, name);
    JSON_OPT(j, v, type);
    JSON_OPT(j, v, url);
    JSON_OPT(j, v, secret);
    JSON_OPT(j, v, enabled);
    JSON_OPT(j, v, categories);
    JSON_OPT(j, v, minLevel);
    JSON_OPT(j, v, cooldownSeconds);
}
void to_json(nlohmann::json& j, const MsgNotificationChannelSaveSend& v) {
    SerializeJsonResponse(j, v);
}

void to_json(nlohmann::json& j, const MsgNotificationChannelDeleteRecv& v) {
    to_json(j, static_cast<const MsgRecvHead&>(v));
    j["id"] = v.id;
}
void from_json(const nlohmann::json& j, MsgNotificationChannelDeleteRecv& v) {
    from_json(j, static_cast<MsgRecvHead&>(v));
    JSON_OPT(j, v, id);
}
void to_json(nlohmann::json& j, const MsgNotificationChannelDeleteSend& v) {
    SerializeJsonResponse(j, v);
}

void to_json(nlohmann::json& j, const MsgNotificationPolicyListRecv& v) {
    SerializeEmptyRequest(j, v);
}
void from_json(const nlohmann::json& j, MsgNotificationPolicyListRecv& v) {
    DeserializeEmptyRequest(j, v);
}
void to_json(nlohmann::json& j, const MsgNotificationPolicyListSend& v) {
    SerializeJsonResponse(j, v);
}

void to_json(nlohmann::json& j, const MsgNotificationPolicySaveRecv& v) {
    to_json(j, static_cast<const MsgRecvHead&>(v));
    j["taskId"]          = v.taskId;
    j["enabled"]         = v.enabled;
    j["channelIds"]      = v.channelIds;
    j["minLevel"]        = v.minLevel;
    j["cooldownSeconds"] = v.cooldownSeconds;
}
void from_json(const nlohmann::json& j, MsgNotificationPolicySaveRecv& v) {
    from_json(j, static_cast<MsgRecvHead&>(v));
    JSON_OPT(j, v, taskId);
    JSON_OPT(j, v, enabled);
    JSON_OPT(j, v, channelIds);
    JSON_OPT(j, v, minLevel);
    JSON_OPT(j, v, cooldownSeconds);
}
void to_json(nlohmann::json& j, const MsgNotificationPolicySaveSend& v) {
    SerializeJsonResponse(j, v);
}

void to_json(nlohmann::json& j, const MsgNotificationPolicyDeleteRecv& v) {
    to_json(j, static_cast<const MsgRecvHead&>(v));
    j["taskId"] = v.taskId;
}
void from_json(const nlohmann::json& j, MsgNotificationPolicyDeleteRecv& v) {
    from_json(j, static_cast<MsgRecvHead&>(v));
    JSON_OPT(j, v, taskId);
}
void to_json(nlohmann::json& j, const MsgNotificationPolicyDeleteSend& v) {
    SerializeJsonResponse(j, v);
}

void to_json(nlohmann::json& j, const MsgNotificationDeliveryPageRecv& v) {
    to_json(j, static_cast<const MsgRecvHead&>(v));
    j["pageNum"]   = v.pageNum;
    j["pageSize"]  = v.pageSize;
    j["channelId"] = v.channelId;
    j["status"]    = v.status;
}
void from_json(const nlohmann::json& j, MsgNotificationDeliveryPageRecv& v) {
    from_json(j, static_cast<MsgRecvHead&>(v));
    JSON_OPT(j, v, pageNum);
    JSON_OPT(j, v, pageSize);
    JSON_OPT(j, v, channelId);
    JSON_OPT(j, v, status);
}
void to_json(nlohmann::json& j, const MsgNotificationDeliveryPageSend& v) {
    SerializeJsonResponse(j, v);
}

void to_json(nlohmann::json& j, const MsgNotificationOverviewRecv& v) {
    to_json(j, static_cast<const MsgRecvHead&>(v));
    j["days"] = v.days;
}
void from_json(const nlohmann::json& j, MsgNotificationOverviewRecv& v) {
    from_json(j, static_cast<MsgRecvHead&>(v));
    JSON_OPT(j, v, days);
}
void to_json(nlohmann::json& j, const MsgNotificationOverviewSend& v) {
    SerializeJsonResponse(j, v);
}

}  // namespace cosmo::Event
