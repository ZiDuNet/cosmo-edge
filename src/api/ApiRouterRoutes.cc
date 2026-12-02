// ApiRouterRoutes.cc — Route registration for ApiRouter.
// Split from ApiRouter.cc to reduce file size (DEBT-007).

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <filesystem>
#include <fstream>
#include <utility>

#include "api/ApiRouter.h"
#include "api/ApiRouterInternal.h"
#include "flow/qwen3vl/CloudVlmScheduler.h"
#include "infer/WorkerBudget.h"
#include "media/VideoDecoder.h"
#include "nlohmann/json.hpp"
#include "nn/backend/backend_registry.h"
#include "service/detail/ServiceRegistry.h"
#include "service/ai/IInferPoolService.h"
#include "service/model/ICloudModelService.h"
#include "service/network/IAuthService.h"
#include "service/system/ISystemOperationService.h"
#include "util/Log.h"
#include "util/PathUtil.h"
#include "util/RuntimeIsolation.h"

namespace cosmo {
namespace {

    namespace fs = std::filesystem;

    class ScopedFd {
    public:
        explicit ScopedFd(int fd = -1) noexcept : fd_(fd) {}
        ~ScopedFd() {
            if (fd_ >= 0) {
                close(fd_);
            }
        }

        ScopedFd(const ScopedFd&)            = delete;
        ScopedFd& operator=(const ScopedFd&) = delete;

        [[nodiscard]] int Get() const noexcept {
            return fd_;
        }

    private:
        int fd_;
    };

    bool ResolveManagedTemporaryDownload(const std::string& candidate, std::string& resolved_path) {
        resolved_path.clear();
        std::error_code path_error;
        const auto root = fs::canonical(path::GetTemporaryDirPath(), path_error);
        if (path_error || root.empty()) {
            return false;
        }

        const fs::path requested(candidate);
        if (!requested.is_absolute() || !path::IsSafePathComponent(requested.filename().string()) ||
            requested.lexically_normal().parent_path() != root) {
            return false;
        }

        ScopedFd root_fd(open(root.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW));
        if (root_fd.Get() < 0) {
            return false;
        }
        struct stat root_stat {};
        if (fstat(root_fd.Get(), &root_stat) != 0 || !S_ISDIR(root_stat.st_mode)) {
            return false;
        }

        // The data volume can be provisioned by the installation account while
        // the engine runs as another account (root in the packaged service).
        // Ownership of the final file, not the parent directory, is the trust
        // boundary. The HTTP streamer reopens the file with O_NOFOLLOW and
        // repeats the owner, link-count, and inode checks before sending it.
        const auto name = requested.filename().string();
        ScopedFd file_fd(openat(root_fd.Get(), name.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW));
        if (file_fd.Get() < 0) {
            return false;
        }
        struct stat opened_stat {};
        if (fstat(file_fd.Get(), &opened_stat) != 0 || !S_ISREG(opened_stat.st_mode) ||
            opened_stat.st_uid != geteuid() || opened_stat.st_nlink != 1 || opened_stat.st_size <= 0) {
            return false;
        }

        struct stat named_stat {};
        if (fstatat(root_fd.Get(), name.c_str(), &named_stat, AT_SYMLINK_NOFOLLOW) != 0 ||
            named_stat.st_dev != opened_stat.st_dev || named_stat.st_ino != opened_stat.st_ino) {
            return false;
        }
        resolved_path = (root / name).string();
        return true;
    }

    bool ContainsAny(const std::string& haystack, std::initializer_list<const char*> needles) {
        for (const char* needle : needles) {
            if (haystack.find(needle) != std::string::npos) {
                return true;
            }
        }
        return false;
    }

    std::string OkJson(nlohmann::json data) {
        nlohmann::json response;
        response["resCode"] = kServerRspSuccess;
        response["resData"] = std::move(data);
        response["resMsg"]  = nlohmann::json::array(
            {{{"msgCode", "0"}, {"messageKey", "api.error.Success"}, {"msgText", "操作成功"}}});
        return response.dump(-1, ' ', false, nlohmann::json::error_handler_t::ignore);
    }

