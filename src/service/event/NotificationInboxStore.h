#pragma once

#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace cosmo::service {

struct NotificationItem {
    std::string id;
    std::string type;
    int level{1};
    std::string title;
    std::string body;
    std::string taskId;
    std::string channelId;
    std::string channelName;
    std::string algorithmCode;
    std::string areaName;
    std::string detectedPicture;
    std::string fullPicture;
    std::string video;
    int64_t timestamp{0};
    int64_t readAt{0};
};

struct NotificationPage {
    int64_t total{0};
    int64_t unread{0};
    std::vector<NotificationItem> rows;
};

struct NotificationChannel {
    std::string id;
    std::string name;
    // webhook: the native COSMO alarm envelope; dingtalk/wecom: robot markdown.
    std::string type{"webhook"};
    std::string url;
    std::string secret;
    bool enabled{true};
    std::vector<std::string> categories;
    int minLevel{1};
    int cooldownSeconds{60};
    int64_t createdAt{0};
    int64_t updatedAt{0};
};

struct NotificationPolicy {
    std::string taskId;
    bool enabled{true};
    std::vector<std::string> channelIds;
    int minLevel{1};
    int cooldownSeconds{0};
    int64_t updatedAt{0};
};

struct NotificationDelivery {
    int64_t id{0};
    std::string eventId;
    std::string channelId;
    std::string channelName;
    std::string status;
    int attempts{0};
    std::string lastError;
    int64_t createdAt{0};
    int64_t updatedAt{0};
};

struct NotificationDeliveryPage {
    int64_t total{0};
    std::map<std::string, int64_t> counts;
    std::vector<NotificationDelivery> rows;
};

struct NotificationDailyStats {
    std::string date;
    int64_t inbox{0};
    int64_t success{0};
    int64_t failed{0};
    int64_t pending{0};
    int64_t retrying{0};
};

class NotificationInboxStore {
public:
    explicit NotificationInboxStore(std::string path);
    static NotificationInboxStore& Instance();

    bool Add(const NotificationItem& item);
    NotificationPage Page(int page_num, int page_size, bool unread_only) const;
    int64_t MarkRead(const std::vector<std::string>& ids);
    int64_t MarkAllRead();
    int64_t UnreadCount() const;
    bool Clear();

    std::vector<NotificationChannel> ListChannels() const;
    bool SaveChannel(const NotificationChannel& channel);
    bool DeleteChannel(const std::string& id);
    std::vector<NotificationChannel> SelectChannels(const std::string& taskId, const std::string& category,
                                                    int level) const;

    std::vector<NotificationPolicy> ListPolicies() const;
    bool SavePolicy(const NotificationPolicy& policy);
    bool DeletePolicy(const std::string& taskId);
    bool GetPolicy(const std::string& taskId, NotificationPolicy& policy) const;

    bool RecordDelivery(const NotificationDelivery& delivery);
    bool HasSuccessfulDelivery(const std::string& event_id, const std::string& channel_id) const;
    NotificationDeliveryPage PageDeliveries(int page_num, int page_size, const std::string& channel_id,
                                            const std::string& status) const;
    std::vector<NotificationDailyStats> DailyStats(int days) const;
    int64_t PruneDeliveries(int keep);

private:
    void Init() const;
    void EnsureColumn(const std::string& table, const std::string& column,
                      const std::string& definition) const;
    std::string path_;
    mutable std::mutex mutex_;
    mutable bool initialized_{false};
};

}  // namespace cosmo::service
