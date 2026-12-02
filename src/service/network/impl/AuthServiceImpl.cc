// AuthService — authentication logic (login, token, password).
// Migrated from the former AuthorManager singleton.

#include "service/network/impl/AuthServiceImpl.h"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <stdexcept>

#include "db/SqlDatabase.h"
#include "service/detail/ServiceRegistry.h"
#include "util/CipherUtil.h"
#include "util/JsonStructUtil.h"
#include "util/Log.h"
#include "util/PathUtil.h"
#include "util/StringUtil.h"
#include "util/UuidUtil.h"

namespace chrono = std::chrono;

namespace cosmo::service {
namespace {

constexpr int64_t kDefaultTokenTtlSeconds = 30LL * 24LL * 60LL * 60LL;
constexpr int64_t kMinTokenTtlSeconds     = 300;
constexpr int64_t kMaxTokenTtlSeconds     = 365LL * 24LL * 60LL * 60LL;
constexpr int64_t kSessionSaveIntervalMs  = 5LL * 60LL * 1000LL;

bool IsValidRole(const std::string& role) {
    return role == "admin" || role == "operator" || role == "readonly";
}

}  // namespace

// ── Construction ──

AuthServiceImpl::AuthServiceImpl() {
    Load();

    if (user_passwd_.empty()) {
        std::lock_guard<std::shared_mutex> lock(mtx_);
        user_passwd_["admin"] = kDefaultAdminPasswordHash;
        user_role_["admin"]   = "admin";
        if (!Save() && db::PgRuntime::Instance().Enabled()) {
            throw std::runtime_error("failed to initialize the default account in PostgreSQL");
        }
    } else {
        std::lock_guard<std::shared_mutex> lock(mtx_);
        bool changed = false;
        for (const auto& [user, hash] : user_passwd_) {
            (void)hash;
            if (user_role_.find(user) == user_role_.end()) {
                user_role_[user] = "admin";
                changed          = true;
            }
        }
        if (changed) {
            if (!Save() && db::PgRuntime::Instance().Enabled()) {
                throw std::runtime_error("failed to persist account roles in PostgreSQL");
            }
        }
    }

    LoadSessions();
}

// ── Persistence ──

void AuthServiceImpl::Load() {
    if (db::PgRuntime::Instance().Enabled()) {
        std::vector<db::PgAccount> accounts;
        try {
            accounts = db::PgRuntime::Instance().LoadAccounts();
        } catch (const std::exception& error) {
            throw std::runtime_error(std::string("failed to load accounts from PostgreSQL: ") +
                                     error.what());
        }

        std::lock_guard<std::shared_mutex> lock(mtx_);
        user_passwd_.clear();
        user_role_.clear();
        token_user_.clear();
        token_expiry_.clear();
        for (auto& account : accounts) {
            user_passwd_[account.user] = std::move(account.password_hash);
            user_role_[account.user]   = std::move(account.role);
        }
        return;
    }

    PersistData data;
    auto cfg_path = (std::filesystem::path(cosmo::path::GetCfgPath()) / config_name_).string();
    if (!util::LoadStructFromJsonFile(cfg_path, data)) {
        LOG_WARN("Failed to load auth config from {}", cfg_path);
    }

    std::lock_guard<std::shared_mutex> lock(mtx_);
    user_passwd_ = std::move(data.userPasswd);
    user_role_   = std::move(data.userRole);
    token_user_.clear();
    token_expiry_.clear();

    // Rewrite legacy files that embedded session tokens in the account file.
    // Sessions now live in a separate, owner-only file.
    if (data.had_legacy_token) {
        Save();
    }
}

void AuthServiceImpl::LoadSessions() {
    auto path = (std::filesystem::path(cosmo::path::GetCfgPath()) / sessions_name_).string();
    if (!std::filesystem::exists(path)) {
        return;
    }

    PersistSessions data;
    if (!util::LoadStructFromJsonFile(path, data)) {
        LOG_WARN("Failed to restore auth sessions from {}", path);
        return;
    }

    const auto now_ms = NowMs();
    const auto ttl_ms = TokenTtlSeconds() * 1000LL;
    std::lock_guard<std::shared_mutex> lock(mtx_);
    token_user_.clear();
    token_expiry_.clear();

    size_t restored = 0;
    bool changed     = false;
    for (const auto& session : data.sessions) {
        if (session.token.empty() || session.userName.empty() ||
            user_passwd_.find(session.userName) == user_passwd_.end() ||
            session.expiresAtMs <= now_ms) {
            changed = true;
            continue;
        }
        if (token_user_.size() >= kMaxTokenCount) {
            changed = true;
            break;
        }
        if (token_user_.find(session.token) != token_user_.end()) {
            changed = true;
            continue;
        }

        TokenEntry entry;
        entry.userName    = session.userName;
        entry.createdAtMs = session.createdAtMs > 0 ? session.createdAtMs : now_ms;
        entry.expiresAtMs =
            std::min<int64_t>(session.expiresAtMs, now_ms + ttl_ms);
        if (entry.expiresAtMs <= now_ms) {
            changed = true;
            continue;
        }
        token_expiry_.emplace(entry.expiresAtMs, session.token);
        token_user_.emplace(session.token, std::move(entry));
        ++restored;
    }

    PurgeExpiredTokens(now_ms);
    if (changed) {
        SaveSessionsLocked();
    }
    LOG_INFO("Restored {} persisted login session(s)", restored);
}

bool AuthServiceImpl::Save() {
    if (db::PgRuntime::Instance().Enabled()) {
        std::vector<db::PgAccount> accounts;
        accounts.reserve(user_passwd_.size());
        for (const auto& [user, password_hash] : user_passwd_) {
            const auto role = user_role_.find(user);
            accounts.push_back(
                {user, password_hash, role == user_role_.end() ? "readonly" : role->second});
        }
        try {
            db::PgRuntime::Instance().ReplaceAccounts(accounts);
            return true;
        } catch (const std::exception& error) {
            LOG_ERRO("Failed to save auth accounts to PostgreSQL: {}", error.what());
            return false;
        }
    }

    PersistData data;
    data.userPasswd = user_passwd_;
    data.userRole   = user_role_;

    auto path = (std::filesystem::path(cosmo::path::GetCfgPath()) / config_name_).string();
    if (!cosmo::util::SaveStructToJsonFile(path, data)) {
        LOG_WARN("Failed to save auth config to {}", path);
        return false;
    }
    return true;
}

bool AuthServiceImpl::SaveSessionsLocked() {
    PersistSessions data;
    data.sessions.reserve(token_user_.size());
    for (const auto& [token, entry] : token_user_) {
        data.sessions.push_back({token, entry.userName, entry.createdAtMs, entry.expiresAtMs});
    }

    auto path = (std::filesystem::path(cosmo::path::GetCfgPath()) / sessions_name_).string();
    if (!cosmo::util::SaveStructToJsonFile(path, data)) {
        LOG_WARN("Failed to save auth sessions to {}", path);
        return false;
    }

    std::error_code ec;
    std::filesystem::permissions(
        path, std::filesystem::perms::owner_read | std::filesystem::perms::owner_write,
        std::filesystem::perm_options::replace, ec);
    last_session_save_ms_ = NowMs();
    return true;
}

// ── Token helpers (caller must hold mtx_) ──

std::string AuthServiceImpl::CreateToken(const std::string& userName) {
    auto token = cosmo::util::GenerateUUID();
    const auto now_ms    = NowMs();
    const auto expires_ms = now_ms + TokenTtlSeconds() * 1000LL;
    token_user_.insert({token, {userName, now_ms, expires_ms}});
    token_expiry_.emplace(expires_ms, token);
    return token;
}

bool AuthServiceImpl::PurgeExpiredTokens(int64_t now_ms) {
    bool removed = false;
    auto it      = token_expiry_.begin();
    while (it != token_expiry_.end() && it->first <= now_ms) {
        token_user_.erase(it->second);
        it = token_expiry_.erase(it);
        removed = true;
    }
    return removed;
}

void AuthServiceImpl::RevokeUserTokens(const std::string& user_name) {
    for (auto token_it = token_user_.begin(); token_it != token_user_.end();) {
        if (token_it->second.userName != user_name) {
            ++token_it;
            continue;
        }

        const auto token = token_it->first;
        for (auto time_it = token_expiry_.begin(); time_it != token_expiry_.end();) {
            if (time_it->second == token) {
                time_it = token_expiry_.erase(time_it);
            } else {
                ++time_it;
            }
        }
        token_it = token_user_.erase(token_it);
    }
}

std::string AuthServiceImpl::FindUserByToken(const std::string& token) const {
    auto it = token_user_.find(token);
    return (it != token_user_.end()) ? it->second.userName : std::string{};
}

int64_t AuthServiceImpl::NowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

int64_t AuthServiceImpl::TokenTtlSeconds() {
    const char* raw = std::getenv("COSMO_AUTH_TOKEN_TTL_SECONDS");
    if (raw == nullptr || raw[0] == '\0') {
        return kDefaultTokenTtlSeconds;
    }

    try {
        const auto parsed = std::stoll(raw);
        return std::clamp<int64_t>(parsed, kMinTokenTtlSeconds, kMaxTokenTtlSeconds);
    } catch (const std::exception&) {
        return kDefaultTokenTtlSeconds;
    }
}

// ── IAuthService ──

std::pair<std::string, cosmo::util::ErrorEnum> AuthServiceImpl::Login(const std::string& user,
                                                                      const std::string& passwdMd5) {
    std::lock_guard<std::shared_mutex> lock(mtx_);

    auto it = user_passwd_.find(user);
    if (it == user_passwd_.end() || it->second != cosmo::util::ToUpper(passwdMd5)) {
        return {{}, cosmo::util::ErrorEnum::LoginFailed};
    }

    if (token_user_.size() >= kMaxTokenCount) {
        PurgeExpiredTokens(NowMs());
        if (token_user_.size() >= kMaxTokenCount) {
            return {{}, cosmo::util::ErrorEnum::LoginFrequence};
        }
    }

    auto token = CreateToken(user);
    SaveSessionsLocked();
    return {token, cosmo::util::ErrorEnum::Success};
}

cosmo::util::ErrorEnum AuthServiceImpl::ChangePasswd(const std::string& token,
                                                     const std::string& passwdMd5Old,
                                                     const std::string& passwdMd5New) {
    std::lock_guard<std::shared_mutex> lock(mtx_);

    auto user = FindUserByToken(token);
    if (user.empty()) {
        return cosmo::util::ErrorEnum::NotLogin;
    }

    auto it = user_passwd_.find(user);
    if (it == user_passwd_.end() || it->second != cosmo::util::ToUpper(passwdMd5Old)) {
        return cosmo::util::ErrorEnum::OldPasswdWrong;
    }

    const auto old_password = it->second;
    it->second              = cosmo::util::ToUpper(passwdMd5New);
    if (!Save()) {
        it->second = old_password;
        return cosmo::util::ErrorEnum::FileOpenFailed;
    }

    RevokeUserTokens(user);
    SaveSessionsLocked();
    return cosmo::util::ErrorEnum::Success;
}

bool AuthServiceImpl::IsValidToken(const std::string& token) {
    std::string principal;
    return ResolvePrincipal(token, principal);
}

bool AuthServiceImpl::ResolveSession(const std::string& token, std::string& principal, std::string& role) {
    role.clear();
    if (!ResolvePrincipal(token, principal)) {
        return false;
    }
    std::shared_lock<std::shared_mutex> lock(mtx_);
    auto it = user_role_.find(principal);
    role    = (it == user_role_.end() || !IsValidRole(it->second)) ? "readonly" : it->second;
    return true;
}

std::string AuthServiceImpl::RoleOf(const std::string& user) const {
    std::shared_lock<std::shared_mutex> lock(mtx_);
    auto it = user_role_.find(user);
    return (it == user_role_.end() || !IsValidRole(it->second)) ? "readonly" : it->second;
}

std::vector<IAuthService::UserInfo> AuthServiceImpl::ListUsers() const {
    std::shared_lock<std::shared_mutex> lock(mtx_);
    std::vector<UserInfo> users;
    users.reserve(user_passwd_.size());
    for (const auto& [user, hash] : user_passwd_) {
        (void)hash;
        auto it = user_role_.find(user);
        users.push_back({user, (it == user_role_.end() || !IsValidRole(it->second)) ? "readonly"
                                                                                    : it->second});
    }
    return users;
}

cosmo::util::ErrorEnum AuthServiceImpl::UpsertUser(const std::string& user,
                                                   const std::string& passwdMd5,
                                                   const std::string& role) {
    if (user.empty() || user.size() > 64 || !IsValidRole(role)) {
        return cosmo::util::ErrorEnum::InvalidParam;
    }
    if (passwdMd5.empty() && user_passwd_.find(user) == user_passwd_.end()) {
        return cosmo::util::ErrorEnum::MandatoryParamMiss;
    }

    std::lock_guard<std::shared_mutex> lock(mtx_);
    const bool creates = user_passwd_.find(user) == user_passwd_.end();
    if (creates) {
        user_passwd_[user] = cosmo::util::ToUpper(passwdMd5);
    } else if (!passwdMd5.empty()) {
        user_passwd_[user] = cosmo::util::ToUpper(passwdMd5);
    }
    user_role_[user] = role;
    if (!Save()) {
        return cosmo::util::ErrorEnum::FileOpenFailed;
    }
    if (!passwdMd5.empty()) {
        RevokeUserTokens(user);
        SaveSessionsLocked();
    }
    return cosmo::util::ErrorEnum::Success;
}

cosmo::util::ErrorEnum AuthServiceImpl::DeleteUser(const std::string& user) {
    std::lock_guard<std::shared_mutex> lock(mtx_);
    auto it = user_passwd_.find(user);
    if (it == user_passwd_.end()) {
        return cosmo::util::ErrorEnum::IDNotExist;
    }
    const auto role_it = user_role_.find(user);
    const bool is_admin = role_it != user_role_.end() && role_it->second == "admin";
    if (is_admin) {
        int admins = 0;
        for (const auto& [name, role] : user_role_) {
            if (role == "admin" && user_passwd_.find(name) != user_passwd_.end()) {
                ++admins;
            }
        }
        if (admins <= 1) {
            return cosmo::util::ErrorEnum::DefaultCantBeDelete;
        }
    }
    user_passwd_.erase(it);
    user_role_.erase(user);
    RevokeUserTokens(user);
    if (!Save()) {
        return cosmo::util::ErrorEnum::FileOpenFailed;
    }
    SaveSessionsLocked();
    return cosmo::util::ErrorEnum::Success;
}

bool AuthServiceImpl::ResolvePrincipal(const std::string& token, std::string& principal) {
    principal.clear();
    const auto now_ms = NowMs();
    std::lock_guard<std::shared_mutex> lock(mtx_);

    PurgeExpiredTokens(now_ms);

    auto it = token_user_.find(token);
    if (it == token_user_.end() || it->second.expiresAtMs <= now_ms) {
        return false;
    }

    // Sliding expiry: remove the old expiry index entry precisely, then renew.
    auto [range_begin, range_end] = token_expiry_.equal_range(it->second.expiresAtMs);
    for (auto time_it = range_begin; time_it != range_end; ++time_it) {
        if (time_it->second == token) {
            token_expiry_.erase(time_it);
            break;
        }
    }
    TokenEntry& entry  = it->second;
    entry.expiresAtMs  = now_ms + TokenTtlSeconds() * 1000LL;
    token_expiry_.emplace(entry.expiresAtMs, token);
    principal = entry.userName;

    // Persist the refreshed expiry at a bounded rate instead of writing on
    // every authenticated request.
    if (now_ms - last_session_save_ms_ >= kSessionSaveIntervalMs) {
        SaveSessionsLocked();
    }
    return true;
}

bool AuthServiceImpl::IsDefaultPassword() const {
    std::shared_lock<std::shared_mutex> lock(mtx_);
    for (const auto& [user, hash] : user_passwd_) {
        if (hash == kDefaultAdminPasswordHash) {
            return true;
        }
    }
    return false;
}

}  // namespace cosmo::service

