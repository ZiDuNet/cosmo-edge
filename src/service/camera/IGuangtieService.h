// Guangtie platform service — region tree, camera catalog and batch import.
#pragma once

#include <string>
#include <vector>

#include "service/camera/GuangtieClient.h"

namespace cosmo::service {

struct GuangtieImportAdded {
    std::string indexCode;
    std::string name;
    std::string regionName;
    std::string videoChannelId;
    bool streamReady{false};
};

struct GuangtieImportFailed {
    std::string indexCode;
    std::string reason;
};

struct GuangtieImportResult {
    std::vector<GuangtieImportAdded> added;
    std::vector<GuangtieImportFailed> failed;
};

/// Read-only catalog access plus idempotent batch import of Guangtie cameras.
/// Import uses the platform camera list as the source of truth and delegates
/// short-lived preview URL renewal to the internal stream keeper.
class IGuangtieService {
public:
    virtual ~IGuangtieService() = default;

    virtual std::vector<GuangtieRegion> RegionTree() = 0;
    virtual std::vector<GuangtieCamera> ListCameras(const std::string& regionIndexCode) = 0;
    virtual GuangtieImportResult Import(const std::vector<std::string>& indexCodes) = 0;

    /// Starts the background stream guard. Safe to call more than once.
    virtual void Start() = 0;
    /// Stops the stream guard and waits for its current network call to finish.
    virtual void Stop() = 0;
    /// Wakes the guard after an import so newly added cameras get a URL promptly.
    virtual void Kick() = 0;
    /// Renew one camera's short-lived preview URL immediately. Returns true when
    /// a usable URL was persisted. Non-Guangtie channels return false.
    virtual bool RefreshChannel(const std::string& channelId) = 0;
};

}  // namespace cosmo::service
