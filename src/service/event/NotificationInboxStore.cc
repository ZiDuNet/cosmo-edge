#include "service/event/NotificationInboxStore.h"

#include <SQLiteCpp/SQLiteCpp.h>

#include <algorithm>
#include <ctime>
#include <filesystem>
#include <map>
#include <nlohmann/json.hpp>
#include <set>

#include "util/PathUtil.h"
#include "util/TimeUtil.h"

namespace cosmo::service {

namespace {
    std::string EncodeStrings(const std::vector<std::string>& values) {
        nlohmann::json data = values;
        return data.dump();
    }

    std::vector<std::string> DecodeStrings(const std::string& value) {
        std::vector<std::string> result;
        auto data = nlohmann::json::parse(value, nullptr, false);
        if (!data.is_array()) {
            return result;
        }
        for (const auto& item : data) {
            if (item.is_string()) {
                result.push_back(item.get<std::string>());
            }
        }
        return result;
    }

    bool MatchesCategory(const std::vector<std::string>& configured, const std::string& category) {
        if (configured.empty()) {
            return true;
        }
        return std::find(configured.begin(), configured.end(), category) != configured.end() ||
               std::find(configured.begin(), configured.end(), "*") != configured.end();
    }

    struct LocalDateWindow {
        int64_t start_ms{0};
        std::vector<std::string> dates;
    };

