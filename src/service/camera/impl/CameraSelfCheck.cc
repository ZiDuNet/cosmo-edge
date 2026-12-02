#include <algorithm>
#include <chrono>
#include <string>
#include <vector>

#include "media/PixelFormat.h"
#include "media/VideoFrame.h"
#include "service/algorithm/IAlgorithmQuery.h"
#include "service/camera/impl/CameraServiceImpl.h"
#include "service/detail/ServiceRegistry.h"
#include "service/media/IPicTaskDetect.h"
#include "service/media/IPicTaskLifecycle.h"
#include "service/media/IVideoFrameCodec.h"
#include "service/task/ITaskQuery.h"
#include "util/Log.h"
#include "util/TimeUtil.h"
#include "util/UuidUtil.h"

namespace cosmo::service {

namespace {

    using SteadyClock = std::chrono::steady_clock;

    int64_t ElapsedMs(SteadyClock::time_point started) {
        return std::chrono::duration_cast<std::chrono::milliseconds>(SteadyClock::now() - started).count();
    }

    std::string PixelFormatName(media::PixelFormat format) {
        switch (format) {
            case media::PixelFormat::PIXEL_RGB8:
                return "RGB8";
            case media::PixelFormat::PIXEL_RGBA8:
                return "RGBA8";
            case media::PixelFormat::PIXEL_BGR8:
                return "BGR8";
            case media::PixelFormat::PIXEL_BGRA8:
                return "BGRA8";
            case media::PixelFormat::PIXEL_YUYV:
                return "YUYV";
            case media::PixelFormat::PIXEL_YVYU:
                return "YVYU";
            case media::PixelFormat::PIXEL_UYVY:
                return "UYVY";
            case media::PixelFormat::PIXEL_I420:
                return "I420";
            case media::PixelFormat::PIXEL_NV12:
                return "NV12";
            case media::PixelFormat::PIXEL_NV21:
                return "NV21";
            case media::PixelFormat::PIXEL_RGB32F:
                return "RGB32F";
            case media::PixelFormat::PIXEL_RGBA32F:
                return "RGBA32F";
            case media::PixelFormat::PIXEL_BGR32F:
                return "BGR32F";
            case media::PixelFormat::PIXEL_BGRA32F:
                return "BGRA32F";
            case media::PixelFormat::PIXEL_UNKNOWN:
            default:
                return "UNKNOWN";
        }
    }

    CameraSelfCheckStage MakeStage(const std::string& key, const std::string& state,
                                   const std::string& reason, const std::string& detail,
                                   SteadyClock::time_point started) {
        return {key, state, reason, detail, ElapsedMs(started)};
    }

    void AddRecommendation(CameraSelfCheckReport& report, const std::string& recommendation) {
        if (recommendation.empty()) {
            return;
        }
        if (std::find(report.recommendations.begin(), report.recommendations.end(), recommendation) ==
            report.recommendations.end()) {
            report.recommendations.push_back(recommendation);
        }
    }

    class ScopedPictureTask {
    public:
        explicit ScopedPictureTask(std::string task_id) : task_id_(std::move(task_id)) {}
        ~ScopedPictureTask() {
            if (task_id_.empty() || !ServiceRegistry::Instance().Has<IPicTaskLifecycle>()) {
                return;
            }
            try {
                ServiceRegistry::Instance().Get<IPicTaskLifecycle>().TaskDelete(task_id_);
            } catch (const std::exception& error) {
                LOG_WARN("[selfcheck/{}] temporary task cleanup failed: {}", task_id_, error.what());
            }
        }

        ScopedPictureTask(const ScopedPictureTask&)            = delete;
        ScopedPictureTask& operator=(const ScopedPictureTask&) = delete;

    private:
        std::string task_id_;
    };