    std::string ErrorJson(const std::string& message, int code = 1) {
        nlohmann::json response;
        response["resCode"] = kServerRspFailed;
        response["resData"] = nullptr;
        response["resMsg"]  = nlohmann::json::array({{{"msgCode", std::to_string(code)},
                                                      {"messageKey", "api.error.InvalidArgument"},
                                                      {"msgText", message}}});
        return response.dump(-1, ' ', false, nlohmann::json::error_handler_t::ignore);
    }

}  // namespace

void ApiRouter::RegisterModelRoutes() {
    // ── Model Management ──────────────────────────────────────────────────────
    ROUTE("/gtw/cwai/atomic/Model/", kAuth, model_handler_, Model, Page);
    ROUTE_CONTEXT("/gtw/cwai/atomic/Model/", kAuth, model_handler_, Model, Upload);
    ROUTE("/gtw/cwai/atomic/Model/", kAuth, model_handler_, Model, List);
    ROUTE_CONTEXT("/gtw/cwai/atomic/Model/", kAuth, model_handler_, Model, Add);
    url_map_[util::ToLower("/gtw/cwai/atomic/Model/UploadTemp")] = {
        kAuth,
        {},
        [this](const RequestDispatchContext& context, const std::string& jsonStr,
               std::error_condition& errc) {
            return detail::DispatchJsonWithContext<Model::MsgUploadTempSend, Model::MsgUploadTempRecv>(
                GetMessageFrom(), *model_handler_, context, jsonStr, errc);
        }};
    url_map_[util::ToLower("/gtw/cwai/atomic/Model/CancelUpload")] = {
        kAuth,
        {},
        [this](const RequestDispatchContext& context, const std::string& jsonStr,
               std::error_condition& errc) {
            return detail::DispatchJsonWithContext<Model::MsgCancelUploadSend, Model::MsgCancelUploadRecv>(
                GetMessageFrom(), *model_handler_, context, jsonStr, errc);
        }};
    ROUTE("/gtw/cwai/atomic/Model/", kAuth, model_handler_, Model, UploadCapabilities);
    ROUTE("/gtw/cwai/atomic/Model/", kAuth, model_handler_, Model, GetConfig);
    ROUTE("/gtw/cwai/atomic/Model/", kAuth, model_handler_, Model, SaveConfig);
    ROUTE("/gtw/cwai/atomic/Model/", kAuth, model_handler_, Model, GetModelComponents);
    ROUTE("/gtw/cwai/atomic/Model/", kAuth, model_handler_, Model, Delete);
    ROUTE("/gtw/cwai/atomic/Model/", kAuth, model_handler_, Model, Update);
    ROUTE_CONTEXT("/gtw/cwai/atomic/Model/", kAuth, model_handler_, Model, ImportModel);

    // Export model config (special handling: return zip file content for download)
    url_map_[util::ToLower("/gtw/cwai/atomic/model/exportConfig")] = {
        kAuth, [this](const std::string& jsonStr, std::error_condition& errc) {
            return detail::DispatchJson<Model::MsgExportConfigSend, Model::MsgExportConfigRecv>(
                GetMessageFrom(), *model_handler_, jsonStr, errc);
        }};
    file_download_routes_.insert(util::ToLower("/gtw/cwai/atomic/model/exportConfig"));

    // ── Cloud model registry (OpenAI-compatible providers) ───────────────
    auto cloud_json_route = [](const char* route, InterfaceMsgMapUnit::Handler handler) {
        return std::make_pair(util::ToLower(route), InterfaceMsgMapUnit{kAuth, std::move(handler)});
    };
    auto cloud_service = []() -> service::ICloudModelService& {
        return service::ServiceRegistry::Instance().Get<service::ICloudModelService>();
    };
    auto parse_body = [](const std::string& body) { return nlohmann::json::parse(body.empty() ? "{}" : body); };

    url_map_.insert(cloud_json_route(
        "/gtw/cwai/atomic/model/cloud/providers/list", [cloud_service](const std::string&, std::error_condition& errc) {
            try {
                nlohmann::json result;
                result["list"] = cloud_service().ListProviders();
                result["metrics"] = cloud_service().Metrics();
                errc = util::ErrorEnum::Success;
                return OkJson(std::move(result));
            } catch (const std::exception& exception) {
                errc = util::ErrorEnum::InternalError;
                return ErrorJson(exception.what());
            }
        }));
    url_map_.insert(cloud_json_route(
        "/gtw/cwai/atomic/model/cloud/providers/save",
        [cloud_service, parse_body](const std::string& body, std::error_condition& errc) {
            try {
                auto info = parse_body(body).get<service::CloudProviderInfo>();
                bool created = false;
                errc = cloud_service().SaveProvider(info, created);
                if (errc != util::ErrorEnum::Success)
                    return ErrorJson("保存 Provider 失败");
                return OkJson({{"created", created}, {"id", info.id}});
            } catch (const std::exception& exception) {
                errc = util::ErrorEnum::InvalidParam;
                return ErrorJson(exception.what());
            }
        }));
    url_map_.insert(cloud_json_route(
        "/gtw/cwai/atomic/model/cloud/providers/delete",
        [cloud_service, parse_body](const std::string& body, std::error_condition& errc) {
            try {
                const auto id = parse_body(body).value("id", std::string{});
                errc = cloud_service().DeleteProvider(id);
                if (errc == util::ErrorEnum::ExistedId)
                    return ErrorJson("该 Provider 仍被云端模型引用，不能删除");
                if (errc != util::ErrorEnum::Success)
                    return ErrorJson("Provider 不存在或删除失败");
                return OkJson({{"id", id}});
            } catch (const std::exception& exception) {
                errc = util::ErrorEnum::InvalidParam;
                return ErrorJson(exception.what());
            }
        }));
    url_map_.insert(cloud_json_route(
        "/gtw/cwai/atomic/model/cloud/providers/test",
        [cloud_service, parse_body](const std::string& body, std::error_condition& errc) {
            try {
                const auto id = parse_body(body).value("id", std::string{});
                auto result = cloud_service().TestProvider(id);
                errc = util::ErrorEnum::Success;
                return OkJson(result);
            } catch (const std::exception& exception) {
                errc = util::ErrorEnum::InvalidParam;
                return ErrorJson(exception.what());
            }
        }));
    url_map_.insert(cloud_json_route(
        "/gtw/cwai/atomic/model/cloud/providers/testConfig",
        [cloud_service, parse_body](const std::string& body, std::error_condition& errc) {
            try {
                auto info = parse_body(body).get<service::CloudProviderInfo>();
                auto result = cloud_service().TestProviderConfig(info);
                errc = util::ErrorEnum::Success;
                return OkJson(result);
            } catch (const std::exception& exception) {
                errc = util::ErrorEnum::InvalidParam;
                return ErrorJson(exception.what());
            }
        }));
    url_map_.insert(cloud_json_route(
        "/gtw/cwai/atomic/model/cloud/providers/models",
        [cloud_service, parse_body](const std::string& body, std::error_condition& errc) {
            try {
                const auto id = parse_body(body).value("id", std::string{});
                auto result = cloud_service().ListProviderModels(id);
                errc = util::ErrorEnum::Success;
                return OkJson(result);
            } catch (const std::exception& exception) {
                errc = util::ErrorEnum::InvalidParam;
                return ErrorJson(exception.what());
            }
        }));
    url_map_.insert(cloud_json_route(
        "/gtw/cwai/atomic/model/cloud/models/list",
        [cloud_service](const std::string&, std::error_condition& errc) {
            try {
                errc = util::ErrorEnum::Success;
                return OkJson({{"list", cloud_service().ListModels()}});
            } catch (const std::exception& exception) {
                errc = util::ErrorEnum::InternalError;
                return ErrorJson(exception.what());
            }
        }));
    url_map_.insert(cloud_json_route(
        "/gtw/cwai/atomic/model/cloud/models/save",
        [cloud_service, parse_body](const std::string& body, std::error_condition& errc) {
            try {
                auto info = parse_body(body).get<service::CloudModelInfo>();
                bool created = false;
                errc = cloud_service().SaveModel(info, created);
                if (errc == util::ErrorEnum::NoSuchId)
                    return ErrorJson("Provider 不存在");
                if (errc != util::ErrorEnum::Success)
                    return ErrorJson("保存云端模型失败");
                return OkJson({{"created", created}, {"atomic_code", info.atomic_code}});
            } catch (const std::exception& exception) {
                errc = util::ErrorEnum::InvalidParam;
                return ErrorJson(exception.what());
            }
        }));
    url_map_.insert(cloud_json_route(
        "/gtw/cwai/atomic/model/cloud/models/delete",
        [cloud_service, parse_body](const std::string& body, std::error_condition& errc) {
            try {
                const auto code = parse_body(body).value("atomic_code", std::string{});
                errc = cloud_service().DeleteModel(code);
                if (errc != util::ErrorEnum::Success)
                    return ErrorJson("云端模型不存在或删除失败");
                return OkJson({{"atomic_code", code}});
            } catch (const std::exception& exception) {
                errc = util::ErrorEnum::InvalidParam;
                return ErrorJson(exception.what());
            }
        }));
    url_map_.insert(cloud_json_route(
        "/gtw/cwai/atomic/model/cloud/models/test",
        [cloud_service, parse_body](const std::string& body, std::error_condition& errc) {
            try {
                const auto code = parse_body(body).value("atomic_code", std::string{});
                auto result = cloud_service().TestModel(code);
                errc = util::ErrorEnum::Success;
                return OkJson(result);
            } catch (const std::exception& exception) {
                errc = util::ErrorEnum::InvalidParam;
                return ErrorJson(exception.what());
            }
        }));
    url_map_.insert(cloud_json_route(
        "/gtw/cwai/atomic/model/cloud/metrics", [cloud_service](const std::string&, std::error_condition& errc) {
            errc = util::ErrorEnum::Success;
            auto metrics = cloud_service().Metrics();
            metrics["scheduler"] = CloudVlmScheduler::Instance().Metrics();
            return OkJson(std::move(metrics));
        }));

    // ── Cloud inference workbench: one-shot inference, patrol, annotation ──
    url_map_.insert(cloud_json_route(
        "/gtw/cwai/atomic/model/cloud/infer",
        [cloud_service, parse_body](const std::string& body, std::error_condition& errc) {
            try {
                const auto doc = parse_body(body);
                service::CloudInferRequest request;
                request.atomic_code  = doc.value("atomic_code", std::string{});
                request.camera_id    = doc.value("camera_id", std::string{});
                request.image_url    = doc.value("image_url", std::string{});
                request.image_base64 = doc.value("image_base64", std::string{});
                request.prompt       = doc.value("prompt", std::string{});
                request.json_mode    = doc.value("json_mode", true);
                request.wait_ms      = doc.value("wait_ms", 0);
                auto result          = cloud_service().Infer(request);
                errc                 = util::ErrorEnum::Success;
                return OkJson(result);
            } catch (const std::exception& exception) {
                errc = util::ErrorEnum::InvalidParam;
                return ErrorJson(exception.what());
            }
        }));
    url_map_.insert(cloud_json_route(
        "/gtw/cwai/atomic/model/cloud/studio/overview",
        [cloud_service](const std::string&, std::error_condition& errc) {
            errc = util::ErrorEnum::Success;
            return OkJson(cloud_service().StudioOverview());
        }));
    url_map_.insert(cloud_json_route(
        "/gtw/cwai/atomic/model/cloud/patrol/list",
        [cloud_service](const std::string&, std::error_condition& errc) {
            errc = util::ErrorEnum::Success;
            return OkJson({{"list", cloud_service().ListPatrolTasks()}});
        }));
    url_map_.insert(cloud_json_route(
        "/gtw/cwai/atomic/model/cloud/patrol/save",
        [cloud_service, parse_body](const std::string& body, std::error_condition& errc) {
            try {
                auto info = parse_body(body).get<service::CloudPatrolTask>();
                bool created = false;
                errc = cloud_service().SavePatrolTask(info, created);
                if (errc != util::ErrorEnum::Success)
                    return ErrorJson("保存巡检任务失败");
                return OkJson({{"created", created}, {"id", info.id}});
            } catch (const std::exception& exception) {
                errc = util::ErrorEnum::InvalidParam;
                return ErrorJson(exception.what());
            }
        }));
    url_map_.insert(cloud_json_route(
        "/gtw/cwai/atomic/model/cloud/patrol/delete",
        [cloud_service, parse_body](const std::string& body, std::error_condition& errc) {
            try {
                const auto id = parse_body(body).value("id", std::string{});
                errc = cloud_service().DeletePatrolTask(id);
                if (errc != util::ErrorEnum::Success)
                    return ErrorJson("巡检任务不存在或删除失败");
                return OkJson({{"id", id}});
            } catch (const std::exception& exception) {
                errc = util::ErrorEnum::InvalidParam;
                return ErrorJson(exception.what());
            }
        }));
    url_map_.insert(cloud_json_route(
        "/gtw/cwai/atomic/model/cloud/patrol/run",
        [cloud_service, parse_body](const std::string& body, std::error_condition& errc) {
            try {
                const auto id = parse_body(body).value("id", std::string{});
                std::string error;
                auto result = cloud_service().RunPatrolTask(id, &error);
                errc = util::ErrorEnum::Success;
                return OkJson(result);
            } catch (const std::exception& exception) {
                errc = util::ErrorEnum::InvalidParam;
                return ErrorJson(exception.what());
            }
        }));
    url_map_.insert(cloud_json_route(
        "/gtw/cwai/atomic/model/cloud/patrol/results",
        [cloud_service, parse_body](const std::string& body, std::error_condition& errc) {
            try {
                const auto doc = parse_body(body);
                errc = util::ErrorEnum::Success;
                return OkJson({{"list", cloud_service().ListPatrolResults(
                                           doc.value("task_id", std::string{}),
                                           doc.value("limit", 50))}});
            } catch (const std::exception& exception) {
                errc = util::ErrorEnum::InvalidParam;
                return ErrorJson(exception.what());
            }
        }));
    url_map_.insert(cloud_json_route(
        "/gtw/cwai/atomic/model/cloud/annotation/list",
        [cloud_service](const std::string&, std::error_condition& errc) {
            errc = util::ErrorEnum::Success;
            return OkJson({{"list", cloud_service().ListAnnotationProjects()}});
        }));
    url_map_.insert(cloud_json_route(
        "/gtw/cwai/atomic/model/cloud/annotation/save",
        [cloud_service, parse_body](const std::string& body, std::error_condition& errc) {
            try {
                auto info = parse_body(body).get<service::CloudAnnotationProject>();
                bool created = false;
                errc = cloud_service().SaveAnnotationProject(info, created);
                if (errc != util::ErrorEnum::Success)
                    return ErrorJson("保存标注项目失败");
                return OkJson({{"created", created}, {"id", info.id}});
            } catch (const std::exception& exception) {
                errc = util::ErrorEnum::InvalidParam;
                return ErrorJson(exception.what());
            }
        }));
    url_map_.insert(cloud_json_route(
        "/gtw/cwai/atomic/model/cloud/annotation/delete",
        [cloud_service, parse_body](const std::string& body, std::error_condition& errc) {
            try {
                const auto id = parse_body(body).value("id", std::string{});
                errc = cloud_service().DeleteAnnotationProject(id);
                if (errc != util::ErrorEnum::Success)
                    return ErrorJson("标注项目不存在或删除失败");
                return OkJson({{"id", id}});
            } catch (const std::exception& exception) {
                errc = util::ErrorEnum::InvalidParam;
                return ErrorJson(exception.what());
            }
        }));
    url_map_.insert(cloud_json_route(
        "/gtw/cwai/atomic/model/cloud/annotation/capture",
        [cloud_service, parse_body](const std::string& body, std::error_condition& errc) {
            try {
                const auto id = parse_body(body).value("id", std::string{});
                std::string error;
                auto sample = cloud_service().CaptureAnnotation(id, &error);
                errc = util::ErrorEnum::Success;
                return OkJson(sample);
            } catch (const std::exception& exception) {
                errc = util::ErrorEnum::InvalidParam;
                return ErrorJson(exception.what());
            }
        }));
    url_map_.insert(cloud_json_route(
        "/gtw/cwai/atomic/model/cloud/annotation/samples",
        [cloud_service, parse_body](const std::string& body, std::error_condition& errc) {
            try {
                const auto doc = parse_body(body);
                errc = util::ErrorEnum::Success;
                return OkJson({{"list", cloud_service().ListAnnotationSamples(
                                           doc.value("project_id", std::string{}),
                                           doc.value("status", std::string{}),
                                           doc.value("limit", 100))}});
            } catch (const std::exception& exception) {
                errc = util::ErrorEnum::InvalidParam;
                return ErrorJson(exception.what());
            }
        }));
    url_map_.insert(cloud_json_route(
        "/gtw/cwai/atomic/model/cloud/annotation/review",
        [cloud_service, parse_body](const std::string& body, std::error_condition& errc) {
            try {
                const auto doc = parse_body(body);
                errc = cloud_service().ReviewAnnotationSample(
                    doc.value("project_id", std::string{}),
                    doc.value("sample_id", std::string{}),
                    doc.value("status", std::string{}),
                    doc.value("note", std::string{}));
                if (errc != util::ErrorEnum::Success)
                    return ErrorJson("标注样本不存在或审核失败");
                return OkJson({{"ok", true}});
            } catch (const std::exception& exception) {
                errc = util::ErrorEnum::InvalidParam;
                return ErrorJson(exception.what());
            }
        }));
}

void ApiRouter::RegisterScheduleRoutes() {
    // ── Schedule ──────────────────────────────────────────────────────
    ROUTE("/gtw/cwai/schedule/", kAuth, schedule_handler_, Schedule, Add);
    ROUTE("/gtw/cwai/schedule/", kAuth, schedule_handler_, Schedule, Update);
    ROUTE("/gtw/cwai/schedule/", kAuth, schedule_handler_, Schedule, Page);
    ROUTE("/gtw/cwai/schedule/", kAuth, schedule_handler_, Schedule, Delete);
    ROUTE("/gtw/cwai/schedule/", kAuth, schedule_handler_, Schedule, SelectScheduleInfo);
}

void ApiRouter::RegisterEventRoutes() {
    // ── Event ──────────────────────────────────────────────────────────
    ROUTE("/gtw/cwai/Event/", kAuth, event_handler_, Event, Page);
    ROUTE("/gtw/cwai/Event/", kAuth, event_handler_, Event, Delete);
    ROUTE("/gtw/cwai/Event/", kAuth, event_handler_, Event, SetReview);
    ROUTE("/gtw/cwai/Event/", kAuth, event_handler_, Event, LayaReviewPage);
    ROUTE("/gtw/cwai/Event/", kAuth, event_handler_, Event, ExportAlarm);
    ROUTE("/gtw/cwai/Event/", kAuth, event_handler_, Event, QueryPassengerFlowNumber);
    ROUTE("/gtw/cwai/Event/", kAuth, event_handler_, Event, NotificationPage);
    ROUTE("/gtw/cwai/Event/", kAuth, event_handler_, Event, NotificationUnread);
    ROUTE("/gtw/cwai/Event/", kAuth, event_handler_, Event, NotificationMarkRead);
    ROUTE("/gtw/cwai/Event/", kAuth, event_handler_, Event, NotificationMarkAllRead);
    ROUTE("/gtw/cwai/Event/", kAuth, event_handler_, Event, NotificationClear);
    ROUTE("/gtw/cwai/Event/", kAuth, event_handler_, Event, NotificationChannelList);
    ROUTE("/gtw/cwai/Event/", kAuth, event_handler_, Event, NotificationChannelSave);
    ROUTE("/gtw/cwai/Event/", kAuth, event_handler_, Event, NotificationChannelDelete);
    ROUTE("/gtw/cwai/Event/", kAuth, event_handler_, Event, NotificationPolicyList);
    ROUTE("/gtw/cwai/Event/", kAuth, event_handler_, Event, NotificationPolicySave);
    ROUTE("/gtw/cwai/Event/", kAuth, event_handler_, Event, NotificationPolicyDelete);
    ROUTE("/gtw/cwai/Event/", kAuth, event_handler_, Event, NotificationDeliveryPage);
    ROUTE("/gtw/cwai/Event/", kAuth, event_handler_, Event, NotificationOverview);
}

void ApiRouter::RegisterCameraRoutes() {
    ROUTE("/gtw/cwai/Camera/", kAuth, camera_handler_, camera, Gb28181Manage);
    ROUTE("/gtw/cwai/Camera/", kAuth, camera_handler_, camera, OnvifInterfaces);
    ROUTE("/gtw/cwai/Camera/", kAuth, camera_handler_, camera, OnvifDiscover);
    ROUTE("/gtw/cwai/Camera/", kAuth, camera_handler_, camera, OnvifProbe);
    ROUTE("/gtw/cwai/Camera/", kAuth, camera_handler_, camera, OnvifGet);
    ROUTE("/gtw/cwai/Camera/", kAuth, camera_handler_, camera, OnvifSave);
    ROUTE("/gtw/cwai/Camera/", kAuth, camera_handler_, camera, GuangtieRegions);
    ROUTE("/gtw/cwai/Camera/", kAuth, camera_handler_, camera, GuangtieCameras);
    ROUTE("/gtw/cwai/Camera/", kAuth, camera_handler_, camera, GuangtieImport);
    // ── Camera ──────────────────────────────────────────────────────────
    ROUTE("/gtw/cwai/Camera/", kAuth, camera_handler_, camera, Add);
    ROUTE("/gtw/cwai/Camera/", kAuth, camera_handler_, camera, Update);
    ROUTE("/gtw/cwai/Camera/", kAuth, camera_handler_, camera, Page);
    ROUTE("/gtw/cwai/Camera/", kAuth, camera_handler_, camera, Delete);
    ROUTE("/gtw/cwai/Camera/", kAuth, camera_handler_, camera, BatchDelete);
    ROUTE_CONTEXT("/gtw/cwai/Camera/", kAuth, camera_handler_, camera, AddVideo);
    ROUTE("/gtw/cwai/Camera/", kAuth, camera_handler_, camera, GetPicture);
    ROUTE("/gtw/cwai/Camera/", kAuth, camera_handler_, camera, QueryUsbCameraList);
    ROUTE("/gtw/cwai/Camera/", kAuth, camera_handler_, camera, RuntimeStatus);
    ROUTE("/gtw/cwai/Camera/", kAuth, camera_handler_, camera, RuntimeStatusPage);
    ROUTE("/gtw/cwai/Camera/", kAuth, camera_handler_, camera, SelfCheck);

    // ── Camera group tree ───────────────────────────────────────────────
    ROUTE("/gtw/cwai/CameraGroup/", kAuth, camera_handler_, cameragroup, List);
    ROUTE("/gtw/cwai/CameraGroup/", kAuth, camera_handler_, cameragroup, Add);
    ROUTE("/gtw/cwai/CameraGroup/", kAuth, camera_handler_, cameragroup, Update);
    ROUTE("/gtw/cwai/CameraGroup/", kAuth, camera_handler_, cameragroup, Delete);
    ROUTE("/gtw/cwai/CameraGroup/", kAuth, camera_handler_, cameragroup, Assign);
    ROUTE("/gtw/cwai/CameraGroup/", kAuth, camera_handler_, cameragroup, Sort);
}

void ApiRouter::RegisterTaskRoutes() {
    // ── Task ──────────────────────────────────────────────────────────
    ROUTE("/gtw/cwai/Task/", kAuth, video_task_handler_, VideoTask, ModifyParam);
    ROUTE("/gtw/cwai/Task/", kAuth, video_task_handler_, VideoTask, QueryParam);
    ROUTE("/gtw/cwai/Task/", kAuth, video_task_handler_, VideoTask, ModifyArea);
    ROUTE("/gtw/cwai/Task/", kAuth, video_task_handler_, VideoTask, QueryArea);
    ROUTE("/gtw/cwai/Task/", kAuth, video_task_handler_, VideoTask, ModifyStrategy);
    ROUTE("/gtw/cwai/Task/", kAuth, video_task_handler_, VideoTask, QueryStrategy);
    ROUTE("/gtw/cwai/Task/", kAuth, video_task_handler_, VideoTask, SwitchTask);
    ROUTE("/gtw/cwai/Task/", kAuth, video_task_handler_, VideoTask, BatchSwitchTask);
    ROUTE("/gtw/cwai/Task/", kAuth, video_task_handler_, VideoTask, QuerySwitch);
    ROUTE("/gtw/cwai/Task/", kAuth, video_task_handler_, VideoTask, SaveOrUpdate);
    ROUTE("/gtw/cwai/Task/", kAuth, video_task_handler_, VideoTask, SelectConfigByAlgorithmId);
    ROUTE("/gtw/cwai/Task/", kAuth, video_task_handler_, VideoTask, SelectAllAlgorithmInfo);
    ROUTE("/gtw/cwai/Task/", kAuth, video_task_handler_, VideoTask, ListChannel);
    ROUTE("/gtw/cwai/Task/", kAuth, video_task_handler_, VideoTask, ApplyParamsBatch);
    ROUTE("/gtw/cwai/Task/", kAuth, video_task_handler_, VideoTask, Delete);
    ROUTE("/gtw/cwai/Task/", kAuth, video_task_handler_, VideoTask, BatchDelete);
    ROUTE("/gtw/cwai/Task/", kAuth, video_task_handler_, VideoTask, RunningDetail);
}

void ApiRouter::RegisterSystemRoutes() {
    // ── System ──────────────────────────────────────────────────────────
    ROUTE("/gtw/cwai/System/", kAuth, system_handler_, System, QueryDeviceInfo);
    ROUTE("/gtw/cwai/System/", kAuth, system_handler_, System, QueryHardwareResource);
    ROUTE("/gtw/cwai/System/", kAuth, system_handler_, System, QueryRuntimeMetrics);
    ROUTE("/gtw/cwai/System/", kAuth, system_handler_, System, QueryTime);
    ROUTE("/gtw/cwai/System/", kAuth, system_handler_, System, NTPDate);
    ROUTE("/gtw/cwai/System/", kAuth, system_handler_, System, ModifyTime);
    ROUTE("/gtw/cwai/System/", kAuth, system_handler_, System, ResetPictureQuality);
    ROUTE("/gtw/cwai/System/", kAuth, system_handler_, System, SetPictureQuality);
    ROUTE("/gtw/cwai/System/", kAuth, system_handler_, System, QueryPictureQuality);
    ROUTE("/gtw/cwai/System/", kAuth, system_handler_, System, ResetAlarmVideoDuration);
    ROUTE("/gtw/cwai/System/", kAuth, system_handler_, System, SetAlarmVideoDuration);
    ROUTE("/gtw/cwai/System/", kAuth, system_handler_, System, QueryAlarmVideoDuration);
    ROUTE("/gtw/cwai/System/", kAuth, system_handler_, System, ResetDevRestartParam);
    ROUTE("/gtw/cwai/System/", kAuth, system_handler_, System, ModifyDevRestartParam);
    ROUTE("/gtw/cwai/System/", kAuth, system_handler_, System, QueryDevRestartParam);
    ROUTE("/gtw/cwai/System/", kAuth, system_handler_, System, ResetSystem);
    ROUTE("/gtw/cwai/System/", kAuth, system_handler_, System, ExportFile);
    ROUTE("/gtw/cwai/System/", kAuth, system_handler_, System, CheckUpgradeSpace);
    ROUTE_CONTEXT("/gtw/cwai/System/", kAuth, system_handler_, System, Upgrade);
    ROUTE("/gtw/cwai/System/", kAuth, system_handler_, System, QueryModelAuthorization);
    ROUTE("/gtw/cwai/System/", kAuth, system_handler_, System, DownloadModelAuthorizationRequest);
    file_download_routes_.insert(util::ToLower("/gtw/cwai/System/DownloadModelAuthorizationRequest"));
    ROUTE_CONTEXT("/gtw/cwai/System/", kAuth, system_handler_, System, InstallModelAuthorization);
    ROUTE("/gtw/cwai/System/", kAuth, system_handler_, System, QuerySystemLogo);
    ROUTE("/gtw/cwai/System/", kAuth, system_handler_, System, SetSystemLogo);
    ROUTE("/gtw/cwai/System/", kAuth, system_handler_, System, QueryDeviceStatus);
    ROUTE("/gtw/cwai/System/", kAuth, system_handler_, System, ModifyDebugMode);
    ROUTE("/gtw/cwai/System/", kAuth, system_handler_, System, QueryDebugMode);
    ROUTE("/gtw/cwai/System/", kAuth, system_handler_, System, ModifyShiledActions);
    ROUTE("/gtw/cwai/System/", kAuth, system_handler_, System, QueryShiledActions);

    // Inference worker governor: read or update the process-wide worker budget.
    url_map_[util::ToLower("/gtw/cwai/System/InferenceScheduler")] = {
        kAuth, [](const std::string& jsonStr, std::error_condition& errc) {
            try {
                auto request = jsonStr.empty() ? nlohmann::json::object() : nlohmann::json::parse(jsonStr);
                auto& budget = WorkerBudget::Instance();
                if (request.contains("maxWorkers") || request.contains("maxWorkersPerModel") ||
                    request.contains("queueTimeoutMs")) {
                    const auto current       = budget.Stats();
                    const size_t max_workers = request.value("maxWorkers", current.capacity);
                    const size_t per_model   = request.value("maxWorkersPerModel", current.per_model_limit);
                    const int timeout_ms     = request.value("queueTimeoutMs", current.queue_timeout_ms);
                    budget.SetLimits(max_workers, per_model, timeout_ms);
                    budget.SaveToDisk(max_workers, per_model, timeout_ms);
                    if (service::ServiceRegistry::Instance().Has<service::IInferPoolService>()) {
                        service::ServiceRegistry::Instance()
                            .Get<service::IInferPoolService>()
                            .SetPerModelLimit(per_model);
                    }
                }

                const auto stats = budget.Stats();
                nlohmann::json data;
                data["maxWorkers"]         = stats.capacity;
                data["usedWorkers"]        = stats.used;
                data["waitingRequests"]    = stats.waiting;
                data["maxWorkersPerModel"] = stats.per_model_limit;
                data["queueTimeoutMs"]     = stats.queue_timeout_ms;
                data["evictions"]          = stats.evictions;
                data["timeouts"]           = stats.timeouts;
                data["byModel"]            = stats.by_model;

                nlohmann::json response;
                response["resCode"] = kServerRspSuccess;
                response["resData"] = std::move(data);
                response["resMsg"]  = nlohmann::json::array(
                    {{{"msgCode", "0"}, {"messageKey", "api.error.Success"}, {"msgText", "操作成功"}}});
                return response.dump(-1, ' ', false, nlohmann::json::error_handler_t::ignore);
            } catch (const std::exception& error) {
                errc = std::make_error_condition(std::errc::invalid_argument);
                nlohmann::json response;
                response["resCode"] = kServerRspFailed;
                response["resData"] = nullptr;
                response["resMsg"]  = nlohmann::json::array({{{"msgCode", "1"},
                                                              {"messageKey", "api.error.InvalidArgument"},
                                                              {"msgText", error.what()}}});
                return response.dump(-1, ' ', false, nlohmann::json::error_handler_t::ignore);
            }
        }};
    ROUTE("/gtw/cwai/System/", kAuth, system_handler_, System, ThreadDebugInfo);
    // Runtime inference backends compiled into this binary and usable on this
    // host. Lets the UI/ops distinguish "not built" from "built but the host
    // lacks the accelerator runtime".
    url_map_[util::ToLower("/gtw/cwai/System/InferenceBackends")] = {
        kAuth, [](const std::string&, std::error_condition&) {
            nlohmann::json rows = nlohmann::json::array();
            for (const auto& backend : nn::ListBackends()) {
                rows.push_back({{"device", nn::DeviceName(backend.device)},
                                {"name", backend.name},
                                {"vendor", backend.vendor},
                                {"compiled", backend.compiled},
                                {"hardwarePresent", backend.hardwarePresent},
                                {"runtimePresent", backend.runtimePresent},
                                {"available", backend.available},
                                {"selectable", backend.available},
                                {"detail", backend.detail}});
            }
            const auto host = nn::GetHostPlatformStatus();
            nlohmann::json host_json{
                {"architecture", host.architecture},
                {"os", host.os},
                {"cpuVendor", host.cpuVendor},
                {"cpuModel", host.cpuModel},
                {"nvidiaGpu", host.nvidiaGpu},
                {"amdGpu", host.amdGpu},
                {"amdNpu", host.amdNpu},
                {"intelGpu", host.intelGpu},
                {"intelNpu", host.intelNpu},
                {"rockchipNpu", host.rockchipNpu},
                {"sophonTpu", host.sophonTpu},
            };
            const auto decoder_json = [](media::VideoCodecType codec, const char* codec_name) {
                const auto capability   = media::VideoDecoder::Probe(codec);
                nlohmann::json backends = nlohmann::json::array();
                for (const auto& entry : capability.backends) {
                    backends.push_back({{"mode", entry.mode},
                                        {"backend", entry.backend},
                                        {"available", entry.available},
                                        {"hardware", entry.hardware},
                                        {"detail", entry.detail}});
                }
                return nlohmann::json{{"codec", codec_name},
                                      {"available", capability.available},
                                      {"preferredBackend", capability.backend},
                                      {"implementation", capability.implementation},
                                      {"detail", capability.detail},
                                      {"backends", std::move(backends)}};
            };
            nlohmann::json decoders = nlohmann::json::array();
            decoders.push_back(decoder_json(media::VideoCodecType::kH264, "h264"));
            decoders.push_back(decoder_json(media::VideoCodecType::kH265, "h265"));
            auto video_decoder = decoders.front();
            return OkJson({{"backends", std::move(rows)},
                           {"host", std::move(host_json)},
                           {"videoDecoder", std::move(video_decoder)},
                           {"videoDecoders", std::move(decoders)}});
        }};
    ROUTE("/gtw/cwai/System/", kAuth, system_handler_, System, QueryPopUpParam);
    ROUTE("/gtw/cwai/System/", kAuth, system_handler_, System, SetPopUpParam);
    ROUTE("/gtw/cwai/System/", kAuth, system_handler_, System, QueryHttpInterfaceParam);
    ROUTE("/gtw/cwai/System/", kAuth, system_handler_, System, SetHttpInterfaceParam);
    ROUTE("/gtw/cwai/System/", kAuth, system_handler_, System, QueryMqttAdapterParam);
    ROUTE("/gtw/cwai/System/", kAuth, system_handler_, System, SetMqttAdapterParam);
    ROUTE("/gtw/cwai/System/", kAuth, system_handler_, System, QueryRunModeParam);
    ROUTE("/gtw/cwai/System/", kAuth, system_handler_, System, ModifyRunModeParam);
    ROUTE("/gtw/cwai/System/", kAuth, system_handler_, System, QueryIotNetworkParam);
    ROUTE("/gtw/cwai/System/", kAuth, system_handler_, System, ModifyIotNetworkParam);
    ROUTE("/gtw/cwai/System/", kAuth, system_handler_, System, QueryDocumentUrl);
    ROUTE("/gtw/cwai/System/", kAuth, system_handler_, System, QueryResourceLimitParam);
    ROUTE("/gtw/cwai/System/", kAuth, system_handler_, System, SetResourceLimitParam);
    ROUTE("/gtw/cwai/System/", kAuth, system_handler_, System, DebugQuit);
    ROUTE("/gtw/cwai/System/", kAuth, system_handler_, System, DebugSystemMem);
    ROUTE("/gtw/cwai/System/", kAuth, system_handler_, System, Dict);

    // Account and role management (administrator only). These routes are
    // intentionally small admin operations rather than a second auth stack.
    url_map_[util::ToLower("/gtw/cwai/Auth/User/List")] = {
        kAuth, [](const std::string&, std::error_condition& errc) {
            if (!service::ServiceRegistry::Instance().Has<service::IAuthService>()) {
                errc = util::ErrorEnum::ServiceNotInit;
                return ErrorJson("Authentication service is not initialized");
            }
            auto& auth           = service::ServiceRegistry::Instance().Get<service::IAuthService>();
            nlohmann::json users = nlohmann::json::array();
            for (const auto& account : auth.ListUsers()) {
                users.push_back({{"user", account.user}, {"role", account.role}});
            }
            nlohmann::json data;
            data["total"] = users.size();
            data["rows"]  = std::move(users);
            return OkJson(std::move(data));
        }};
    url_map_[util::ToLower("/gtw/cwai/Auth/User/Save")] = {
        kAuth, [](const std::string& jsonStr, std::error_condition& errc) {
            if (!service::ServiceRegistry::Instance().Has<service::IAuthService>()) {
                errc = util::ErrorEnum::ServiceNotInit;
                return ErrorJson("Authentication service is not initialized");
            }
            try {
                const auto request = nlohmann::json::parse(jsonStr.empty() ? "{}" : jsonStr);
                const auto user    = request.value("user", std::string{});
                const auto role    = request.value("role", std::string{"readonly"});
                const auto passwd  = request.value("passwd", std::string{});
                auto& auth         = service::ServiceRegistry::Instance().Get<service::IAuthService>();
                const auto result  = auth.UpsertUser(user, passwd, role);
                if (result != util::ErrorEnum::Success) {
                    errc = result;
                    return ErrorJson("account update failed: " + std::to_string(static_cast<int>(result)),
                                     static_cast<int>(result));
                }
                return OkJson({{"user", user}, {"role", role}});
            } catch (const std::exception& error) {
                errc = util::ErrorEnum::ParameterException;
                return ErrorJson(error.what());
            }
        }};
    url_map_[util::ToLower("/gtw/cwai/Auth/User/Delete")] = {
        kAuth, [](const std::string& jsonStr, std::error_condition& errc) {
            if (!service::ServiceRegistry::Instance().Has<service::IAuthService>()) {
                errc = util::ErrorEnum::ServiceNotInit;
                return ErrorJson("Authentication service is not initialized");
            }
            try {
                const auto request = nlohmann::json::parse(jsonStr.empty() ? "{}" : jsonStr);
                const auto user    = request.value("user", std::string{});
                auto& auth         = service::ServiceRegistry::Instance().Get<service::IAuthService>();
                const auto result  = auth.DeleteUser(user);
                if (result != util::ErrorEnum::Success) {
                    errc = result;
                    return ErrorJson("account deletion failed: " + std::to_string(static_cast<int>(result)),
                                     static_cast<int>(result));
                }
                return OkJson({{"user", user}});
            } catch (const std::exception& error) {
                errc = util::ErrorEnum::ParameterException;
                return ErrorJson(error.what());
            }
        }};

    // Diagnostics bundle: logs plus configuration, produced by the same
    // bounded snapshot path used by the maintenance page.
    url_map_[util::ToLower("/gtw/cwai/System/Diagnostics")] = {
        kAuth, [](const std::string&, std::error_condition& errc) {
            if (!service::ServiceRegistry::Instance().Has<service::ISystemOperationService>()) {
                errc = util::ErrorEnum::ServiceNotInit;
                return ErrorJson("System operation service is not initialized");
            }
            std::string file_name;
            std::string file_url;
            auto& system_op = service::ServiceRegistry::Instance().Get<service::ISystemOperationService>();
            errc            = system_op.ExportLogs(file_name, file_url);
            if (errc != util::ErrorEnum::Success) {
                return ErrorJson("diagnostics export failed");
            }
            return OkJson({{"fileName", file_name}, {"fileUrl", file_url}});
        }};

    // One-click rollback. The heavy filesystem swap happens before the next
    // engine start so a running binary is never overwritten in place.
    url_map_[util::ToLower("/gtw/cwai/System/Rollback")] = {
        kAuth, [](const std::string& jsonStr, std::error_condition& errc) {
            try {
                const auto request       = nlohmann::json::parse(jsonStr.empty() ? "{}" : jsonStr);
                const bool dry_run       = request.value("dryRun", false);
                const auto active        = fs::path(path::GetAppBaseDir()).lexically_normal();
                const auto rollback_root = active.parent_path() / "cosmo-rollback";
                const bool available     = fs::is_directory(rollback_root) &&
                                       fs::is_regular_file(rollback_root / "scripts" / "start.sh");
                if (!available) {
                    errc = util::ErrorEnum::IDNotExist;
                    return ErrorJson("no rollback snapshot is available", static_cast<int>(errc.value()));
                }
                if (dry_run) {
                    return OkJson({{"available", true}, {"path", rollback_root.string()}});
                }
                if (!service::ServiceRegistry::Instance().Has<service::ISystemOperationService>()) {
                    errc = util::ErrorEnum::ServiceNotInit;
                    return ErrorJson("System operation service is not initialized");
                }
                const auto flag = fs::path(path::GetBaseDir()) / "rollback.requested";
                std::ofstream stream(flag, std::ios::out | std::ios::trunc);
                if (!stream) {
                    errc = util::ErrorEnum::FileOpenFailed;
                    return ErrorJson("cannot persist rollback request");
                }
                stream << rollback_root.string() << '\n';
                stream.close();
                service::ServiceRegistry::Instance().Get<service::ISystemOperationService>().RebootDevice(
                    "Interface rollback");
                return OkJson({{"accepted", true}, {"rebootRequired", true}});
            } catch (const std::exception& error) {
                errc = util::ErrorEnum::ParameterException;
                return ErrorJson(error.what());
            }
        }};
}

void ApiRouter::RegisterLibraryRoutes() {
    // ── Face Library ────────────────────────────────────────────────────────
    ROUTE("/gtw/cwai/Library/", kAuth, lib_handler_, Lib, ModifyFaceLib);
    ROUTE_CONTEXT("/gtw/cwai/Library/", kAuth, lib_handler_, Lib, ModifyFacePicLib);
    ROUTE("/gtw/cwai/Library/", kAuth, lib_handler_, Lib, QueryFaceLibInfo);
    ROUTE("/gtw/cwai/Library/", kAuth, lib_handler_, Lib, DeleteFaceLib);
    ROUTE("/gtw/cwai/Library/", kAuth, lib_handler_, Lib, QueryFaces);
    ROUTE("/gtw/cwai/Library/", kAuth, lib_handler_, Lib, DeletePerson);

    // ── Body Library ────────────────────────────────────────────────────────
    ROUTE("/gtw/cwai/BodyLibrary/", kAuth, body_lib_handler_, BodyLib, ModifyPersonLib);
    ROUTE("/gtw/cwai/BodyLibrary/", kAuth, body_lib_handler_, BodyLib, DeletePersonLib);
    ROUTE("/gtw/cwai/BodyLibrary/", kAuth, body_lib_handler_, BodyLib, QueryPersonLibInfo);
    ROUTE("/gtw/cwai/BodyLibrary/", kAuth, body_lib_handler_, BodyLib, QueryPersonPictures);
    ROUTE("/gtw/cwai/BodyLibrary/", kAuth, body_lib_handler_, BodyLib, AddLibPerson);
    ROUTE("/gtw/cwai/BodyLibrary/", kAuth, body_lib_handler_, BodyLib, BindTaskPersonLib);
    ROUTE("/gtw/cwai/BodyLibrary/", kAuth, body_lib_handler_, BodyLib, DeleteLibPerson);
    ROUTE_CONTEXT("/gtw/cwai/BodyLibrary/", kAuth, body_lib_handler_, BodyLib, DetectPerson);
    ROUTE("/gtw/cwai/BodyLibrary/", kAuth, body_lib_handler_, BodyLib, GetPersonPicture);

    // ── Things Library ────────────────────────────────────────────────────────
    ROUTE("/gtw/cwai/ThingsLibrary/", kAuth, things_lib_handler_, ThingsLib, ModifyThingsLib);
    ROUTE("/gtw/cwai/ThingsLibrary/", kAuth, things_lib_handler_, ThingsLib, DeleteThingsLib);
    ROUTE("/gtw/cwai/ThingsLibrary/", kAuth, things_lib_handler_, ThingsLib, QueryThingsLibInfo);
    ROUTE("/gtw/cwai/ThingsLibrary/", kAuth, things_lib_handler_, ThingsLib, QueryThingsPictures);
    ROUTE("/gtw/cwai/ThingsLibrary/", kAuth, things_lib_handler_, ThingsLib, GetThingsPicture);
    ROUTE_CONTEXT("/gtw/cwai/ThingsLibrary/", kAuth, things_lib_handler_, ThingsLib, AddLibThings);
    ROUTE("/gtw/cwai/ThingsLibrary/", kAuth, things_lib_handler_, ThingsLib, BindTaskThingsLib);
    ROUTE("/gtw/cwai/ThingsLibrary/", kAuth, things_lib_handler_, ThingsLib, DeleteLibThings);
}

void ApiRouter::RegisterFileRoutes() {
    // ── File Import ──────────────────────────────────────────────────────
    ROUTE_CONTEXT("/gtw/cwai/File/", kAuth, import_file_handler_, service, ImportFile);
    ROUTE("/gtw/cwai/File/", kAuth, import_file_handler_, service, QueryImportStatus);
}

void ApiRouter::RegisterAudioRoutes() {
    // ── Audio ──────────────────────────────────────────────────────────
    ROUTE("/gtw/cwai/Audio/", kAuth, audio_handler_, Audio, QueryLocalAudioOut);
    ROUTE("/gtw/cwai/Audio/", kAuth, audio_handler_, Audio, SetLocalAudioOut);
    ROUTE("/gtw/cwai/Audio/", kAuth, audio_handler_, Audio, QueryAudioFile);
    ROUTE("/gtw/cwai/Audio/", kAuth, audio_handler_, Audio, DeleteAudioFile);
    ROUTE("/gtw/cwai/Audio/", kAuth, audio_handler_, Audio, ModifyAudioDevice);
    ROUTE("/gtw/cwai/Audio/", kAuth, audio_handler_, Audio, QueryAudioDevice);
    ROUTE("/gtw/cwai/Audio/", kAuth, audio_handler_, Audio, DeleteAudioDevice);
    ROUTE("/gtw/cwai/Audio/", kAuth, audio_handler_, Audio, TestAudioDevice);
}

void ApiRouter::RegisterLinkageRoutes() {
    // ── Linkage ──────────────────────────────────────────────────────
    ROUTE("/gtw/cwai/AlarmStrage/", kAuth, linkage_handler_, Linkage, Storages);
    ROUTE("/gtw/cwai/AlarmStrage/", kAuth, linkage_handler_, Linkage, Add);
    ROUTE("/gtw/cwai/AlarmStrage/", kAuth, linkage_handler_, Linkage, Delete);
    ROUTE("/gtw/cwai/AlarmStrage/", kAuth, linkage_handler_, Linkage, Update);
    ROUTE("/gtw/cwai/AlarmStrage/", kAuth, linkage_handler_, Linkage, Page);
    ROUTE("/gtw/cwai/AlarmStrage/", kAuth, linkage_handler_, Linkage, Switch);
}

void ApiRouter::RegisterLiveStreamRoutes() {
    // ── Live Stream ──────────────────────────────────────────────────────
    ROUTE("/gtw/cwai/LiveStream/", kAuth, live_stream_handler_, LiveStream, RequestLiveStream);
    ROUTE("/gtw/cwai/LiveStream/", kAuth, live_stream_handler_, LiveStream, StreamKeepAlive);
    ROUTE("/gtw/cwai/LiveStream/", kAuth, live_stream_handler_, LiveStream, StreamStop);
}

void ApiRouter::RegisterOnboardingRoutes() {
    // ── Onboarding Guide ──────────────────────────────────────────────────
    ROUTE("/gtw/cwai/Onboarding/", kNoAuth, onboarding_handler_, Onboarding, Status);
    ROUTE("/gtw/cwai/Onboarding/", kNoAuth, onboarding_handler_, Onboarding, Complete);
    ROUTE("/gtw/cwai/Onboarding/", kAuth, onboarding_handler_, Onboarding, Reset);
}

bool ApiRouter::ResolveFileDownload(const std::string& json_response, RequestDispatchResponse& response) {
    auto doc = nlohmann::json::parse(json_response, nullptr, false);
    if (doc.is_object() && doc.contains("filePath") && doc["filePath"].is_string()) {
        const auto file_path = doc["filePath"].get<std::string>();
        std::string resolved_path;
        if (file_path.empty() || !ResolveManagedTemporaryDownload(file_path, resolved_path)) {
            LOG_WARN("{}", "Reject unmanaged download response path");
            return false;
        }

        std::string file_name = fs::path(resolved_path).filename().string();
        if (doc.contains("fileName") && doc["fileName"].is_string()) {
            const auto candidate_name = doc["fileName"].get<std::string>();
            if (path::IsSafePathComponent(candidate_name)) {
                file_name = candidate_name;
            }
        }

        response.file_path              = std::move(resolved_path);
        response.file_name              = std::move(file_name);
        response.delete_file_after_send = true;
        response.body.clear();
        return true;
    }
    return false;
}

bool ApiRouter::SupportsRoute(const std::string& interface) {
    auto it = url_map_.find(util::ToLower(interface));
    if (it == url_map_.end()) {
        return false;
    }
    return true;
}

RequestAdmission ApiRouter::InspectRequest(RequestDispatchContext& context, bool require_known_route) {
    // Always discard caller-provided identity before evaluating transport
    // credentials. Resource ownership and admission quotas may only use the
    // server-derived principal populated below.
    context.principal.clear();
    const auto expected_transport =
        MessageFromType::MessageFromMqtt == from_ ? RequestTransport::kMqtt : RequestTransport::kHttp;
    if (context.transport != expected_transport) {
        return RequestAdmission::kUnauthorized;
    }

    InterfaceMsgAuthType auth_type = InterfaceMsgAuthType::Mtk;
    if (!require_known_route) {
        if (RequestTransport::kHttp != context.transport) {
            return RequestAdmission::kUnauthorized;
        }
    } else {
        auto it = url_map_.find(util::ToLower(context.uri));
        if (it == url_map_.end()) {
            return RequestAdmission::kRouteNotFound;
        }
        auth_type = it->second.authType;
    }

    if (!CredentialValid(context, auth_type)) {
        return RequestAdmission::kUnauthorized;
    }
    return RequestAdmission::kAllowed;
}

bool ApiRouter::DispatchRequest(const RequestDispatchContext& context, const std::string& message,
                                std::string& response) {
    std::error_condition errc = util::ErrorEnum::Success;

    RequestDispatchContext authorized_context = context;
    const auto admission                      = InspectRequest(authorized_context, true);
    if (RequestAdmission::kUnauthorized == admission) {
        errc     = util::ErrorEnum::AuthFailed;
        response = detail::ErroResult("Auth Failed", errc);
        return false;
    }
    if (RequestAdmission::kRouteNotFound == admission) {
        errc     = util::ErrorEnum::InterfaceNotSupport;
        response = detail::ErroResult("Interface Not Support", errc);
        return false;
    }

    const auto route = util::ToLower(context.uri);
    if (runtime::IsIsolatedRuntime() && runtime::IsHostManagementRoute(route)) {
        errc     = util::ErrorEnum::OperationNotSupport;
        response = detail::ErroResult("Host management is disabled in isolated runtime", errc);
        return false;
    }
    auto it = url_map_.find(route);
    if (it->second.context_func) {
        response = it->second.context_func(authorized_context, message, errc);
    } else {
        response = it->second.func(message, errc);
    }
    return true;
}

bool ApiRouter::DispatchRequestResponse(const RequestDispatchContext& context, const std::string& message,
                                        RequestDispatchResponse& response) {
    if (!DispatchRequest(context, message, response.body)) {
        return false;
    }
    if (context.transport != RequestTransport::kHttp ||
        file_download_routes_.count(util::ToLower(context.uri)) == 0) {
        return true;
    }
    const auto result = nlohmann::json::parse(response.body, nullptr, false);
    if (result.is_object() && result.value("resCode", kServerRspFailed) != kServerRspSuccess) {
        // Preserve business-policy failures such as DefaultCantBeExport. Only a
        // successful export is required to resolve to a managed attachment.
        return true;
    }
    if (!ResolveFileDownload(response.body, response)) {
        // A successful handler response may contain an internal temporary path.
        // Never return that path to the client when it cannot be converted into
        // a managed download.
        std::error_condition errc = util::ErrorEnum::FileOpenFailed;
        response.body             = detail::ErroResult("Export file is unavailable for download", errc);
    }
    return true;
}

bool ApiRouter::DispatchRequest(const std::string& interface, const std::string& credential,
                                const std::string& message, std::string& response) {
    RequestDispatchContext context;
    context.uri        = interface;
    context.credential = credential;
    context.transport =
        MessageFromType::MessageFromMqtt == from_ ? RequestTransport::kMqtt : RequestTransport::kHttp;
    return DispatchRequest(context, message, response);
}

bool ApiRouter::CredentialValid(RequestDispatchContext& context, InterfaceMsgAuthType interface_auth_type) {
    if (InterfaceMsgAuthType::None == interface_auth_type) {
        return true;
    }

    if (InterfaceMsgAuthType::Mtk != interface_auth_type) {
        return false;
    }

    if (RequestTransport::kMqtt == context.transport) {
        return true;
    }

    // If IAuthService is not registered, we cannot authenticate the request.
    if (!service::ServiceRegistry::Instance().Has<service::IAuthService>()) {
        return false;
    }
    auto& auth = service::ServiceRegistry::Instance().Get<service::IAuthService>();
    if (!auth.ResolveSession(context.credential, context.principal, context.role) ||
        context.principal.empty()) {
        return false;
    }
    return AuthorizeRequest(context);
}

bool ApiRouter::AuthorizeRequest(const RequestDispatchContext& context) const {
    const auto& role = context.role;
    if (role.empty() || role == "admin") {
        return true;
    }

    const auto route = util::ToLower(context.uri);
    const bool admin_only =
        ContainsAny(route, {"/auth/user/", "/system/upgrade", "/system/rollback", "/system/resetsystem",
                            "/system/installmodelauthorization", "/system/debug", "/system/exportfile"});
    if (admin_only) {
        LOG_WARN("Role '{}' denied administrator route {}", role, context.uri);
        return false;
    }

    if (role == "operator") {
        return true;
    }

    const bool write_operation = ContainsAny(
        route, {"add",     "update",   "delete", "modify", "set",    "upload",  "install", "reset",
                "upgrade", "rollback", "start",  "stop",   "enable", "disable", "create",  "remove",
                "import",  "save",     "switch", "reboot", "cancel", "restore"});
    if (write_operation) {
        LOG_WARN("Read-only role denied write route {}", context.uri);
        return false;
    }
    return true;
}

MessageHandler& ApiRouter::Handler() {
    return *handler_;
}

}  // namespace cosmo
