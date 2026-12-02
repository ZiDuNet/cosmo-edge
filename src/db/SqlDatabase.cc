// SqlDatabase — SQLite/PostgreSQL implementation of the shared SQL interface.

#include "db/SqlDatabase.h"

#include <SQLiteCpp/SQLiteCpp.h>
#include <sqlite3.h>

#include <algorithm>
#include <chrono>
#include <cctype>
#include <cstdlib>
#include <iomanip>
#include <limits>
#include <mutex>
#include <sstream>
#include <type_traits>
#include <utility>

#if defined(COSMO_HAS_LIBPQ)
#include <libpq-fe.h>
#endif

namespace cosmo::db {
namespace {

    constexpr const char* kConfigTable          = "cosmo_config";
    constexpr const char* kAccountTable         = "cosmo_account";

    std::string Trim(std::string value) {
        const auto not_space = [](unsigned char c) { return std::isspace(c) == 0; };
        value.erase(value.begin(), std::find_if(value.begin(), value.end(), not_space));
        value.erase(std::find_if(value.rbegin(), value.rend(), not_space).base(), value.end());
        return value;
    }

    std::string Lower(std::string value) {
        std::transform(value.begin(), value.end(), value.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return value;
    }

    std::string EnvText(const char* name) {
        const char* value = std::getenv(name);
        return value == nullptr ? std::string{} : Trim(value);
    }

    int64_t NowMilliseconds() {
        return std::chrono::duration_cast<std::chrono::milliseconds>(
                   std::chrono::system_clock::now().time_since_epoch())
            .count();
    }

    template <typename... Ts>
    struct Overloaded : Ts... {
        using Ts::operator()...;
    };
    template <typename... Ts>
    Overloaded(Ts...) -> Overloaded<Ts...>;

    void BindSqliteParams(SQLite::Statement& statement, const std::vector<SqlValue>& params) {
        for (size_t i = 0; i < params.size(); ++i) {
            const int index = static_cast<int>(i) + 1;
            std::visit(
                Overloaded{
                    [&](std::nullptr_t) { statement.bind(index); },
                    [&](const std::string& value) { statement.bind(index, value); },
                    [&](int64_t value) { statement.bind(index, value); },
                    [&](double value) { statement.bind(index, value); },
                    [&](const std::vector<uint8_t>& value) {
                        const void* data = value.empty() ? static_cast<const void*>("") : value.data();
                        statement.bind(index, data, static_cast<int>(value.size()));
                    },
                },
                params[i]);
        }
    }

    class SqliteDatabase final : public SqlDatabase {
    public:
        SqliteDatabase(const std::string& path, bool create, bool read_only) {
            int flags = read_only ? SQLite::OPEN_READONLY : SQLite::OPEN_READWRITE;
            if (create && !read_only) {
                flags |= SQLite::OPEN_CREATE;
            }
            database_ = std::make_shared<SQLite::Database>(path, flags);
            database_->setBusyTimeout(5000);
        }

        void Exec(const std::string& sql) override {
            std::lock_guard<std::recursive_mutex> lock(mutex_);
            try {
                database_->exec(sql);
            } catch (const std::exception& error) {
                throw std::runtime_error(std::string("SQLite exec failed: ") + error.what());
            }
        }

        int64_t Execute(const std::string& sql, const std::vector<SqlValue>& params) override {
            std::lock_guard<std::recursive_mutex> lock(mutex_);
            try {
                SQLite::Statement statement(*database_, sql);
                BindSqliteParams(statement, params);
                return statement.exec();
            } catch (const std::exception& error) {
                throw std::runtime_error(std::string("SQLite execute failed: ") + error.what());
            }
        }

        std::vector<SqlRow> Query(const std::string& sql, const std::vector<SqlValue>& params) override {
            std::lock_guard<std::recursive_mutex> lock(mutex_);
            std::vector<SqlRow> rows;
            try {
                SQLite::Statement statement(*database_, sql);
                BindSqliteParams(statement, params);
                while (statement.executeStep()) {
                    SqlRow row;
                    row.values.reserve(static_cast<size_t>(statement.getColumnCount()));
                    for (int column_index = 0; column_index < statement.getColumnCount(); ++column_index) {
                        const auto column = statement.getColumn(column_index);
                        switch (column.getType()) {
                            case SQLITE_NULL:
                                row.values.emplace_back(nullptr);
                                break;
                            case SQLITE_INTEGER:
                                row.values.emplace_back(column.getInt64());
                                break;
                            case SQLITE_FLOAT:
                                row.values.emplace_back(column.getDouble());
                                break;
                            case SQLITE_BLOB: {
                                const auto* data = static_cast<const uint8_t*>(column.getBlob());
                                const int size   = column.getBytes();
                                std::vector<uint8_t> bytes;
                                if (data != nullptr && size > 0) {
                                    bytes.assign(data, data + size);
                                }
                                row.values.emplace_back(std::move(bytes));
                                break;
                            }
                            default:
                                row.values.emplace_back(column.getString());
                                break;
                        }
                    }
                    rows.push_back(std::move(row));
                }
            } catch (const std::exception& error) {
                throw std::runtime_error(std::string("SQLite query failed: ") + error.what());
            }
            return rows;
        }

        void RunInTransaction(const std::function<void()>& body) override {
            std::lock_guard<std::recursive_mutex> lock(mutex_);
            try {
                SQLite::Transaction transaction(*database_);
                body();
                transaction.commit();
            } catch (const std::exception& error) {
                throw std::runtime_error(std::string("SQLite transaction failed: ") + error.what());
            }
        }

        [[nodiscard]] bool IsPostgres() const override {
            return false;
        }

    private:
        std::shared_ptr<SQLite::Database> database_;
        std::recursive_mutex mutex_;
    };

#if defined(COSMO_HAS_LIBPQ)
    constexpr Oid kPgByteaOid = 17;

    std::string Sanitize(std::string message, const std::string& secret) {
        if (!secret.empty()) {
            size_t position = 0;
            while ((position = message.find(secret, position)) != std::string::npos) {
                message.replace(position, secret.size(), "***");
                position += 3;
            }
        }
        while (!message.empty() && (message.back() == '\n' || message.back() == '\r')) {
            message.pop_back();
        }
        return message;
    }

    std::string ResultError(PGresult* result, const std::string& secret) {
        std::string message;
        const char* state = result == nullptr ? nullptr : PQresultErrorField(result, PG_DIAG_SQLSTATE);
        const char* text  = result == nullptr ? nullptr : PQresultErrorMessage(result);
        if (state != nullptr) {
            message += "SQLSTATE ";
            message += state;
            message += ": ";
        }
        message += text == nullptr ? "unknown PostgreSQL error" : text;
        return Sanitize(message, secret);
    }

    std::string ConvertPlaceholders(const std::string& sql) {
        std::string converted;
        converted.reserve(sql.size() + 8);
        int parameter = 0;
        bool in_single = false;
        bool in_double = false;
        for (size_t i = 0; i < sql.size(); ++i) {
            const char current = sql[i];
            if (in_single) {
                converted += current;
                if (current == '\'') {
                    if (i + 1 < sql.size() && sql[i + 1] == '\'') {
                        converted += sql[++i];
                    } else {
                        in_single = false;
                    }
                }
            } else if (in_double) {
                converted += current;
                if (current == '"') {
                    if (i + 1 < sql.size() && sql[i + 1] == '"') {
                        converted += sql[++i];
                    } else {
                        in_double = false;
                    }
                }
            } else if (current == '\'') {
                in_single = true;
                converted += current;
            } else if (current == '"') {
                in_double = true;
                converted += current;
            } else if (current == '?') {
                converted += "$" + std::to_string(++parameter);
            } else {
                converted += current;
            }
        }
        return converted;
    }

    std::string QuoteIdentifier(PGconn* connection, const std::string& value) {
        char* quoted = PQescapeIdentifier(connection, value.c_str(), value.size());
        if (quoted == nullptr) {
            throw std::runtime_error("PostgreSQL could not quote the database identifier");
        }
        std::string result(quoted);
        PQfreemem(quoted);
        return result;
    }

    PGconn* ConnectTo(const PgConfig& config, const std::string& database, std::string& error) {
        const std::string port             = std::to_string(config.port);
        const std::string timeout          = std::to_string(config.connect_timeout_seconds);
        const char* keywords[] = {"host", "port", "dbname", "user", "password", "connect_timeout",
                                  "application_name", "client_encoding", nullptr};
        const char* values[] = {config.host.c_str(),
                                port.c_str(),
                                database.c_str(),
                                config.user.c_str(),
                                config.password.c_str(),
                                timeout.c_str(),
                                "cosmoedge",
                                "UTF8",
                                nullptr};
        PGconn* connection = PQconnectdbParams(keywords, values, 0);
        if (connection == nullptr) {
            error = "PQconnectdbParams returned null";
            return nullptr;
        }
        if (PQstatus(connection) != CONNECTION_OK) {
            error = Sanitize(PQerrorMessage(connection), config.password);
            PQfinish(connection);
            return nullptr;
        }
        return connection;
    }

    PGconn* ConnectCreatingDatabase(const PgConfig& config) {
        std::string target_error;
        if (PGconn* target = ConnectTo(config, config.dbname, target_error)) {
            return target;
        }

        std::string maintenance_error;
        PGconn* maintenance = ConnectTo(config, "postgres", maintenance_error);
        if (maintenance == nullptr) {
            maintenance = ConnectTo(config, "template1", maintenance_error);
        }
        if (maintenance == nullptr) {
            throw std::runtime_error("cannot connect to PostgreSQL target " + config.Target() +
                                     ": " + target_error + "; maintenance database failed: " +
                                     maintenance_error);
        }

        const char* exists_values[] = {config.dbname.c_str()};
        PGresult* exists =
            PQexecParams(maintenance, "SELECT 1 FROM pg_database WHERE datname=$1", 1, nullptr,
                         exists_values, nullptr, nullptr, 0);
        if (exists == nullptr || PQresultStatus(exists) != PGRES_TUPLES_OK) {
            const std::string error = ResultError(exists, config.password);
            if (exists != nullptr) {
                PQclear(exists);
            }
            PQfinish(maintenance);
            throw std::runtime_error("cannot inspect PostgreSQL databases: " + error);
        }
        const bool database_exists = PQntuples(exists) > 0;
        PQclear(exists);
        if (database_exists) {
            PQfinish(maintenance);
            throw std::runtime_error("cannot connect to PostgreSQL target " + config.Target() + ": " +
                                     target_error);
        }

        std::string create_error;
        try {
            const std::string create_sql =
                "CREATE DATABASE " + QuoteIdentifier(maintenance, config.dbname);
            PGresult* create = PQexec(maintenance, create_sql.c_str());
            if (create == nullptr || PQresultStatus(create) != PGRES_COMMAND_OK) {
                const char* state =
                    create == nullptr ? nullptr : PQresultErrorField(create, PG_DIAG_SQLSTATE);
                // 42P04 duplicate_database means another process won the race.
                if (state == nullptr || std::string(state) != "42P04") {
                    create_error = ResultError(create, config.password);
                }
            }
            if (create != nullptr) {
                PQclear(create);
            }
        } catch (...) {
            PQfinish(maintenance);
            throw;
        }
        PQfinish(maintenance);

        if (!create_error.empty()) {
            throw std::runtime_error("cannot create PostgreSQL database " + config.dbname + ": " +
                                     create_error);
        }

        std::string reconnect_error;
        PGconn* connection = ConnectTo(config, config.dbname, reconnect_error);
        if (connection == nullptr) {
            throw std::runtime_error("PostgreSQL database " + config.dbname +
                                     " was created but the connection failed: " + reconnect_error);
        }
        return connection;
    }

    std::vector<uint8_t> DecodeBytea(const char* data, int size) {
        if (size < 2 || data[0] != '\\' || data[1] != 'x') {
            const auto* begin = reinterpret_cast<const uint8_t*>(data);
            return std::vector<uint8_t>(begin, begin + std::max(size, 0));
        }
        std::vector<uint8_t> bytes;
        bytes.reserve(static_cast<size_t>(size - 2) / 2);
        const auto hex = [](char value) -> int {
            if (value >= '0' && value <= '9') {
                return value - '0';
            }
            if (value >= 'a' && value <= 'f') {
                return value - 'a' + 10;
            }
            if (value >= 'A' && value <= 'F') {
                return value - 'A' + 10;
            }
            return -1;
        };
        for (int i = 2; i + 1 < size; i += 2) {
            const int high = hex(data[i]);
            const int low  = hex(data[i + 1]);
            if (high < 0 || low < 0) {
                break;
            }
            bytes.push_back(static_cast<uint8_t>((high << 4) | low));
        }
        return bytes;
    }

    class PgDatabase final : public SqlDatabase {
    public:
        PgDatabase(PGconn* connection, std::string password)
            : connection_(connection), password_(std::move(password)) {}

        ~PgDatabase() override {
            if (connection_ != nullptr) {
                PQfinish(connection_);
            }
        }

        PgDatabase(const PgDatabase&)            = delete;
        PgDatabase& operator=(const PgDatabase&) = delete;

        void Exec(const std::string& sql) override {
            std::lock_guard<std::recursive_mutex> lock(mutex_);
            ExecUnlocked(sql);
        }

        int64_t Execute(const std::string& sql, const std::vector<SqlValue>& params) override {
            std::lock_guard<std::recursive_mutex> lock(mutex_);
            auto result = ExecParamsUnlocked(sql, params);
            const auto status = PQresultStatus(result.get());
            if (status != PGRES_COMMAND_OK && status != PGRES_TUPLES_OK) {
                throw std::runtime_error("PostgreSQL execute failed: " +
                                         ResultError(result.get(), password_));
            }
            const char* tuples = PQcmdTuples(result.get());
            if (tuples == nullptr || *tuples == '\0') {
                return 0;
            }
            try {
                return std::stoll(tuples);
            } catch (...) {
                return 0;
            }
        }

        std::vector<SqlRow> Query(const std::string& sql, const std::vector<SqlValue>& params) override {
            std::lock_guard<std::recursive_mutex> lock(mutex_);
            auto result = ExecParamsUnlocked(sql, params);
            if (PQresultStatus(result.get()) != PGRES_TUPLES_OK) {
                throw std::runtime_error("PostgreSQL query failed: " + ResultError(result.get(), password_));
            }
            const int rows    = PQntuples(result.get());
            const int columns = PQnfields(result.get());
            std::vector<SqlRow> output;
            output.reserve(static_cast<size_t>(std::max(rows, 0)));
            for (int row_index = 0; row_index < rows; ++row_index) {
                SqlRow row;
                row.values.reserve(static_cast<size_t>(std::max(columns, 0)));
                for (int column_index = 0; column_index < columns; ++column_index) {
                    if (PQgetisnull(result.get(), row_index, column_index) != 0) {
                        row.values.emplace_back(nullptr);
                        continue;
                    }
                    const char* data = PQgetvalue(result.get(), row_index, column_index);
                    const int size   = PQgetlength(result.get(), row_index, column_index);
                    const Oid type   = PQftype(result.get(), column_index);
                    if (type == kPgByteaOid) {
                        row.values.emplace_back(DecodeBytea(data, size));
                    } else if (type == 16) {
                        row.values.emplace_back(static_cast<int64_t>(size > 0 && data[0] == 't' ? 1 : 0));
                    } else if (type == 20 || type == 21 || type == 23 || type == 26) {
                        row.values.emplace_back(static_cast<int64_t>(std::stoll(std::string(data, size))));
                    } else if (type == 700 || type == 701 || type == 1700) {
                        row.values.emplace_back(std::stod(std::string(data, size)));
                    } else {
                        row.values.emplace_back(std::string(data, size));
                    }
                }
                output.push_back(std::move(row));
            }
            return output;
        }

        void RunInTransaction(const std::function<void()>& body) override {
            std::lock_guard<std::recursive_mutex> lock(mutex_);
            ExecUnlocked("BEGIN");
            try {
                body();
                ExecUnlocked("COMMIT");
            } catch (...) {
                try {
                    ExecUnlocked("ROLLBACK");
                } catch (...) {
                }
                throw;
            }
        }

        [[nodiscard]] bool IsPostgres() const override {
            return true;
        }

    private:
        using ResultPtr = std::unique_ptr<PGresult, decltype(&PQclear)>;

        void ExecUnlocked(const std::string& sql) {
            ResultPtr result(PQexec(connection_, sql.c_str()), &PQclear);
            const auto status = result == nullptr ? PGRES_FATAL_ERROR : PQresultStatus(result.get());
            if (status != PGRES_COMMAND_OK && status != PGRES_TUPLES_OK) {
                throw std::runtime_error("PostgreSQL command failed: " +
                                         ResultError(result.get(), password_));
            }
        }

        ResultPtr ExecParamsUnlocked(const std::string& sql, const std::vector<SqlValue>& params) {
            const std::string converted = ConvertPlaceholders(sql);
            std::vector<std::string> owned;
            std::vector<const char*> values(params.size(), nullptr);
            std::vector<int> lengths(params.size(), 0);
            std::vector<int> formats(params.size(), 0);
            std::vector<Oid> types(params.size(), 0);
            owned.reserve(params.size());

            for (size_t i = 0; i < params.size(); ++i) {
                std::visit(
                    Overloaded{
                        [&](std::nullptr_t) {},
                        [&](const std::string& value) { values[i] = value.c_str(); },
                        [&](int64_t value) {
                            owned.emplace_back(std::to_string(value));
                            values[i] = owned.back().c_str();
                        },
                        [&](double value) {
                            std::ostringstream stream;
                            stream << std::setprecision(std::numeric_limits<double>::max_digits10) << value;
                            owned.emplace_back(stream.str());
                            values[i] = owned.back().c_str();
                        },
                        [&](const std::vector<uint8_t>& value) {
                            static const char empty = '\0';
                            values[i]  = value.empty() ? &empty : reinterpret_cast<const char*>(value.data());
                            lengths[i] = static_cast<int>(value.size());
                            formats[i] = 1;
                            types[i]   = kPgByteaOid;
                        },
                    },
                    params[i]);
            }

            const int count = static_cast<int>(params.size());
            ResultPtr result(
                PQexecParams(connection_, converted.c_str(), count, count == 0 ? nullptr : types.data(),
                             count == 0 ? nullptr : values.data(), count == 0 ? nullptr : lengths.data(),
                             count == 0 ? nullptr : formats.data(), 0),
                &PQclear);
            if (result == nullptr) {
                throw std::runtime_error("PostgreSQL command failed: no result object");
            }
            return result;
        }

        PGconn* connection_{nullptr};
        std::string password_;
        std::recursive_mutex mutex_;
    };
#endif

}  // namespace

std::string SqlValueToString(const SqlValue& value) {
    return std::visit(
        Overloaded{
            [](std::nullptr_t) { return std::string{}; },
            [](const std::string& text) { return text; },
            [](int64_t number) { return std::to_string(number); },
            [](double number) {
                std::ostringstream stream;
                stream << std::setprecision(std::numeric_limits<double>::max_digits10) << number;
                return stream.str();
            },
            [](const std::vector<uint8_t>& bytes) {
                if (bytes.empty()) {
                    return std::string{};
                }
                return std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size());
            },
        },
        value);
}

int64_t SqlValueToInt64(const SqlValue& value) {
    if (const auto* number = std::get_if<int64_t>(&value)) {
        return *number;
    }
    if (const auto* number = std::get_if<double>(&value)) {
        return static_cast<int64_t>(*number);
    }
    if (std::holds_alternative<std::nullptr_t>(value)) {
        return 0;
    }
    const std::string text = Trim(SqlValueToString(value));
    try {
        size_t consumed = 0;
        const long long parsed = std::stoll(text, &consumed, 10);
        if (consumed != text.size()) {
            throw std::invalid_argument("trailing data");
        }
        return parsed;
    } catch (const std::exception&) {
        throw std::runtime_error("SQL value is not a valid integer");
    }
}

std::shared_ptr<SqlDatabase> OpenSqliteDatabase(const std::string& path, bool create, bool read_only) {
    return std::make_shared<SqliteDatabase>(path, create, read_only);
}

DbBackend ResolveDbBackend() {
    const std::string value = Lower(EnvText("COSMO_DB_BACKEND"));
    if (value.empty() || value == "sqlite" || value == "sqlite3") {
        return DbBackend::Sqlite;
    }
    if (value == "postgres" || value == "postgresql" || value == "pg") {
        return DbBackend::Postgres;
    }
    throw std::invalid_argument("COSMO_DB_BACKEND must be 'sqlite' or 'postgres', got '" + value + "'");
}

bool SqliteFallbackRequested() {
    const std::string value = Lower(EnvText("COSMO_DB_FALLBACK_SQLITE"));
    return value == "1" || value == "true" || value == "yes" || value == "on";
}

std::string PgConfig::Target() const {
    return user + "@" + host + ":" + std::to_string(port) + "/" + dbname;
}

PgConfig PgConfigFromEnv() {
    PgConfig config;
    if (const std::string value = EnvText("COSMO_PG_HOST"); !value.empty()) {
        config.host = value;
    }
    if (const std::string value = EnvText("COSMO_PG_DB"); !value.empty()) {
        config.dbname = value;
    }
    if (const std::string value = EnvText("COSMO_PG_USER"); !value.empty()) {
        config.user = value;
    }
    if (const std::string value = EnvText("COSMO_PG_PASSWORD"); !value.empty()) {
        config.password = value;
    }
    if (const std::string value = EnvText("COSMO_PG_PORT"); !value.empty()) {
        char* end             = nullptr;
        const long parsed     = std::strtol(value.c_str(), &end, 10);
        const bool fully_read = end != value.c_str() && *end == '\0';
        if (!fully_read || parsed <= 0 || parsed > 65535) {
            throw std::invalid_argument("COSMO_PG_PORT must be an integer in 1..65535");
        }
        config.port = static_cast<int>(parsed);
    }
    if (config.host.empty() || config.dbname.empty() || config.user.empty()) {
        throw std::invalid_argument("COSMO_PG_HOST, COSMO_PG_DB and COSMO_PG_USER must not be empty");
    }
    return config;
}

void EnsureSqlSchema(SqlDatabase& database) {
    database.Exec(std::string("CREATE TABLE IF NOT EXISTS ") + kConfigTable +
                  " (config_key TEXT PRIMARY KEY, config_value TEXT NOT NULL, updated_ms BIGINT NOT NULL)");
    database.Exec(std::string("CREATE TABLE IF NOT EXISTS ") + kAccountTable +
                  " (user_name TEXT PRIMARY KEY, password_hash TEXT NOT NULL, role TEXT NOT NULL,"
                  " updated_ms BIGINT NOT NULL)");
    database.Exec(
        "CREATE TABLE IF NOT EXISTS cosmo_schema (component TEXT PRIMARY KEY, version BIGINT NOT NULL)");
    database.Execute(
        "INSERT INTO cosmo_schema(component, version) VALUES(?,?) "
        "ON CONFLICT(component) DO UPDATE SET version=excluded.version",
        {std::string("core"), int64_t{1}});
}

std::shared_ptr<SqlDatabase> OpenPostgresDatabase(const PgConfig& config) {
#if defined(COSMO_HAS_LIBPQ)
    PGconn* connection = ConnectCreatingDatabase(config);
    auto database      = std::make_shared<PgDatabase>(connection, config.password);
    EnsureSqlSchema(*database);
    return database;
#else
    (void)config;
    throw std::runtime_error(
        "PostgreSQL support was not built: libpq development files were not found at configure time");
#endif
}

PgRuntime& PgRuntime::Instance() {
    static PgRuntime runtime;
    return runtime;
}

void PgRuntime::Configure(const PgConfig& config) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (database_) {
        return;
    }
    database_ = OpenPostgresDatabase(config);
}