#include <nlohmann/json.hpp>

#include "util/LimitedTypeJson.h"

// Auto-generated JSON serialization
namespace cosmo::service {
void to_json(nlohmann::json& j, const AuthServiceImpl::PersistData& v) {
    j["userPasswd"] = v.userPasswd;
    j["userRole"]   = v.userRole;
}

void from_json(const nlohmann::json& j, AuthServiceImpl::PersistData& v) {
    v.had_legacy_token = j.contains("token");
    if (j.contains("userPasswd") && !j["userPasswd"].is_null())
        j.at("userPasswd").get_to(v.userPasswd);
    if (j.contains("userRole") && !j["userRole"].is_null())
        j.at("userRole").get_to(v.userRole);
}

void to_json(nlohmann::json& j, const AuthServiceImpl::PersistSession& v) {
    j["token"]       = v.token;
    j["user"]        = v.userName;
    j["createdAtMs"] = v.createdAtMs;
    j["expiresAtMs"] = v.expiresAtMs;
}

void from_json(const nlohmann::json& j, AuthServiceImpl::PersistSession& v) {
    if (j.contains("token") && !j["token"].is_null())
        j.at("token").get_to(v.token);
    if (j.contains("user") && !j["user"].is_null())
        j.at("user").get_to(v.userName);
    if (j.contains("createdAtMs") && !j["createdAtMs"].is_null())
        j.at("createdAtMs").get_to(v.createdAtMs);
    if (j.contains("expiresAtMs") && !j["expiresAtMs"].is_null())
        j.at("expiresAtMs").get_to(v.expiresAtMs);
}

void to_json(nlohmann::json& j, const AuthServiceImpl::PersistSessions& v) {
    j["sessions"] = v.sessions;
}

void from_json(const nlohmann::json& j, AuthServiceImpl::PersistSessions& v) {
    if (j.contains("sessions") && !j["sessions"].is_null()) {
        j.at("sessions").get_to(v.sessions);
    }
}

}  // namespace cosmo::service
