// DbServiceImpl — Db Service Impl implementation.

#include "service/infra/impl/DbServiceImpl.h"

#include <SQLiteCpp/SQLiteCpp.h>

#include <stdexcept>

#include "db/ArticlesReidDao.h"
#include "db/PersonDao.h"
#include "db/PersonRecogDao.h"
#include "db/SqlDatabase.h"
#include "service/detail/ServiceRegistry.h"
#include "util/Log.h"
#include "util/PathUtil.h"

namespace cosmo::service {

DbServiceImpl::DbServiceImpl() {
    const auto backend = cosmo::db::ResolveDbBackend();
    if (backend == cosmo::db::DbBackend::Postgres) {
        try {
            const auto config = cosmo::db::PgConfigFromEnv();
            cosmo::db::PgRuntime::Instance().Configure(config);
            LOG_INFO("PostgreSQL backend active for authentication and management configuration: {}",
                     config.Target());
        } catch (const std::exception& error) {
            if (!cosmo::db::SqliteFallbackRequested()) {
                throw std::runtime_error(std::string("COSMO_DB_BACKEND=postgres initialization failed: ") +
                                         error.what());
            }
            LOG_ERRO("PostgreSQL backend unavailable; continuing with SQLite because "
                     "COSMO_DB_FALLBACK_SQLITE=1: {}",
                     error.what());
        }
    } else {
        cosmo::db::PgRuntime::Instance().Reset();
    }

    auto dbFileName = cosmo::path::GetDbPath() + "/ied.db";

    sql_db_ = std::make_shared<SQLite::Database>(
        dbFileName, SQLite::OPEN_READWRITE | SQLite::OPEN_CREATE | SQLite::OPEN_FULLMUTEX);

    sql_db_->setBusyTimeout(5000);

    if (cosmo::db::PgRuntime::Instance().Enabled()) {
        LOG_WARN("Authentication and management state use PostgreSQL; DAO tables for face, body, things, "
                 "events, passenger flow and visual audit remain on SQLite at {} until the DAO layer is "
                 "migrated",
                 dbFileName);
    }
}

DbServiceImpl::~DbServiceImpl() {
    LOG_INFO("{}", "DbServiceImpl Delete");
}

void DbServiceImpl::Init() {
    cosmo::db::PersonDao(*sql_db_).CreateTable();
    cosmo::db::PersonRecogDao(*sql_db_).CreateTable();
    cosmo::db::ArticlesReidDao(*sql_db_).CreateTable();
}

std::shared_ptr<SQLite::Database> DbServiceImpl::GetDb() {
    return sql_db_;
}

}  // namespace cosmo::service