    LocalDateWindow MakeLocalDateWindow(int days) {
        days           = std::clamp(days, 1, 30);
        const auto now = std::time(nullptr);
        std::tm local{};
#if defined(_WIN32)
        localtime_s(&local, &now);
#else
        localtime_r(&now, &local);
#endif
        local.tm_hour   = 0;
        local.tm_min    = 0;
        local.tm_sec    = 0;
        local.tm_isdst  = -1;
        const int today = local.tm_mday;
        LocalDateWindow window;
        window.dates.reserve(static_cast<size_t>(days));
        for (int offset = days - 1; offset >= 0; --offset) {
            std::tm day                 = local;
            day.tm_mday                 = today - offset;
            day.tm_isdst                = -1;
            const std::time_t timestamp = std::mktime(&day);
            char text[16]{};
            if (timestamp != static_cast<std::time_t>(-1)) {
                if (offset == days - 1) {
                    window.start_ms = static_cast<int64_t>(timestamp) * 1000;
                }
                std::tm normalized{};
#if defined(_WIN32)
                localtime_s(&normalized, &timestamp);
#else
                localtime_r(&timestamp, &normalized);
#endif
                std::strftime(text, sizeof(text), "%Y-%m-%d", &normalized);
            }
            window.dates.emplace_back(text);
        }
        return window;
    }
}  // namespace

NotificationInboxStore::NotificationInboxStore(std::string path) : path_(std::move(path)) {}

NotificationInboxStore& NotificationInboxStore::Instance() {
    static NotificationInboxStore store(
        (std::filesystem::path(path::GetDbPath()) / "notifications.db").string());
    return store;
}

void NotificationInboxStore::Init() const {
    if (initialized_) {
        return;
    }
    std::filesystem::create_directories(std::filesystem::path(path_).parent_path());
    SQLite::Database db(path_, SQLite::OPEN_READWRITE | SQLite::OPEN_CREATE);
    db.setBusyTimeout(5000);
    db.exec("PRAGMA journal_mode=WAL");
    db.exec(
        "CREATE TABLE IF NOT EXISTS notification_inbox ("
        "id TEXT PRIMARY KEY,"
        "type TEXT NOT NULL,"
        "level INTEGER NOT NULL DEFAULT 1,"
        "title TEXT NOT NULL,"
        "body TEXT NOT NULL DEFAULT '',"
        "task_id TEXT NOT NULL DEFAULT '',"
        "channel_id TEXT NOT NULL DEFAULT '',"
        "channel_name TEXT NOT NULL DEFAULT '',"
        "algorithm_code TEXT NOT NULL DEFAULT '',"
        "area_name TEXT NOT NULL DEFAULT '',"
        "detected_picture TEXT NOT NULL DEFAULT '',"
        "full_picture TEXT NOT NULL DEFAULT '',"
        "video TEXT NOT NULL DEFAULT '',"
        "created_at INTEGER NOT NULL,"
        "read_at INTEGER NOT NULL DEFAULT 0)");
    db.exec("CREATE INDEX IF NOT EXISTS notification_inbox_created ON notification_inbox(created_at DESC)");
    db.exec(
        "CREATE INDEX IF NOT EXISTS notification_inbox_unread ON notification_inbox(read_at, created_at "
        "DESC)");
    EnsureColumn("notification_inbox", "task_id", "TEXT NOT NULL DEFAULT ''");
    db.exec(
        "DELETE FROM notification_inbox WHERE id IN ("
        "SELECT id FROM notification_inbox ORDER BY created_at DESC, rowid DESC LIMIT -1 OFFSET 5000)");
    db.exec(
        "CREATE TABLE IF NOT EXISTS notification_channels ("
        "id TEXT PRIMARY KEY,"
        "name TEXT NOT NULL,"
        "type TEXT NOT NULL DEFAULT 'webhook',"
        "url TEXT NOT NULL,"
        "secret TEXT NOT NULL DEFAULT '',"
        "enabled INTEGER NOT NULL DEFAULT 1,"
        "categories TEXT NOT NULL DEFAULT '[]',"
        "min_level INTEGER NOT NULL DEFAULT 1,"
        "cooldown_seconds INTEGER NOT NULL DEFAULT 60,"
        "created_at INTEGER NOT NULL,"
        "updated_at INTEGER NOT NULL)");
    db.exec(
        "CREATE TABLE IF NOT EXISTS task_notification_policies ("
        "task_id TEXT PRIMARY KEY,"
        "enabled INTEGER NOT NULL DEFAULT 1,"
        "channel_ids TEXT NOT NULL DEFAULT '[]',"
        "min_level INTEGER NOT NULL DEFAULT 1,"
        "cooldown_seconds INTEGER NOT NULL DEFAULT 0,"
        "updated_at INTEGER NOT NULL)");
    db.exec(
        "CREATE TABLE IF NOT EXISTS notification_deliveries ("
        "id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "event_id TEXT NOT NULL,"
        "channel_id TEXT NOT NULL,"
        "channel_name TEXT NOT NULL DEFAULT '',"
        "status TEXT NOT NULL DEFAULT 'pending',"
        "attempts INTEGER NOT NULL DEFAULT 0,"
        "last_error TEXT NOT NULL DEFAULT '',"
        "created_at INTEGER NOT NULL,"
        "updated_at INTEGER NOT NULL,"
        "UNIQUE(event_id, channel_id))");
    db.exec(
        "CREATE INDEX IF NOT EXISTS notification_delivery_created "
        "ON notification_deliveries(created_at DESC)");
    db.exec(
        "CREATE INDEX IF NOT EXISTS notification_delivery_channel_status "
        "ON notification_deliveries(channel_id, status, created_at DESC)");
    initialized_ = true;
}

void NotificationInboxStore::EnsureColumn(const std::string& table, const std::string& column,
                                          const std::string& definition) const {
    SQLite::Database db(path_, SQLite::OPEN_READWRITE);
    SQLite::Statement columns(db, "PRAGMA table_info(" + table + ")");
    while (columns.executeStep()) {
        if (columns.getColumn(1).getString() == column) {
            return;
        }
    }
    db.exec("ALTER TABLE " + table + " ADD COLUMN " + column + " " + definition);
}

bool NotificationInboxStore::Add(const NotificationItem& item) {
    if (item.id.empty() || item.title.empty()) {
        return false;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    try {
        Init();
        SQLite::Database db(path_, SQLite::OPEN_READWRITE);
        db.setBusyTimeout(5000);
        SQLite::Statement statement(
            db,
            "INSERT OR IGNORE INTO notification_inbox("
            "id,type,level,title,body,task_id,channel_id,channel_name,algorithm_code,area_name,"
            "detected_picture,full_picture,video,created_at,read_at) "
            "VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)");
        statement.bind(1, item.id);
        statement.bind(2, item.type.empty() ? "alarm" : item.type);
        statement.bind(3, item.level);
        statement.bind(4, item.title);
        statement.bind(5, item.body);
        statement.bind(6, item.taskId);
        statement.bind(7, item.channelId);
        statement.bind(8, item.channelName);
        statement.bind(9, item.algorithmCode);
        statement.bind(10, item.areaName);
        statement.bind(11, item.detectedPicture);
        statement.bind(12, item.fullPicture);
        statement.bind(13, item.video);
        statement.bind(14, item.timestamp > 0 ? item.timestamp : util::GetMilliseconds());
        statement.bind(15, item.readAt);
        return statement.exec() > 0;
    } catch (...) {
        return false;
    }
}

NotificationPage NotificationInboxStore::Page(int page_num, int page_size, bool unread_only) const {
    NotificationPage result;
    std::lock_guard<std::mutex> lock(mutex_);
    try {
        Init();
        SQLite::Database db(path_, SQLite::OPEN_READONLY);
        db.setBusyTimeout(5000);
        page_num  = std::clamp(page_num, 1, 100000);
        page_size = std::clamp(page_size, 1, 200);

        SQLite::Statement count(db, unread_only ? "SELECT COUNT(*) FROM notification_inbox WHERE read_at=0"
                                                : "SELECT COUNT(*) FROM notification_inbox");
        count.executeStep();
        result.total = count.getColumn(0).getInt64();

        SQLite::Statement unread(db, "SELECT COUNT(*) FROM notification_inbox WHERE read_at=0");
        unread.executeStep();
        result.unread = unread.getColumn(0).getInt64();

        SQLite::Statement query(
            db,
            unread_only
                ? "SELECT id,type,level,title,body,task_id,channel_id,channel_name,algorithm_code,area_name,"
                  "detected_picture,full_picture,video,created_at,read_at "
                  "FROM notification_inbox WHERE read_at=0 ORDER BY created_at DESC,rowid DESC LIMIT ? "
                  "OFFSET ?"
                : "SELECT id,type,level,title,body,task_id,channel_id,channel_name,algorithm_code,area_name,"
                  "detected_picture,full_picture,video,created_at,read_at "
                  "FROM notification_inbox ORDER BY created_at DESC,rowid DESC LIMIT ? OFFSET ?");
        query.bind(1, page_size);
        query.bind(2, (page_num - 1) * page_size);
        while (query.executeStep()) {
            NotificationItem item;
            item.id              = query.getColumn(0).getText();
            item.type            = query.getColumn(1).getText();
            item.level           = query.getColumn(2).getInt();
            item.title           = query.getColumn(3).getText();
            item.body            = query.getColumn(4).getText();
            item.taskId          = query.getColumn(5).getText();
            item.channelId       = query.getColumn(6).getText();
            item.channelName     = query.getColumn(7).getText();
            item.algorithmCode   = query.getColumn(8).getText();
            item.areaName        = query.getColumn(9).getText();
            item.detectedPicture = query.getColumn(10).getText();
            item.fullPicture     = query.getColumn(11).getText();
            item.video           = query.getColumn(12).getText();
            item.timestamp       = query.getColumn(13).getInt64();
            item.readAt          = query.getColumn(14).getInt64();
            result.rows.push_back(std::move(item));
        }
    } catch (...) {
    }
    return result;
}

int64_t NotificationInboxStore::MarkRead(const std::vector<std::string>& ids) {
    if (ids.empty()) {
        return 0;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    try {
        Init();
        SQLite::Database db(path_, SQLite::OPEN_READWRITE);
        db.setBusyTimeout(5000);
        std::string placeholders;
        for (size_t index = 0; index < ids.size(); ++index) {
            if (index) {
                placeholders += ",";
            }
            placeholders += "?";
        }
        SQLite::Statement statement(
            db, "UPDATE notification_inbox SET read_at=? WHERE read_at=0 AND id IN (" + placeholders + ")");
        statement.bind(1, util::GetMilliseconds());
        for (size_t index = 0; index < ids.size(); ++index) {
            statement.bind(static_cast<int>(index + 2), ids[index]);
        }
        return statement.exec();
    } catch (...) {
        return 0;
    }
}

int64_t NotificationInboxStore::MarkAllRead() {
    std::lock_guard<std::mutex> lock(mutex_);
    try {
        Init();
        SQLite::Database db(path_, SQLite::OPEN_READWRITE);
        db.setBusyTimeout(5000);
        SQLite::Statement statement(db, "UPDATE notification_inbox SET read_at=? WHERE read_at=0");
        statement.bind(1, util::GetMilliseconds());
        return statement.exec();
    } catch (...) {
        return 0;
    }
}

int64_t NotificationInboxStore::UnreadCount() const {
    std::lock_guard<std::mutex> lock(mutex_);
    try {
        Init();
        SQLite::Database db(path_, SQLite::OPEN_READONLY);
        db.setBusyTimeout(5000);
        SQLite::Statement statement(db, "SELECT COUNT(*) FROM notification_inbox WHERE read_at=0");
        statement.executeStep();
        return statement.getColumn(0).getInt64();
    } catch (...) {
        return 0;
    }
}

bool NotificationInboxStore::Clear() {
    std::lock_guard<std::mutex> lock(mutex_);
    try {
        Init();
        SQLite::Database db(path_, SQLite::OPEN_READWRITE);
        db.setBusyTimeout(5000);
        db.exec("DELETE FROM notification_inbox");
        return true;
    } catch (...) {
        return false;
    }
}

std::vector<NotificationChannel> NotificationInboxStore::ListChannels() const {
    std::vector<NotificationChannel> result;
    std::lock_guard<std::mutex> lock(mutex_);
    try {
        Init();
        SQLite::Database db(path_, SQLite::OPEN_READONLY);
        db.setBusyTimeout(5000);
        SQLite::Statement query(
            db,
            "SELECT id,name,type,url,secret,enabled,categories,min_level,cooldown_seconds,created_at,"
            "updated_at FROM notification_channels ORDER BY created_at ASC");
        while (query.executeStep()) {
            NotificationChannel channel;
            channel.id              = query.getColumn(0).getText();
            channel.name            = query.getColumn(1).getText();
            channel.type            = query.getColumn(2).getText();
            channel.url             = query.getColumn(3).getText();
            channel.secret          = query.getColumn(4).getText();
            channel.enabled         = query.getColumn(5).getInt() != 0;
            channel.categories      = DecodeStrings(query.getColumn(6).getText());
            channel.minLevel        = query.getColumn(7).getInt();
            channel.cooldownSeconds = query.getColumn(8).getInt();
            channel.createdAt       = query.getColumn(9).getInt64();
            channel.updatedAt       = query.getColumn(10).getInt64();
            result.push_back(std::move(channel));
        }
    } catch (...) {
    }
    return result;
}

bool NotificationInboxStore::SaveChannel(const NotificationChannel& channel) {
    if (channel.id.empty() || channel.name.empty() || channel.url.empty()) {
        return false;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    try {
        Init();
        SQLite::Database db(path_, SQLite::OPEN_READWRITE);
        db.setBusyTimeout(5000);
        const auto now = util::GetMilliseconds();
        SQLite::Statement statement(
            db,
            "INSERT INTO notification_channels("
            "id,name,type,url,secret,enabled,categories,min_level,cooldown_seconds,created_at,updated_at) "
            "VALUES(?,?,?,?,?,?,?,?,?,?,?) "
            "ON CONFLICT(id) DO UPDATE SET name=excluded.name,type=excluded.type,url=excluded.url,"
            "secret=excluded.secret,enabled=excluded.enabled,categories=excluded.categories,"
            "min_level=excluded.min_level,cooldown_seconds=excluded.cooldown_seconds,"
            "updated_at=excluded.updated_at");
        statement.bind(1, channel.id);
        statement.bind(2, channel.name);
        statement.bind(3, channel.type.empty() ? "webhook" : channel.type);
        statement.bind(4, channel.url);
        statement.bind(5, channel.secret);
        statement.bind(6, channel.enabled ? 1 : 0);
        statement.bind(7, EncodeStrings(channel.categories));
        statement.bind(8, std::clamp(channel.minLevel, 1, 3));
        statement.bind(9, std::clamp(channel.cooldownSeconds, 0, 86400));
        statement.bind(10, channel.createdAt > 0 ? channel.createdAt : now);
        statement.bind(11, now);
        return statement.exec() > 0;
    } catch (...) {
        return false;
    }
}

bool NotificationInboxStore::DeleteChannel(const std::string& id) {
    if (id.empty()) {
        return false;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    try {
        Init();
        SQLite::Database db(path_, SQLite::OPEN_READWRITE);
        db.setBusyTimeout(5000);
        SQLite::Statement statement(db, "DELETE FROM notification_channels WHERE id=?");
        statement.bind(1, id);
        return statement.exec() > 0;
    } catch (...) {
        return false;
    }
}

std::vector<NotificationChannel> NotificationInboxStore::SelectChannels(const std::string& taskId,
                                                                        const std::string& category,
                                                                        int level) const {
    std::vector<NotificationChannel> result;
    NotificationPolicy policy;
    const bool hasPolicy = GetPolicy(taskId, policy);
    if (hasPolicy && !policy.enabled) {
        return result;
    }
    const auto channels = ListChannels();
    for (const auto& configured : channels) {
        if (!configured.enabled || !MatchesCategory(configured.categories, category)) {
            continue;
        }
        if (hasPolicy && !policy.channelIds.empty() &&
            std::find(policy.channelIds.begin(), policy.channelIds.end(), configured.id) ==
                policy.channelIds.end()) {
            continue;
        }
        const int effectiveMin = std::max(configured.minLevel, hasPolicy ? policy.minLevel : 1);
        if (level < effectiveMin) {
            continue;
        }
        auto selected = configured;
        selected.cooldownSeconds =
            std::max(configured.cooldownSeconds, hasPolicy ? policy.cooldownSeconds : 0);
        result.push_back(std::move(selected));
    }
    return result;
}

std::vector<NotificationPolicy> NotificationInboxStore::ListPolicies() const {
    std::vector<NotificationPolicy> result;
    std::lock_guard<std::mutex> lock(mutex_);
    try {
        Init();
        SQLite::Database db(path_, SQLite::OPEN_READONLY);
        db.setBusyTimeout(5000);
        SQLite::Statement query(db,
                                "SELECT task_id,enabled,channel_ids,min_level,cooldown_seconds,updated_at "
                                "FROM task_notification_policies ORDER BY updated_at DESC");
        while (query.executeStep()) {
            NotificationPolicy policy;
            policy.taskId          = query.getColumn(0).getText();
            policy.enabled         = query.getColumn(1).getInt() != 0;
            policy.channelIds      = DecodeStrings(query.getColumn(2).getText());
            policy.minLevel        = query.getColumn(3).getInt();
            policy.cooldownSeconds = query.getColumn(4).getInt();
            policy.updatedAt       = query.getColumn(5).getInt64();
            result.push_back(std::move(policy));
        }
    } catch (...) {
    }
    return result;
}

bool NotificationInboxStore::SavePolicy(const NotificationPolicy& policy) {
    if (policy.taskId.empty()) {
        return false;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    try {
        Init();
        SQLite::Database db(path_, SQLite::OPEN_READWRITE);
        db.setBusyTimeout(5000);
        SQLite::Statement statement(
            db,
            "INSERT INTO task_notification_policies("
            "task_id,enabled,channel_ids,min_level,cooldown_seconds,updated_at) "
            "VALUES(?,?,?,?,?,?) "
            "ON CONFLICT(task_id) DO UPDATE SET enabled=excluded.enabled,"
            "channel_ids=excluded.channel_ids,min_level=excluded.min_level,"
            "cooldown_seconds=excluded.cooldown_seconds,updated_at=excluded.updated_at");
        statement.bind(1, policy.taskId);
        statement.bind(2, policy.enabled ? 1 : 0);
        statement.bind(3, EncodeStrings(policy.channelIds));
        statement.bind(4, std::clamp(policy.minLevel, 1, 3));
        statement.bind(5, std::clamp(policy.cooldownSeconds, 0, 86400));
        statement.bind(6, util::GetMilliseconds());
        return statement.exec() > 0;
    } catch (...) {
        return false;
    }
}

bool NotificationInboxStore::DeletePolicy(const std::string& taskId) {
    if (taskId.empty()) {
        return false;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    try {
        Init();
        SQLite::Database db(path_, SQLite::OPEN_READWRITE);
        db.setBusyTimeout(5000);
        SQLite::Statement statement(db, "DELETE FROM task_notification_policies WHERE task_id=?");
        statement.bind(1, taskId);
        return statement.exec() > 0;
    } catch (...) {
        return false;
    }
}

bool NotificationInboxStore::GetPolicy(const std::string& taskId, NotificationPolicy& policy) const {
    if (taskId.empty()) {
        return false;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    try {
        Init();
        SQLite::Database db(path_, SQLite::OPEN_READONLY);
        db.setBusyTimeout(5000);
        SQLite::Statement query(db,
                                "SELECT task_id,enabled,channel_ids,min_level,cooldown_seconds,updated_at "
                                "FROM task_notification_policies WHERE task_id=?");
        query.bind(1, taskId);
        if (!query.executeStep()) {
            return false;
        }
        policy.taskId          = query.getColumn(0).getText();
        policy.enabled         = query.getColumn(1).getInt() != 0;
        policy.channelIds      = DecodeStrings(query.getColumn(2).getText());
        policy.minLevel        = query.getColumn(3).getInt();
        policy.cooldownSeconds = query.getColumn(4).getInt();
        policy.updatedAt       = query.getColumn(5).getInt64();
        return true;
    } catch (...) {
        return false;
    }
}

bool NotificationInboxStore::RecordDelivery(const NotificationDelivery& delivery) {
    if (delivery.eventId.empty() || delivery.channelId.empty()) {
        return false;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    try {
        Init();
        SQLite::Database db(path_, SQLite::OPEN_READWRITE);
        db.setBusyTimeout(5000);
        const auto now = util::GetMilliseconds();
        SQLite::Statement statement(
            db,
            "INSERT INTO notification_deliveries("
            "event_id,channel_id,channel_name,status,attempts,last_error,created_at,updated_at) "
            "VALUES(?,?,?,?,?,?,?,?) "
            "ON CONFLICT(event_id,channel_id) DO UPDATE SET status=excluded.status,"
            "attempts=excluded.attempts,last_error=excluded.last_error,updated_at=excluded.updated_at");
        statement.bind(1, delivery.eventId);
        statement.bind(2, delivery.channelId);
        statement.bind(3, delivery.channelName);
        statement.bind(4, delivery.status.empty() ? "pending" : delivery.status);
        statement.bind(5, delivery.attempts);
        statement.bind(6, delivery.lastError);
        statement.bind(7, delivery.createdAt > 0 ? delivery.createdAt : now);
        statement.bind(8, now);
        return statement.exec() > 0;
    } catch (...) {
        return false;
    }
}

NotificationDeliveryPage NotificationInboxStore::PageDeliveries(int page_num, int page_size,
                                                                const std::string& channel_id,
                                                                const std::string& status) const {
    NotificationDeliveryPage result;
    std::lock_guard<std::mutex> lock(mutex_);
    try {
        Init();
        SQLite::Database db(path_, SQLite::OPEN_READONLY);
        db.setBusyTimeout(5000);
        page_num          = std::clamp(page_num, 1, 100000);
        page_size         = std::clamp(page_size, 1, 200);
        std::string where = " WHERE 1=1";
        if (!channel_id.empty()) {
            where += " AND channel_id=?";
        }
        if (!status.empty()) {
            where += " AND status=?";
        }
        SQLite::Statement count(db, "SELECT COUNT(*) FROM notification_deliveries" + where);
        int bind_index = 1;
        if (!channel_id.empty()) {
            count.bind(bind_index++, channel_id);
        }
        if (!status.empty()) {
            count.bind(bind_index, status);
        }
        count.executeStep();
        result.total = count.getColumn(0).getInt64();

        SQLite::Statement stats(db, "SELECT status,COUNT(*) FROM notification_deliveries GROUP BY status");
        while (stats.executeStep()) {
            result.counts[stats.getColumn(0).getText()] = stats.getColumn(1).getInt64();
        }

        SQLite::Statement query(
            db,
            "SELECT id,event_id,channel_id,channel_name,status,attempts,last_error,created_at,updated_at "
            "FROM notification_deliveries" +
                where + " ORDER BY created_at DESC,id DESC LIMIT ? OFFSET ?");
        bind_index = 1;
        if (!channel_id.empty()) {
            query.bind(bind_index++, channel_id);
        }
        if (!status.empty()) {
            query.bind(bind_index++, status);
        }
        query.bind(bind_index++, page_size);
        query.bind(bind_index, (page_num - 1) * page_size);
        while (query.executeStep()) {
            NotificationDelivery row;
            row.id          = query.getColumn(0).getInt64();
            row.eventId     = query.getColumn(1).getText();
            row.channelId   = query.getColumn(2).getText();
            row.channelName = query.getColumn(3).getText();
            row.status      = query.getColumn(4).getText();
            row.attempts    = query.getColumn(5).getInt();
            row.lastError   = query.getColumn(6).getText();
            row.createdAt   = query.getColumn(7).getInt64();
            row.updatedAt   = query.getColumn(8).getInt64();
            result.rows.push_back(std::move(row));
        }
    } catch (...) {
    }
    return result;
}

bool NotificationInboxStore::HasSuccessfulDelivery(const std::string& event_id,
                                                   const std::string& channel_id) const {
    if (event_id.empty() || channel_id.empty()) {
        return false;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    try {
        Init();
        SQLite::Database db(path_, SQLite::OPEN_READONLY);
        db.setBusyTimeout(5000);
        SQLite::Statement query(
            db,
            "SELECT 1 FROM notification_deliveries "
            "WHERE event_id=? AND channel_id=? AND status='success' LIMIT 1");
        query.bind(1, event_id);
        query.bind(2, channel_id);
        return query.executeStep();
    } catch (...) {
        return false;
    }
}

std::vector<NotificationDailyStats> NotificationInboxStore::DailyStats(int days) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto window = MakeLocalDateWindow(days);
    std::map<std::string, NotificationDailyStats> by_date;
    for (const auto& date : window.dates) {
        by_date[date].date = date;
    }

    try {
        Init();
        SQLite::Database db(path_, SQLite::OPEN_READONLY);
        db.setBusyTimeout(5000);

        SQLite::Statement inbox(db,
                                "SELECT date(created_at/1000,'unixepoch','localtime'),COUNT(*) "
                                "FROM notification_inbox WHERE created_at>=? "
                                "GROUP BY date(created_at/1000,'unixepoch','localtime')");
        inbox.bind(1, window.start_ms);
        while (inbox.executeStep()) {
            const auto date = inbox.getColumn(0).getText();
            auto found      = by_date.find(date);
            if (found != by_date.end()) {
                found->second.inbox = inbox.getColumn(1).getInt64();
            }
        }

        SQLite::Statement deliveries(db,
                                     "SELECT date(created_at/1000,'unixepoch','localtime'),status,COUNT(*) "
                                     "FROM notification_deliveries WHERE created_at>=? "
                                     "GROUP BY date(created_at/1000,'unixepoch','localtime'),status");
        deliveries.bind(1, window.start_ms);
        while (deliveries.executeStep()) {
            const auto date          = deliveries.getColumn(0).getText();
            const std::string status = deliveries.getColumn(1).getString();
            auto found               = by_date.find(date);
            if (found == by_date.end()) {
                continue;
            }
            const auto count = deliveries.getColumn(2).getInt64();
            if (status == "success") {
                found->second.success = count;
            } else if (status == "failed") {
                found->second.failed = count;
            } else if (status == "pending") {
                found->second.pending = count;
            } else if (status == "retrying") {
                found->second.retrying = count;
            }
        }
    } catch (...) {
    }

    std::vector<NotificationDailyStats> result;
    result.reserve(window.dates.size());
    for (const auto& date : window.dates) {
        result.push_back(std::move(by_date[date]));
    }
    return result;
}

int64_t NotificationInboxStore::PruneDeliveries(int keep) {
    std::lock_guard<std::mutex> lock(mutex_);
    try {
        Init();
        SQLite::Database db(path_, SQLite::OPEN_READWRITE);
        db.setBusyTimeout(5000);
        SQLite::Statement statement(
            db,
            "DELETE FROM notification_deliveries WHERE id NOT IN ("
            "SELECT id FROM notification_deliveries ORDER BY created_at DESC,id DESC LIMIT ?)");
        statement.bind(1, std::max(keep, 100));
        return statement.exec();
    } catch (...) {
        return 0;
    }
}

}  // namespace cosmo::service
