// AuthService — owns authentication state directly (user/password, tokens).
// Persistence via a lightweight AuthPersistData struct (nlohmann/json).

#pragma once

#include <chrono>
#include <cstdint>
#include <map>
#include <nlohmann/json_fwd.hpp>
#include <shared_mutex>
#include <string>
#include <vector>

#include "service/network/IAuthService.h"

namespace cosmo::service {

class AuthServiceImpl : public IAuthService {
public:
    AuthServiceImpl();
    ~AuthServiceImpl() override = default;

    // ── IAuthService ──
    std::pair<std::string, cosmo::util::ErrorEnum> Login(const std::string& user,
                                                         const std::string& passwdMd5) override;
    cosmo::util::ErrorEnum ChangePasswd(const std::string& token, const std::string& passwdMd5Old,
                                        const std::string& passwdMd5New) override;
    bool IsValidToken(const std::string& token) override;
    bool ResolvePrincipal(const std::string& token, std::string& principal) override;
    bool ResolveSession(const std::string& token, std::string& principal, std::string& role) override;
    std::string RoleOf(const std::string& user) const override;
    std::vector<UserInfo> ListUsers() const override;
    cosmo::util::ErrorEnum UpsertUser(const std::string& user, const std::string& passwdMd5,
                                      const std::string& role) override;
    cosmo::util::ErrorEnum DeleteUser(const std::string& user) override;
    bool IsDefaultPassword() const override;

private:
    using Clock     = std::chrono::system_clock;
    using TimePoint = Clock::time_point;

    struct TokenEntry {
        std::string userName;
        int64_t createdAtMs{0};
        int64_t expiresAtMs{0};
    };

public:
    // ── Persistent data structures (public for JSON serialization friend access) ──
    struct PersistData {
        std::map<std::string, std::string> userPasswd;
        std::map<std::string, std::string> userRole;
        bool had_legacy_token{false};

        friend void to_json(nlohmann::json& j, const PersistData& v);
        friend void from_json(const nlohmann::json& j, PersistData& v);
    };

    struct PersistSession {
        std::string token;
        std::string userName;
        int64_t createdAtMs{0};
        int64_t expiresAtMs{0};

        friend void to_json(nlohmann::json& j, const PersistSession& v);
        friend void from_json(const nlohmann::json& j, PersistSession& v);
    };

    struct PersistSessions {
        std::vector<PersistSession> sessions;

        friend void to_json(nlohmann::json& j, const PersistSessions& v);
        friend void from_json(const nlohmann::json& j, PersistSessions& v);
    };

private:
    // ── Internal methods (caller must hold mtx_) ──
    std::string CreateToken(const std::string& userName);
    bool PurgeExpiredTokens(int64_t nowMs);
    void RevokeUserTokens(const std::string& user_name);
    std::string FindUserByToken(const std::string& token) const;

    void Load();
    void LoadSessions();
    bool Save();
    bool SaveSessionsLocked();

    static int64_t TokenTtlSeconds();
    static int64_t NowMs();

    static constexpr size_t kMaxTokenCount = 1000;

    // MD5("admin") upper-cased — the factory-default password hash.
    // Used by IsDefaultPassword() to detect unchanged credentials.
    static constexpr const char* kDefaultAdminPasswordHash = "21232F297A57A5A743894A0E4A801FC3";

    mutable std::shared_mutex mtx_;
    std::string config_name_{"auth.json"};
    std::map<std::string, std::string> user_passwd_;    // user → password(MD5, upper)
    std::map<std::string, std::string> user_role_;      // user → admin|operator|readonly
    std::map<std::string, TokenEntry> token_user_;      // token → entry
    std::multimap<int64_t, std::string> token_expiry_;  // expiresAtMs → token
    std::string sessions_name_{"authSessions.json"};
    int64_t last_session_save_ms_{0};
};

}  // namespace cosmo::service