void PgRuntime::Reset() {
    std::lock_guard<std::mutex> lock(mutex_);
    database_.reset();
}

bool PgRuntime::Enabled() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return database_ != nullptr;
}

std::shared_ptr<SqlDatabase> PgRuntime::Snapshot() const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!database_) {
        throw std::runtime_error("PostgreSQL backend is not active");
    }
    return database_;
}

std::optional<std::string> PgRuntime::LoadConfig(const std::string& key) const {
    const auto database = Snapshot();
    const auto rows     = database->Query(
        std::string("SELECT config_value FROM ") + kConfigTable + " WHERE config_key=?", {key});
    if (rows.empty() || rows.front().values.empty()) {
        return std::nullopt;
    }
    return SqlValueToString(rows.front().values.front());
}

void PgRuntime::SaveConfig(const std::string& key, const std::string& value) const {
    const auto database = Snapshot();
    database->Execute(std::string("INSERT INTO ") + kConfigTable +
                          "(config_key,config_value,updated_ms) VALUES(?,?,?) "
                          "ON CONFLICT(config_key) DO UPDATE SET "
                          "config_value=excluded.config_value, updated_ms=excluded.updated_ms",
                      {key, value, NowMilliseconds()});
}

std::vector<PgAccount> PgRuntime::LoadAccounts() const {
    const auto database = Snapshot();
    const auto rows =
        database->Query(std::string("SELECT user_name,password_hash,role FROM ") + kAccountTable +
                        " ORDER BY user_name");
    std::vector<PgAccount> accounts;
    accounts.reserve(rows.size());
    for (const auto& row : rows) {
        if (row.values.size() < 3) {
            continue;
        }
        accounts.push_back({SqlValueToString(row.values[0]), SqlValueToString(row.values[1]),
                            SqlValueToString(row.values[2])});
    }
    return accounts;
}

void PgRuntime::ReplaceAccounts(const std::vector<PgAccount>& accounts) const {
    const auto database = Snapshot();
    database->RunInTransaction([&] {
        database->Execute(std::string("DELETE FROM ") + kAccountTable);
        for (const auto& account : accounts) {
            database->Execute(std::string("INSERT INTO ") + kAccountTable +
                                  "(user_name,password_hash,role,updated_ms) VALUES(?,?,?,?)",
                              {account.user, account.password_hash, account.role, NowMilliseconds()});
        }
    });
}

}  // namespace cosmo::db
