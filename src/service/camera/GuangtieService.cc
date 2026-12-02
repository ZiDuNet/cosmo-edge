// GuangtieServiceImpl — platform catalog and batch import for Guangtie
// cameras. Preview URL renewal runs in GuangtieStreamKeeper.

#include "service/camera/GuangtieService.h"

#include <algorithm>
#include <exception>
#include <unordered_map>
#include <unordered_set>
#include <utility>

#include "service/camera/ICameraDeviceCrud.h"
#include "util/ErrorCode.h"
#include "util/Log.h"
#include "util/PathUtil.h"

namespace cosmo::service {

namespace {

constexpr int kMaxLocalCameraScan = 4096;

std::unordered_set<std::string> SubtreeCodes(const std::vector<GuangtieRegion>& regions,
                                              const std::string& indexCode) {
    std::unordered_set<std::string> result;
    std::vector<const GuangtieRegion*> pending;
    for (const auto& region : regions) {
        pending.push_back(&region);
    }
    std::vector<const GuangtieRegion*> matched;
    while (!pending.empty()) {
        const GuangtieRegion* region = pending.back();
        pending.pop_back();
        if (region->indexCode == indexCode) {
            matched.push_back(region);
        } else {
            for (const auto& child : region->children) {
                pending.push_back(&child);
            }
        }
    }
    for (const auto* root : matched) {
        std::vector<const GuangtieRegion*> stack{root};
        while (!stack.empty()) {
            const GuangtieRegion* region = stack.back();
            stack.pop_back();
            if (!region->indexCode.empty()) {
                result.insert(region->indexCode);
            }
            for (const auto& child : region->children) {
                stack.push_back(&child);
            }
        }
    }
    return result;
}

}  // namespace

void ApplyGuangtieRegionNames(std::vector<GuangtieCamera>& cameras,
                              const std::vector<GuangtieRegion>& regions) {
    std::unordered_map<std::string, std::string> names;
    std::vector<const GuangtieRegion*> pending;
    for (const auto& region : regions) {
        pending.push_back(&region);
    }
    while (!pending.empty()) {
        const GuangtieRegion* region = pending.back();
        pending.pop_back();
        if (!region->indexCode.empty()) {
            names[region->indexCode] = region->name;
        }
        for (const auto& child : region->children) {
            pending.push_back(&child);
        }
    }
    for (auto& camera : cameras) {
        const auto it = names.find(camera.regionIndexCode);
        if (it != names.end()) {
            camera.regionName = it->second;
        }
    }
}

std::vector<GuangtieCamera> FilterGuangtieCamerasByRegion(
    const std::vector<GuangtieCamera>& cameras, const std::vector<GuangtieRegion>& regions,
    const std::string& regionIndexCode) {
    if (regionIndexCode.empty()) {
        return cameras;
    }
    const auto codes = SubtreeCodes(regions, regionIndexCode);
    std::vector<GuangtieCamera> filtered;
    filtered.reserve(cameras.size());
    for (const auto& camera : cameras) {
        const bool match = codes.empty()
                               ? camera.regionIndexCode == regionIndexCode
                               : codes.count(camera.regionIndexCode) != 0;
        if (match) {
            filtered.push_back(camera);
        }
    }
    return filtered;
}

namespace {

std::unordered_set<std::string> LocalGuangtieIds(ICameraDeviceCrud& crud) {
    std::unordered_set<std::string> ids;
    size_t total = 0;
    const auto cameras = crud.Query("", -1, 1, kMaxLocalCameraScan, total);
    for (const auto& camera : cameras) {
        if (camera.channelType != MsgCameraType::MsgCameraTypeGuangtie) {
            continue;
        }
        if (!camera.guangtieIndexCode.empty()) {
            ids.insert(camera.guangtieIndexCode);
        }
        if (!camera.videoChannelId.empty()) {
            ids.insert(camera.videoChannelId);
        }
    }
    return ids;
}

std::string ImportFailureReason(util::ErrorEnum error) {
    switch (error) {
        case util::ErrorEnum::CameraCountLimit:
            return "camera_count_limit";
        case util::ErrorEnum::IDExist:
            return "already_exists";
        case util::ErrorEnum::InvalidParam:
            return "invalid_source";
        case util::ErrorEnum::SysErr:
            return "save_failed";
        default:
            return util::ErrorEnumName(error);
    }
}

GuangtieConfig LoadGuangtieConfig() {
    try {
        return GuangtieConfig::Load();
    } catch (const std::exception& error) {
        LOG_WARN("{}", std::string("Guangtie configuration unavailable: ") + error.what());
        return {};
    }
}

}  // namespace

GuangtieServiceImpl::GuangtieServiceImpl(ICameraDeviceCrud& crud)
    : GuangtieServiceImpl(crud, LoadGuangtieConfig()) {}

GuangtieServiceImpl::GuangtieServiceImpl(ICameraDeviceCrud& crud, GuangtieConfig config)
    : crud_(crud), client_(std::move(config)) {}

GuangtieServiceImpl::~GuangtieServiceImpl() {
    Stop();
}

bool GuangtieServiceImpl::RegionsFreshLocked() const {
    return regions_valid_ &&
           std::chrono::steady_clock::now() - regions_at_ <
               std::chrono::seconds(client_.Config().cacheTtlSeconds);
}

bool GuangtieServiceImpl::CamerasFreshLocked() const {
    return cameras_valid_ &&
           std::chrono::steady_clock::now() - cameras_at_ <
               std::chrono::seconds(client_.Config().cacheTtlSeconds);
}

std::vector<GuangtieRegion> GuangtieServiceImpl::EnsureRegionsLocked() {
    if (!RegionsFreshLocked()) {
        regions_       = client_.RegionTree();
        regions_at_    = std::chrono::steady_clock::now();
        regions_valid_ = true;
    }
    return regions_;
}

std::vector<GuangtieCamera> GuangtieServiceImpl::EnsureCamerasLocked() {
    if (!CamerasFreshLocked()) {
        cameras_       = client_.ListCameras();
        cameras_at_    = std::chrono::steady_clock::now();
        cameras_valid_ = true;
    }
    return cameras_;
}

std::vector<GuangtieRegion> GuangtieServiceImpl::RegionTree() {
    std::vector<GuangtieRegion> regions;
    {
        std::lock_guard<std::mutex> lock(cache_mtx_);
        regions = EnsureRegionsLocked();
    }
    // The catalog request is several times larger than the region tree.
    // Fetch it while the operator is still browsing the tree so the first
    // region click usually hits a warm cache instead of waiting on the
    // upstream platform.
    RequestCatalogWarm();
    return regions;
}

std::vector<GuangtieCamera> GuangtieServiceImpl::ListCameras(const std::string& regionIndexCode) {
    std::lock_guard<std::mutex> lock(cache_mtx_);

    std::vector<GuangtieRegion> regions;
    try {
        regions = EnsureRegionsLocked();
    } catch (const GuangtieError& error) {
        if (!regionIndexCode.empty()) {
            throw;
        }
        LOG_WARN("{}", std::string("Guangtie region tree unavailable: ") + error.what());
    }

    auto cameras = EnsureCamerasLocked();
    ApplyGuangtieRegionNames(cameras, regions);
    cameras = FilterGuangtieCamerasByRegion(cameras, regions, regionIndexCode);

    const auto local_ids = LocalGuangtieIds(crud_);
    for (auto& camera : cameras) {
        camera.added = local_ids.count(camera.indexCode) != 0;
    }
    return cameras;
}

GuangtieImportResult GuangtieServiceImpl::Import(const std::vector<std::string>& indexCodes) {
    if (indexCodes.empty()) {
        throw GuangtieError("PARAMETER_MISSING", "请选择要导入的广铁摄像头");
    }

    std::vector<std::string> requested;
    std::unordered_set<std::string> seen;
    for (const auto& index_code : indexCodes) {
        if (index_code.empty() || !seen.insert(index_code).second) {
            continue;
        }
        requested.push_back(index_code);
    }
    if (requested.empty()) {
        throw GuangtieError("PARAMETER_MISSING", "请选择要导入的广铁摄像头");
    }

    std::vector<GuangtieRegion> regions;
    std::vector<GuangtieCamera> platform_cameras;
    {
        std::lock_guard<std::mutex> lock(cache_mtx_);
        try {
            regions = EnsureRegionsLocked();
        } catch (const GuangtieError& error) {
            LOG_WARN("{}", std::string("Guangtie region tree unavailable during import: ") +
                               error.what());
        }

        // Import always refreshes the platform catalog so a stale cache cannot
        // create a camera or overwrite its platform name with client input.
        platform_cameras = client_.ListCameras();
        cameras_       = platform_cameras;
        cameras_at_    = std::chrono::steady_clock::now();
        cameras_valid_ = true;
    }
    ApplyGuangtieRegionNames(platform_cameras, regions);

    std::unordered_map<std::string, const GuangtieCamera*> by_index;
    by_index.reserve(platform_cameras.size());
    for (const auto& camera : platform_cameras) {
        if (!camera.indexCode.empty()) {
            by_index[camera.indexCode] = &camera;
        }
    }

    auto local_ids = LocalGuangtieIds(crud_);
    GuangtieImportResult result;
    bool added_any = false;
    for (const auto& index_code : requested) {
        if (!path::IsSafePathComponent(index_code)) {
            result.failed.push_back({index_code, "invalid_index_code"});
            continue;
        }
        if (local_ids.count(index_code) != 0) {
            result.failed.push_back({index_code, "already_exists"});
            continue;
        }
        const auto it = by_index.find(index_code);
        if (it == by_index.end()) {
            result.failed.push_back({index_code, "platform_not_found"});
            continue;
        }
        const GuangtieCamera& camera = *it->second;

        MsgCameraInfo info;
        info.videoChannelId          = index_code;
        info.channelCode             = index_code;
        info.channelName             = camera.name.empty() ? index_code : camera.name;
        info.channelType             = MsgCameraType::MsgCameraTypeGuangtie;
        info.channelGroup            = "广铁";
        info.guangtieIndexCode       = index_code;
        info.guangtieRegionIndexCode = camera.regionIndexCode;
        info.guangtieRegionName      = camera.regionName;
        info.guangtieProtocol        = "rtsp";
        info.guangtieStatusName      = camera.statusName;
        info.guangtieStreamType      = 1;
        info.guangtieGuardEnabled    = true;

        std::string video_channel_id;
        util::ErrorEnum add_result = util::ErrorEnum::SysErr;
        try {
            add_result = crud_.Add(info, video_channel_id);
        } catch (const std::exception& error) {
            LOG_WARN("[{}] Guangtie import failed: {}", index_code, error.what());
        }
        if (add_result != util::ErrorEnum::Success) {
            result.failed.push_back({index_code, ImportFailureReason(add_result)});
            continue;
        }
        local_ids.insert(index_code);
        GuangtieImportAdded added;
        added.indexCode      = index_code;
        added.name           = info.channelName;
        added.regionName     = camera.regionName;
        added.videoChannelId = video_channel_id;
        added.streamReady    = false;
        result.added.push_back(std::move(added));
        added_any = true;
    }

    if (added_any) {
        Kick();
    }
    return result;
}

void GuangtieServiceImpl::Start() {
    std::lock_guard<std::mutex> lock(lifecycle_mtx_);
    if (keeper_) {
        return;
    }
    LOG_INFO("Guangtie platform configured: host={} credentials={}", client_.Config().host,
             client_.Config().HasCredentials());
    if (!client_.Config().HasCredentials()) {
        LOG_WARN("{}", "Guangtie stream guard disabled: AK/SK are not configured");
        return;
    }
    keeper_ = std::make_shared<GuangtieStreamKeeper>(
        crud_,
        [this](const std::string& index_code, int stream_type) {
            return client_.PreviewUrl(index_code, stream_type, "rtsp");
        },
        client_.Config().guardIntervalSeconds);
    keeper_->Start();

    catalog_stop_ = false;
    catalog_thread_ = std::thread([this]() { CatalogWarmLoop(); });
    // Preload the full camera catalog in the background so the Guangtie import
    // dialog hits a warm cache on first open instead of waiting on the slow
    // upstream paging call while holding the cache lock.
    RequestCatalogWarm();
}

void GuangtieServiceImpl::Stop() {
    std::lock_guard<std::mutex> lock(lifecycle_mtx_);
    {
        std::lock_guard<std::mutex> catalog_lock(catalog_mtx_);
        catalog_stop_ = true;
    }
    catalog_cv_.notify_all();
    if (catalog_thread_.joinable()) {
        catalog_thread_.join();
    }
    if (keeper_) {
        keeper_->Stop();
        keeper_.reset();
    }
}

void GuangtieServiceImpl::Kick() {
    std::shared_ptr<GuangtieStreamKeeper> keeper;
    {
        std::lock_guard<std::mutex> lock(lifecycle_mtx_);
        keeper = keeper_;
    }
    if (keeper) {
        keeper->Kick();
    }
}

bool GuangtieServiceImpl::RefreshChannel(const std::string& channelId) {
    std::shared_ptr<GuangtieStreamKeeper> keeper;
    {
        std::lock_guard<std::mutex> lock(lifecycle_mtx_);
        keeper = keeper_;
    }
    return keeper && keeper->RefreshChannel(channelId);
}

void GuangtieServiceImpl::RequestCatalogWarm() {
    {
        std::lock_guard<std::mutex> lock(catalog_mtx_);
        if (catalog_stop_ || !catalog_thread_.joinable()) {
            return;
        }
        catalog_request_ = true;
    }
    catalog_cv_.notify_one();
}

void GuangtieServiceImpl::CatalogWarmLoop() {
    while (true) {
        {
            std::unique_lock<std::mutex> lock(catalog_mtx_);
            catalog_cv_.wait(lock, [this]() { return catalog_stop_ || catalog_request_; });
            if (catalog_stop_) {
                return;
            }
            catalog_request_ = false;
        }

        try {
            std::lock_guard<std::mutex> lock(cache_mtx_);
            EnsureCamerasLocked();
        } catch (const std::exception& error) {
            LOG_WARN("{}", std::string("Guangtie catalog preload failed: ") + error.what());
        }
    }
}

}  // namespace cosmo::service
