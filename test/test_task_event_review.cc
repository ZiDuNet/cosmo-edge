#include <SQLiteCpp/SQLiteCpp.h>

#include "catch_amalgamated.hpp"
#include "db/TaskEventDao.h"

namespace cosmo::test {

namespace {

    cosmo::db::TaskEventData Event(const std::string& id) {
        cosmo::db::TaskEventData event;
        event.id        = id;
        event.timestamp = 1000;
        event.category  = "2";
        event.property  = "{}";
        return event;
    }

}  // namespace

TEST_CASE("TaskEventDao: review update roundtrip and filter", "[task-event-review]") {
    SQLite::Database db(":memory:", SQLite::OPEN_READWRITE | SQLite::OPEN_CREATE | SQLite::OPEN_FULLMUTEX);
    cosmo::db::TaskEventDao dao(db);
    dao.CreateTable();
    REQUIRE(dao.Insert(Event("event-a")));
    REQUIRE(dao.Insert(Event("event-b")));

    REQUIRE(dao.UpdateRecordReview("event-a", 2, "false alarm", "operator", 12345));

    cosmo::db::QueryTaskEventCondition by_id;
    by_id.id    = "event-a";
    auto result = dao.Query(by_id);
    REQUIRE(result.total_count == 1);
    REQUIRE(result.behavior_list.size() == 1);
    const auto& row = result.behavior_list.front();
    CHECK(row.review_status == 2);
    CHECK(row.review_note == "false alarm");
    CHECK(row.reviewed_by == "operator");
    CHECK(row.reviewed_at == 12345);

    cosmo::db::QueryTaskEventCondition pending;
    pending.review_status = 0;
    auto pending_rows     = dao.Query(pending);
    REQUIRE(pending_rows.total_count == 1);
    REQUIRE(pending_rows.behavior_list.size() == 1);
    CHECK(pending_rows.behavior_list.front().id == "event-b");

    cosmo::db::QueryTaskEventCondition false_positive;
    false_positive.review_status = 2;
    auto reviewed_rows           = dao.Query(false_positive);
    REQUIRE(reviewed_rows.behavior_list.size() == 1);
    CHECK(reviewed_rows.behavior_list.front().id == "event-a");
}

TEST_CASE("TaskEventDao: review columns migrate an existing event table", "[task-event-review]") {
    SQLite::Database db(":memory:", SQLite::OPEN_READWRITE | SQLite::OPEN_CREATE | SQLite::OPEN_FULLMUTEX);
    db.exec(
        "create table t_commonEvent ("
        "rec_id text primary key, category integer, algorithm_code text, create_time integer, "
        "camera_id text, camera_outid text, camera_name text, area_id text, area_name text, "
        "disk_id text, isreported integer, target_id text, pic_url text, fullpic_url text, "
        "originepic_url text, extraFiles text, property text, targets text, libPersionName text, "
        "libPersionNumber text, libFacesID text, video_flag integer, x integer, y integer, "
        "width integer, height integer, eventFrame integer, propStr text, propColor text, "
        "propRelatedColor text, propType text, propDirection text)");
    db.exec(
        "insert into t_commonEvent(rec_id, category, algorithm_code, create_time, property) "
        "values('legacy', 2, 'alg', 1000, '{}')");

    cosmo::db::TaskEventDao dao(db);
    REQUIRE_NOTHROW(dao.CreateTable());
    REQUIRE(dao.UpdateRecordReview("legacy", 1, "confirmed", "operator", 2000));

    cosmo::db::QueryTaskEventCondition condition;
    condition.id = "legacy";
    auto result  = dao.Query(condition);
    REQUIRE(result.behavior_list.size() == 1);
    CHECK(result.behavior_list.front().review_status == 1);
    CHECK(result.behavior_list.front().review_note == "confirmed");
}

}  // namespace cosmo::test
