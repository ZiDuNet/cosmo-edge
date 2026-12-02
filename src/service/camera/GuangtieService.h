// GuangtieServiceImpl — platform catalog and batch import for Guangtie
// cameras. Preview URL renewal runs in GuangtieStreamKeeper.
#pragma once

#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "service/camera/GuangtieClient.h"
#include "service/camera/GuangtieStreamKeeper.h"
#include "service/camera/IGuangtieService.h"

namespace cosmo::service {

class ICameraDeviceCrud;

/// Copies region names onto cameras whose regionIndexCode matches a node in
/// the tree. Present in the header so catalog filtering stays testable.
void ApplyGuangtieRegionNames(std::vector<GuangtieCamera>& cameras,
                              const std::vector<GuangtieRegion>& regions);

/// Returns cameras inside the selected region subtree. When the region is not
/// found in the tree, falls back to an exact regionIndexCode match.
std::vector<GuangtieCamera> FilterGuangtieCamerasByRegion(
    const std::vector<GuangtieCamera>& cameras, const std::vector<GuangtieRegion>& regions,
    const std::string& regionIndexCode);

class GuangtieServiceImpl : public IGuangtieService {
public:
    explicit GuangtieServiceImpl(ICameraDeviceCrud& crud);
    /// Test seam: inject an already-resolved configuration (for example a
    /// loopback endpoint) without mutating process environment variables.
    GuangtieServiceImpl(ICameraDeviceCrud& crud, GuangtieConfig config);
    ~GuangtieServiceImpl() override;

    GuangtieServiceImpl(const GuangtieServiceImpl&)            = delete;
    GuangtieServiceImpl& operator=(const GuangtieServiceImpl&) = delete;

    std::vector<GuangtieRegion> RegionTree() override;
    std::vector<GuangtieCamera> ListCameras(const std::string& regionIndexCode) override;
    GuangtieImportResult Import(const std::vector<std::string>& indexCodes) override;

    void Start() override;
    void Stop() override;
    void Kick() override;
    bool RefreshChannel(const std::string& channelId) override;

private:
    std::vector<GuangtieRegion> EnsureRegionsLocked();
    std::vector<GuangtieCamera> EnsureCamerasLocked();
    bool RegionsFreshLocked() const;
    bool CamerasFreshLocked() const;
    void RequestCatalogWarm();
    void CatalogWarmLoop();

    ICameraDeviceCrud& crud_;
    GuangtieClient client_;

    std::mutex cache_mtx_;
    std::vector<GuangtieRegion> regions_;
    std::vector<GuangtieCamera> cameras_;
    bool regions_valid_{false};
    bool cameras_valid_{false};
    std::chrono::steady_clock::time_point regions_at_{};
    std::chrono::steady_clock::time_point cameras_at_{};

    std::mutex lifecycle_mtx_;
    std::shared_ptr<GuangtieStreamKeeper> keeper_;

    std::mutex catalog_mtx_;
    std::condition_variable catalog_cv_;
    bool catalog_stop_{false};
    bool catalog_request_{false};
    std::thread catalog_thread_;
};

}  // namespace cosmo::service
