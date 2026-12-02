/// @file NotificationDto.h
/// @brief Persistent notification inbox, channel, policy and delivery DTOs.
#pragma once

#include <vector>

#include "nlohmann/json.hpp"
#include "util/dto/ServerMsgTypes.h"

namespace cosmo::Event {

struct MsgNotificationPageRecv : public MsgRecvHead {
    int pageNum{1};
    int pageSize{30};
    bool unreadOnly{false};
};
struct MsgNotificationPageSend : public MsgSendHead {
    nlohmann::json resData = nlohmann::json::object();
};

struct MsgNotificationUnreadRecv : public MsgRecvHead {};
struct MsgNotificationUnreadSend : public MsgSendHead {
    nlohmann::json resData = nlohmann::json::object();
};

struct MsgNotificationMarkReadRecv : public MsgRecvHead {
    std::vector<std::string> ids;
};
struct MsgNotificationMarkReadSend : public MsgSendHead {
    nlohmann::json resData = nlohmann::json::object();
};

struct MsgNotificationMarkAllReadRecv : public MsgRecvHead {};
struct MsgNotificationMarkAllReadSend : public MsgSendHead {
    nlohmann::json resData = nlohmann::json::object();
};

struct MsgNotificationClearRecv : public MsgRecvHead {};
struct MsgNotificationClearSend : public MsgSendHead {
    nlohmann::json resData = nlohmann::json::object();
};

struct MsgNotificationChannelListRecv : public MsgRecvHead {};
struct MsgNotificationChannelListSend : public MsgSendHead {
    nlohmann::json resData = nlohmann::json::object();
};

struct MsgNotificationChannelSaveRecv : public MsgRecvHead {
    std::string id;
    std::string name;
    std::string type{"webhook"};
    std::string url;
    std::string secret;
    bool enabled{true};
    std::vector<std::string> categories;
    int minLevel{1};
    int cooldownSeconds{60};
};
struct MsgNotificationChannelSaveSend : public MsgSendHead {
    nlohmann::json resData = nlohmann::json::object();
};

struct MsgNotificationChannelDeleteRecv : public MsgRecvHead {
    std::string id;
};
struct MsgNotificationChannelDeleteSend : public MsgSendHead {
    nlohmann::json resData = nlohmann::json::object();
};

struct MsgNotificationPolicyListRecv : public MsgRecvHead {};
struct MsgNotificationPolicyListSend : public MsgSendHead {
    nlohmann::json resData = nlohmann::json::object();
};

struct MsgNotificationPolicySaveRecv : public MsgRecvHead {
    std::string taskId;
    bool enabled{true};
    std::vector<std::string> channelIds;
    int minLevel{1};
    int cooldownSeconds{0};
};
struct MsgNotificationPolicySaveSend : public MsgSendHead {
    nlohmann::json resData = nlohmann::json::object();
};

struct MsgNotificationPolicyDeleteRecv : public MsgRecvHead {
    std::string taskId;
};
struct MsgNotificationPolicyDeleteSend : public MsgSendHead {
    nlohmann::json resData = nlohmann::json::object();
};

struct MsgNotificationDeliveryPageRecv : public MsgRecvHead {
    int pageNum{1};
    int pageSize{30};
    std::string channelId;
    std::string status;
};
struct MsgNotificationDeliveryPageSend : public MsgSendHead {
    nlohmann::json resData = nlohmann::json::object();
};

struct MsgNotificationOverviewRecv : public MsgRecvHead {
    int days{7};
};
struct MsgNotificationOverviewSend : public MsgSendHead {
    nlohmann::json resData = nlohmann::json::object();
};

void to_json(nlohmann::json& j, const MsgNotificationPageRecv& v);
void from_json(const nlohmann::json& j, MsgNotificationPageRecv& v);
void to_json(nlohmann::json& j, const MsgNotificationPageSend& v);

void to_json(nlohmann::json& j, const MsgNotificationUnreadRecv& v);
void from_json(const nlohmann::json& j, MsgNotificationUnreadRecv& v);
void to_json(nlohmann::json& j, const MsgNotificationUnreadSend& v);

void to_json(nlohmann::json& j, const MsgNotificationMarkReadRecv& v);
void from_json(const nlohmann::json& j, MsgNotificationMarkReadRecv& v);
void to_json(nlohmann::json& j, const MsgNotificationMarkReadSend& v);

void to_json(nlohmann::json& j, const MsgNotificationMarkAllReadRecv& v);
void from_json(const nlohmann::json& j, MsgNotificationMarkAllReadRecv& v);
void to_json(nlohmann::json& j, const MsgNotificationMarkAllReadSend& v);

void to_json(nlohmann::json& j, const MsgNotificationClearRecv& v);
void from_json(const nlohmann::json& j, MsgNotificationClearRecv& v);
void to_json(nlohmann::json& j, const MsgNotificationClearSend& v);

void to_json(nlohmann::json& j, const MsgNotificationChannelListRecv& v);
void from_json(const nlohmann::json& j, MsgNotificationChannelListRecv& v);
void to_json(nlohmann::json& j, const MsgNotificationChannelListSend& v);

void to_json(nlohmann::json& j, const MsgNotificationChannelSaveRecv& v);
void from_json(const nlohmann::json& j, MsgNotificationChannelSaveRecv& v);
void to_json(nlohmann::json& j, const MsgNotificationChannelSaveSend& v);

void to_json(nlohmann::json& j, const MsgNotificationChannelDeleteRecv& v);
void from_json(const nlohmann::json& j, MsgNotificationChannelDeleteRecv& v);
void to_json(nlohmann::json& j, const MsgNotificationChannelDeleteSend& v);

void to_json(nlohmann::json& j, const MsgNotificationPolicyListRecv& v);
void from_json(const nlohmann::json& j, MsgNotificationPolicyListRecv& v);
void to_json(nlohmann::json& j, const MsgNotificationPolicyListSend& v);

void to_json(nlohmann::json& j, const MsgNotificationPolicySaveRecv& v);
void from_json(const nlohmann::json& j, MsgNotificationPolicySaveRecv& v);
void to_json(nlohmann::json& j, const MsgNotificationPolicySaveSend& v);

void to_json(nlohmann::json& j, const MsgNotificationPolicyDeleteRecv& v);
void from_json(const nlohmann::json& j, MsgNotificationPolicyDeleteRecv& v);
void to_json(nlohmann::json& j, const MsgNotificationPolicyDeleteSend& v);

void to_json(nlohmann::json& j, const MsgNotificationDeliveryPageRecv& v);
void from_json(const nlohmann::json& j, MsgNotificationDeliveryPageRecv& v);
void to_json(nlohmann::json& j, const MsgNotificationDeliveryPageSend& v);

void to_json(nlohmann::json& j, const MsgNotificationOverviewRecv& v);
void from_json(const nlohmann::json& j, MsgNotificationOverviewRecv& v);
void to_json(nlohmann::json& j, const MsgNotificationOverviewSend& v);

}  // namespace cosmo::Event
