#include <filesystem>

#include "catch_amalgamated.hpp"
#include "service/event/NotificationInboxStore.h"
#include "util/TimeUtil.h"

namespace cosmo::test {

namespace {
    struct TempNotificationDb {
        std::string path{"COSMO-NOTIFICATION-STORE"};

        TempNotificationDb() {
            const auto dir = std::filesystem::temp_directory_path() /
                             ("cosmo_notification_test_" + std::to_string(++counter_));
            std::filesystem::create_directories(dir);
            path = (dir / "notifications.db").string();
        }

        ~TempNotificationDb() {
            std::error_code error;
            std::filesystem::remove_all(std::filesystem::path(path).parent_path(), error);
        }

    private:
        static int counter_;
    };

    int TempNotificationDb::counter_ = 0;
}  // namespace

TEST_CASE("NotificationInboxStore persists and acknowledges inbox rows", "[notification-inbox]") {
    TempNotificationDb temp;
    service::NotificationInboxStore store(temp.path);

    service::NotificationItem first;
    first.id            = "event-1";
    first.title         = "安全帽未佩戴";
    first.taskId        = "task-1";
    first.channelId     = "camera-1";
    first.channelName   = "东门";
    first.algorithmCode = "helmet";
    first.timestamp     = 1000;
    REQUIRE(store.Add(first));
    REQUIRE_FALSE(store.Add(first));

    service::NotificationItem second;
    second.id        = "event-2";
    second.title     = "区域入侵";
    second.timestamp = 2000;
    REQUIRE(store.Add(second));

    auto page = store.Page(1, 20, false);
    REQUIRE(page.total == 2);
    REQUIRE(page.unread == 2);
    REQUIRE(page.rows.front().id == "event-2");
    REQUIRE(store.MarkRead({"event-1"}) == 1);
    REQUIRE(store.UnreadCount() == 1);
    REQUIRE(store.Page(1, 20, true).total == 1);
    REQUIRE(store.MarkAllRead() == 1);
    REQUIRE(store.UnreadCount() == 0);
    REQUIRE(store.Clear());
    REQUIRE(store.Page(1, 20, false).total == 0);
}

TEST_CASE("NotificationInboxStore applies channels and task policies", "[notification-inbox]") {
    TempNotificationDb temp;
    service::NotificationInboxStore store(temp.path);

    service::NotificationChannel dingtalk;
    dingtalk.id              = "dingtalk-main";
    dingtalk.name            = "值班钉钉群";
    dingtalk.type            = "dingtalk";
    dingtalk.url             = "https://oapi.dingtalk.com/robot/send?access_token=test";
    dingtalk.categories      = {"2"};
    dingtalk.minLevel        = 2;
    dingtalk.cooldownSeconds = 30;
    REQUIRE(store.SaveChannel(dingtalk));

    service::NotificationChannel webhook;
    webhook.id       = "webhook-all";
    webhook.name     = "平台接口";
    webhook.type     = "webhook";
    webhook.url      = "http://127.0.0.1/alarm";
    webhook.minLevel = 1;
    REQUIRE(store.SaveChannel(webhook));

    auto all = store.SelectChannels("", "2", 2);
    REQUIRE(all.size() == 2);
    auto below_level = store.SelectChannels("", "2", 1);
    REQUIRE(below_level.size() == 1);
    REQUIRE(below_level.front().id == "webhook-all");
    REQUIRE(store.SelectChannels("", "3", 2).size() == 1);

    service::NotificationPolicy policy;
    policy.taskId          = "task-1";
    policy.enabled         = true;
    policy.channelIds      = {"dingtalk-main"};
    policy.minLevel        = 1;
    policy.cooldownSeconds = 0;
    REQUIRE(store.SavePolicy(policy));
    auto selected = store.SelectChannels("task-1", "2", 2);
    REQUIRE(selected.size() == 1);
    REQUIRE(selected.front().id == "dingtalk-main");

    policy.enabled = false;
    REQUIRE(store.SavePolicy(policy));
    REQUIRE(store.SelectChannels("task-1", "2", 3).empty());
    REQUIRE(store.DeletePolicy("task-1"));
}

TEST_CASE("NotificationInboxStore records per-channel delivery outcomes", "[notification-inbox]") {
    TempNotificationDb temp;
    service::NotificationInboxStore store(temp.path);

    service::NotificationDelivery delivery;
    delivery.eventId     = "event-1";
    delivery.channelId   = "dingtalk-main";
    delivery.channelName = "值班钉钉群";
    delivery.status      = "pending";
    REQUIRE(store.RecordDelivery(delivery));

    delivery.status   = "success";
    delivery.attempts = 1;
    delivery.lastError.clear();
    REQUIRE(store.RecordDelivery(delivery));

    delivery.eventId   = "event-2";
    delivery.status    = "failed";
    delivery.attempts  = 3;
    delivery.lastError = "HTTP 500";
    REQUIRE(store.RecordDelivery(delivery));

    auto page = store.PageDeliveries(1, 20, "", "");
    REQUIRE(page.total == 2);
    REQUIRE(page.counts["success"] == 1);
    REQUIRE(page.counts["failed"] == 1);
    auto failed = store.PageDeliveries(1, 20, "dingtalk-main", "failed");
    REQUIRE(failed.total == 1);
    REQUIRE(failed.rows.front().eventId == "event-2");
    REQUIRE(failed.rows.front().lastError == "HTTP 500");
}

TEST_CASE("NotificationInboxStore aggregates daily inbox and delivery counts",
          "[notification-inbox][stats]") {
    TempNotificationDb temp;
    service::NotificationInboxStore store(temp.path);
    const auto now = cosmo::util::GetMilliseconds();

    service::NotificationItem item;
    item.id        = "event-today";
    item.title     = "今日告警";
    item.timestamp = now;
    REQUIRE(store.Add(item));

    service::NotificationDelivery success;
    success.eventId     = item.id;
    success.channelId   = "channel-1";
    success.channelName = "测试渠道";
    success.status      = "success";
    success.createdAt   = now;
    REQUIRE(store.RecordDelivery(success));

    service::NotificationDelivery failed;
    failed.eventId     = "event-failed";
    failed.channelId   = "channel-1";
    failed.channelName = "测试渠道";
    failed.status      = "failed";
    failed.createdAt   = now;
    REQUIRE(store.RecordDelivery(failed));

    const auto daily = store.DailyStats(2);
    REQUIRE(daily.size() == 2);
    int64_t inbox_total   = 0;
    int64_t success_total = 0;
    int64_t failed_total  = 0;
    for (const auto& day : daily) {
        inbox_total += day.inbox;
        success_total += day.success;
        failed_total += day.failed;
    }
    REQUIRE(inbox_total == 1);
    REQUIRE(success_total == 1);
    REQUIRE(failed_total == 1);
}

}  // namespace cosmo::test
