// GuangtieClient — signed client for the Guangtie Artemis open API.

#pragma once

#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

namespace cosmo::service {

class GuangtieError : public std::runtime_error {
public:
    GuangtieError(std::string code, std::string message);

    [[nodiscard]] const std::string& Code() const noexcept {
        return code_;
    }

private:
    std::string code_;
};

struct GuangtieConfig {
    std::string host{"https://www.xianwang.center:8443"};
    std::string appKey;
    std::string appSecret;
    std::string innerHost{"192.168.0.43:554"};
    std::string publicHost{"www.xianwang.center:554"};
    int timeoutSeconds{15};
    int pageSize{500};
    int tokenTtlSeconds{60};
    int cacheTtlSeconds{300};
    int guardIntervalSeconds{15};
    bool tlsVerify{false};

    // Reads ${cfg}/GuangtieConfig.json first, then overlays environment
    // variables. Secrets are intentionally never compiled into the binary.
    static GuangtieConfig Load();

    [[nodiscard]] bool HasCredentials() const {
        return !appKey.empty() && !appSecret.empty();
    }
};

struct GuangtieRegion {
    std::string indexCode;
    std::string name;
    std::string parentIndexCode;
    std::vector<GuangtieRegion> children;
};

struct GuangtieCamera {
    std::string indexCode;
    std::string name;
    std::string regionIndexCode;
    std::string regionName;
    int status{0};
    std::string statusName;
    std::string installLocation;
    std::string treatyType;
    bool online{false};
    bool added{false};
};

struct GuangtiePreview {
    std::string url;
    std::string protocol;
    int streamType{1};
    int64_t tokenExpireAt{0};
};

/// Canonical string signed with HMAC-SHA256 for the X-Ca gateway headers.
/// Exposed so tests and gateway diagnostics can pin the exact layout.
std::string BuildGuangtieStringToSign(const std::string& method, const std::string& path,
                                      const std::string& date, const std::string& nonce,
                                      const std::string& appKey);

/// Base64 HMAC-SHA256 of the canonical string using the app secret.
std::string BuildGuangtieSignature(const std::string& appSecret, const std::string& stringToSign);

/// Builds the parent/child tree from the flat region page list. Orphans and
/// cycles are surfaced as roots so no region is silently dropped.
std::vector<GuangtieRegion> BuildGuangtieRegionTree(std::vector<GuangtieRegion> flat);

class GuangtieClient {
public:
    explicit GuangtieClient(GuangtieConfig config = GuangtieConfig::Load());

    std::vector<GuangtieRegion> ListRegions();
    std::vector<GuangtieRegion> RegionTree();
    std::vector<GuangtieCamera> ListCameras();
    GuangtiePreview PreviewUrl(const std::string& indexCode, int streamType = 1,
                               const std::string& protocol = "rtsp");

    [[nodiscard]] const GuangtieConfig& Config() const noexcept {
        return config_;
    }

private:
    std::string Post(const std::string& path, const std::string& jsonBody);
    std::string Sign(const std::string& method, const std::string& path, const std::string& date,
                     const std::string& nonce) const;
    std::string PreviewUrlWithTranscode(const std::string& indexCode, int streamType,
                                        const std::string& protocol, int transcode);

    GuangtieConfig config_;
};

}  // namespace cosmo::service