    CameraSelfCheckStage CheckModel(const CameraRuntimeStatus& runtime, const VideoFramePtr& frame,
                                    const std::string& algorithm_code, CameraSelfCheckReport& report) {
        auto started        = SteadyClock::now();
        auto& model         = report.model;
        model.algorithmCode = algorithm_code;
        if (!frame || !frame->Active()) {
            model.status = "skipped";
            return MakeStage("model", "skipped", "not_attempted", "", started);
        }

        const auto task = std::find_if(runtime.tasks.begin(), runtime.tasks.end(), [&](const auto& item) {
            return item.algorithmId == algorithm_code || item.taskId == algorithm_code;
        });
        bool live_task_disabled = false;
        if (task != runtime.tasks.end()) {
            model.boundToCamera   = true;
            model.taskId          = task->taskId;
            model.algorithmName   = task->algorithmName;
            model.ready           = task->ready;
            model.inferenceMs     = task->averageNodeDurationMs;
            model.failedNodeCount = static_cast<size_t>(std::max(task->failedNodes, 0));
            live_task_disabled    = !task->enabled || task->runtimeState == "inactive";

            if (task->runtimeState == "failed" || task->failedNodes > 0) {
                model.status = "failed";
                AddRecommendation(report, "inspect_failed_node");
                return MakeStage("model", "failed", task->failedNodes > 0 ? "node_failed" : "task_failed",
                                 task->taskId, started);
            }
            if (task->runtimeState == "running" && task->ready) {
                model.status = "passed";
                return MakeStage("model", "passed", "live_inference_healthy", task->taskId, started);
            }
            if (!task->ready || task->runtimeState == "starting") {
                model.status = "skipped";
                AddRecommendation(report, "wait_and_rerun");
                return MakeStage("model", "skipped", "task_not_ready", task->taskId, started);
            }
        }

        MsgTaskConfig task_config;
        if (model.boundToCamera && !model.taskId.empty() && ServiceRegistry::Instance().Has<ITaskQuery>()) {
            if (!ServiceRegistry::Instance().Get<ITaskQuery>().GetTaskParam(runtime.videoChannelId,
                                                                            model.taskId, task_config)) {
                LOG_WARN("[selfcheck/{}] cannot read task config for {}", runtime.videoChannelId,
                         model.taskId);
            }
        }

        if (!ServiceRegistry::Instance().Has<IVideoFrameCodec>()) {
            model.status = "failed";
            AddRecommendation(report, "check_inference_services");
            return MakeStage("model", "failed", "inference_service_unavailable", "", started);
        }
        const auto jpeg  = ServiceRegistry::Instance().Get<IVideoFrameCodec>().EncodeJpeg(frame, 90);
        report.jpegBytes = jpeg.size();
        if (jpeg.empty()) {
            model.status = "failed";
            AddRecommendation(report, "check_decoder_and_frame");
            return MakeStage("model", "failed", "image_encode_failed", "", started);
        }

        if (!ServiceRegistry::Instance().Has<IAlgorithmQuery>() ||
            !ServiceRegistry::Instance().Has<IPicTaskDetect>() ||
            !ServiceRegistry::Instance().Has<IPicTaskLifecycle>()) {
            model.status = "failed";
            AddRecommendation(report, "check_inference_services");
            return MakeStage("model", "failed", "inference_service_unavailable", "", started);
        }
        auto algorithm = ServiceRegistry::Instance().Get<IAlgorithmQuery>().GetAlgorithm(algorithm_code);
        if (!algorithm) {
            model.status = "failed";
            AddRecommendation(report, "check_model_algorithm");
            return MakeStage("model", "failed", "algorithm_not_found", algorithm_code, started);
        }
        if (model.algorithmName.empty()) {
            model.algorithmName = algorithm->algorithmName;
        }

        const auto temporary_id = "selfcheck-" + util::GenerateUUID();
        ScopedPictureTask temporary_task(temporary_id);

        MsgPTaskCreateRecv create;
        create.taskId        = temporary_id;
        create.algorithmCode = algorithm_code;
        create.algorithmName = model.algorithmName;
        create.taskConfig    = task_config;
        std::error_condition create_error;
        ServiceRegistry::Instance().Get<IPicTaskDetect>().ProcessPTaskCreate(create, create_error);
        if (create_error.value() != 0) {
            model.status = "failed";
            if (live_task_disabled) {
                AddRecommendation(report, "enable_task_for_live_check");
                return MakeStage("model", "failed", "task_disabled", model.taskId, started);
            }
            if (create_error == util::ErrorEnum::ActionFailed) {
                AddRecommendation(report, "enable_task_for_live_check");
                return MakeStage("model", "failed", "algorithm_not_picture_compatible",
                                 create_error.message(), started);
            }
            AddRecommendation(report, "check_model_backend_and_memory");
            return MakeStage("model", "failed", "temporary_task_create_failed", create_error.message(),
                             started);
        }

        MsgPTaskDetectPicRecv request;
        request.taskId        = temporary_id;
        request.algorithmCode = algorithm_code;
        request.imageData     = jpeg;
        request.needRetImg    = false;
        request.resultMode    = "debug";
        request.requestId     = "selfcheck-" + util::GenerateUUID();
        MsgPTaskDetectPicSend response;
        response.resData.algorithmCode = algorithm_code;
        response.resData.status        = "failed";
        const auto infer_started       = SteadyClock::now();
        const auto infer_status =
            ServiceRegistry::Instance().Get<IPicTaskDetect>().DetectPic(temporary_id, request, response);
        model.inferenceMs = ElapsedMs(infer_started);
        model.targetCount = response.resData.targetList.size();
        model.nodeCount   = response.resData.nodes.size();
        model.failedNodeCount =
            static_cast<size_t>(std::count_if(response.resData.nodes.begin(), response.resData.nodes.end(),
                                              [](const auto& node) { return node.status == "failed"; }));
        model.errorNodeId = response.resData.errorNodeId;

        if (infer_status != util::ErrorEnum::Success || response.resData.status != "completed") {
            model.status = "failed";
            AddRecommendation(
                report, model.errorNodeId.empty() ? "check_model_backend_and_memory" : "inspect_failed_node");
            return MakeStage("model", "failed",
                             model.errorNodeId.empty() ? "inference_failed" : "node_failed",
                             model.errorNodeId, started);
        }
        if (model.failedNodeCount > 0) {
            model.status = "failed";
            AddRecommendation(report, "inspect_failed_node");
            return MakeStage("model", "failed", "node_failed", model.errorNodeId, started);
        }

        model.status = "passed";
        return MakeStage("model", "passed", "inference_completed", "", started);
    }

}  // namespace

util::ErrorEnum CameraServiceImpl::SelfCheck(const std::string& videoChannelId,
                                             const std::string& algorithmCode, int timeoutMs,
                                             CameraSelfCheckReport& report) {
    if (videoChannelId.empty()) {
        return util::ErrorEnum::InvalidParam;
    }
    CameraRuntimeStatus runtime;
    const auto status_error = GetRuntimeStatus(videoChannelId, runtime);
    if (status_error != util::ErrorEnum::Success) {
        return status_error;
    }

    const auto total_started = SteadyClock::now();
    report                   = {};
    report.checkId           = util::GenerateUUID();
    report.videoChannelId    = runtime.videoChannelId;
    report.channelName       = runtime.channelName;
    report.startedAtMs       = util::GetMilliseconds();
    report.decoder           = runtime.decoder;
    report.decoderBackend    = runtime.decoderBackend;
    report.width             = runtime.width;
    report.height            = runtime.height;
    report.codec             = runtime.codec;
    report.stages.reserve(4);

    const auto access_started = SteadyClock::now();
    const bool access_ok      = runtime.access.state == "online";
    report.stages.push_back(
        MakeStage("access", access_ok ? "passed" : "failed", runtime.access.reason, "", access_started));
    if (!access_ok) {
        AddRecommendation(report, "check_source_and_credentials");
        AddRecommendation(report, "check_source_network");
    }

    const auto capture_started = SteadyClock::now();
    VideoFramePtr frame;
    if (!access_ok) {
        report.stages.push_back(MakeStage("capture", "skipped", "access_not_online", "", capture_started));
    } else {
        const int capture_timeout = std::clamp(timeoutMs, 3000, 15000);
        frame                     = CaptureImage(videoChannelId, capture_timeout);
        if (frame) {
            report.stages.push_back(MakeStage("capture", "passed", "frame_ready", "", capture_started));
        } else {
            report.stages.push_back(MakeStage("capture", "failed", "no_frame_received", "", capture_started));
            AddRecommendation(report, "check_stream_playable");
            AddRecommendation(report, "check_source_network");
        }
    }

    const auto decode_started = SteadyClock::now();
    if (!frame || !frame->Active() || frame->GetWidth() == 0 || frame->GetHeight() == 0) {
        report.stages.push_back(MakeStage("decode", "skipped", "no_valid_frame", "", decode_started));
        if (frame && (!frame->Active() || frame->GetWidth() == 0 || frame->GetHeight() == 0)) {
            AddRecommendation(report, "check_decoder_and_frame");
        }
    } else {
        report.width       = static_cast<int>(frame->GetWidth());
        report.height      = static_cast<int>(frame->GetHeight());
        report.pixelFormat = PixelFormatName(frame->GetPixelFormat());
        report.stages.push_back(
            MakeStage("decode", "passed", "frame_valid", report.pixelFormat, decode_started));
    }

    if (!frame || !frame->Active()) {
        if (algorithmCode.empty()) {
            report.model.status = "skipped";
            report.stages.push_back(
                MakeStage("model", "skipped", "no_model_selected", "", SteadyClock::now()));
        } else {
            report.model.algorithmCode = algorithmCode;
            report.model.status        = "skipped";
            report.stages.push_back(MakeStage("model", "skipped", "not_attempted", "", SteadyClock::now()));
        }
    } else if (algorithmCode.empty()) {
        report.model.status = "skipped";
        report.stages.push_back(MakeStage("model", "skipped", "no_model_selected", "", SteadyClock::now()));
    } else {
        report.stages.push_back(CheckModel(runtime, frame, algorithmCode, report));
    }

    report.completedAtMs = util::GetMilliseconds();
    report.durationMs    = ElapsedMs(total_started);
    const bool failed    = std::any_of(report.stages.begin(), report.stages.end(),
                                       [](const auto& stage) { return stage.state == "failed"; });
    const bool skipped   = std::any_of(report.stages.begin(), report.stages.end(),
                                       [](const auto& stage) { return stage.state == "skipped"; });
    report.overall       = failed ? "failed" : skipped ? "attention" : "passed";
    return util::ErrorEnum::Success;
}

}  // namespace cosmo::service
