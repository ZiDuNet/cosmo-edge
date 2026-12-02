/// @file SqlDatabase.h
/// @brief Small SQL execution abstraction shared by the SQLite and PostgreSQL
///        configuration/account stores.
///
/// The existing DAO layer is intentionally left on SQLite for now. This
/// interface covers the portable subset used by authentication and management
/// state so those records can be moved to PostgreSQL without changing the
/// default SQLite behaviour.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <variant>
#include <vector>

namespace cosmo::db {

/// A dynamically typed SQL value. BLOBs use the byte vector alternative.
using SqlValue = std::variant<std::nullptr_t, std::string, int64_t, double, std::vector<uint8_t>>;

/// One result row. Values are positional and preserve the SELECT order.
struct SqlRow {
    std::vector<SqlValue> values;

    [[nodiscard]] bool Empty() const {
        return values.empty();
    }
};

/// Minimal database interface used by backend-neutral stores.
///
/// SQL text uses `?` positional placeholders. The SQLite implementation passes
/// them through; the PostgreSQL implementation converts them to `$1`, `$2`, ...
/// Statements must otherwise stay inside the SQLite/PostgreSQL common subset.
class SqlDatabase {
public:
    virtual ~SqlDatabase() = default;

    /// Execute one or more statements without parameters.
    virtual void Exec(const std::string& sql) = 0;

    /// Execute a parameterized statement and return the affected row count.
    virtual int64_t Execute(const std::string& sql, const std::vector<SqlValue>& params = {}) = 0;

    /// Execute a parameterized query and materialize all rows.
    virtual std::vector<SqlRow> Query(const std::string& sql, const std::vector<SqlValue>& params = {}) = 0;

    /// Run @p body atomically. The implementation serializes the transaction
    /// against other users of the same connection.
    virtual void RunInTransaction(const std::function<void()>& body) = 0;

    [[nodiscard]] virtual bool IsPostgres() const = 0;
};

/// Open a SQLite database through the shared interface.
/// @param path   Database path, or ":memory:".
/// @param create Create the file when missing.
/// @param read_only Open read-only.
std::shared_ptr<SqlDatabase> OpenSqliteDatabase(const std::string& path, bool create, bool read_only = false);

/// Selected application database backend.
enum class DbBackend { Sqlite, Postgres };

/// Resolve COSMO_DB_BACKEND. Unset/empty selects SQLite. Unknown values throw
/// std::invalid_argument instead of silently selecting SQLite.
DbBackend ResolveDbBackend();

/// True when COSMO_DB_FALLBACK_SQLITE=1. This only permits falling back during
/// startup; a running PostgreSQL backend is never silently replaced.
bool SqliteFallbackRequested();

/// PostgreSQL connection settings. Defaults match the documented development
/// endpoint: 127.0.0.1:5432/yolo, user yolo, password yolo.
struct PgConfig {
    std::string host{"127.0.0.1"};
    int port{5432};
    std::string dbname{"yolo"};
    std::string user{"yolo"};
    std::string password{"yolo"};
    int connect_timeout_seconds{5};

    /// Non-secret target description for logs and errors.
    [[nodiscard]] std::string Target() const;
};

/// Read COSMO_PG_HOST/PORT/DB/USER/PASSWORD. Invalid values throw
/// std::invalid_argument. The password is never included in error text.
PgConfig PgConfigFromEnv();

/// An account row stored in PostgreSQL.
struct PgAccount {
    std::string user;
    std::string password_hash;
    std::string role;
};

/// Connect to PostgreSQL, creating the target database and the backend schema
/// when they do not exist. Throws std::runtime_error with a sanitized message.
std::shared_ptr<SqlDatabase> OpenPostgresDatabase(const PgConfig& config);

/// Install the portable configuration/account schema on an open database.
/// Exposed so the SQLite implementation can be verified against the same DDL.
void EnsureSqlSchema(SqlDatabase& database);

/// Process-wide PostgreSQL connection used by the auth and management stores.
///
/// Configure() is called once during DbServiceImpl construction, before those
/// services are registered. Calls are serialized on the underlying connection.
class PgRuntime {
public:
    static PgRuntime& Instance();

    /// Connect and install the schema. Idempotent while already configured.
    void Configure(const PgConfig& config);

    /// Drop the current connection. Intended for tests and orderly shutdown.
    void Reset();

    [[nodiscard]] bool Enabled() const;

    [[nodiscard]] std::optional<std::string> LoadConfig(const std::string& key) const;
    void SaveConfig(const std::string& key, const std::string& value) const;

    [[nodiscard]] std::vector<PgAccount> LoadAccounts() const;
    void ReplaceAccounts(const std::vector<PgAccount>& accounts) const;

private:
    PgRuntime() = default;
    ~PgRuntime() = default;
    PgRuntime(const PgRuntime&)            = delete;
    PgRuntime& operator=(const PgRuntime&) = delete;

    [[nodiscard]] std::shared_ptr<SqlDatabase> Snapshot() const;

    mutable std::mutex mutex_;
    std::shared_ptr<SqlDatabase> database_;
};

/// Convert a value to text. NULL becomes an empty string.
std::string SqlValueToString(const SqlValue& value);

/// Convert a value to int64. Throws std::runtime_error when the text is not a
/// valid integer.
int64_t SqlValueToInt64(const SqlValue& value);

}  // namespace cosmo::db
