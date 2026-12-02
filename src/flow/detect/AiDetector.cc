// AiDetector.cc — Core detection logic: init, inference, filtering, and thread lifecycle.
// Parameter management is in AiDetectorParam.cc.
// Target area marking and history is in AiDetectorTarget.cc.
// Channel/task lifecycle management is in AiDetectorTask.cc.

#include "flow/detect/AiDetector.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <sstream>
#include <unordered_map>

#include "nn/core/inference_pipeline_metrics.h"
#include "service/detail/ServiceRegistry.h"
#include "service/model/IModelPathMapping.h"
#include "service/system/IConfigReadService.h"
#include "service/system/IHardwareQuery.h"
#include "util/EnvUtil.h"
#include "util/Log.h"
#include "util/SafeParse.h"
#include "util/TimeUtil.h"
#include "util/UuidUtil.h"
#include "util/dto/ActionCodes.h"

static constexpr const char* kTag = "AI-DETECTER ";
namespace cosmo {

namespace {
    constexpr const char* kEnvMaxReuse     = "COSMO_AI_DETECTOR_MAX_REUSE";
    constexpr const char* kEnvFpsBudget    = "COSMO_AI_DETECTOR_FPS_BUDGET";
    constexpr const char* kEnvReuseProfile = "COSMO_AI_DETECTOR_REUSE_PROFILE";
    constexpr size_t kMaxRuntimeReuseLimit = 64;

    std::string SanitizeEnvSuffix(const std::string& raw) {
        std::string suffix;
        suffix.reserve(raw.size());
        for (unsigned char ch : raw) {
            suffix.push_back(std::isalnum(ch) ? static_cast<char>(std::toupper(ch)) : '_');
        }
        return suffix;
    }

    std::string LookupPlacementEnv(const char* base_key, const std::string& alg_code) {
        const auto suffix = SanitizeEnvSuffix(alg_code);
        if (!suffix.empty()) {
            const auto alg_key = std::string(base_key) + "_" + suffix;
            const auto value   = util::GetEnvOrDefault(alg_key.c_str(), "");
            if (!value.empty()) {
                return value;
            }
        }
        return util::GetEnvOrDefault(base_key, "");
    }

    size_t LookupMaxReuseCount(const std::string& alg_code) {
        const auto raw_value = LookupPlacementEnv(kEnvMaxReuse, alg_code);
        if (raw_value.empty()) {
            return kMaxReuseHardLimit;
        }

        size_t parsed = 0;
        if (!ai_detector_fps::ParsePositiveSize(raw_value, parsed)) {
            LOG_WARN("{}Invalid {} value:{}, fallback:{}", kTag, kEnvMaxReuse, raw_value, kMaxReuseHardLimit);
            return kMaxReuseHardLimit;
        }
        return std::clamp(parsed, static_cast<size_t>(1), kMaxRuntimeReuseLimit);
    }

    ai_detector_fps::ReuseProfile BackendDefaultReuseProfile() {
#ifdef COSMO_NN_USE_RKNN_BACKEND
        return ai_detector_fps::RknnDefaultReuseProfile();
#else
        return ai_detector_fps::DefaultReuseProfile();
#endif
    }

    // Per-algCode fps budget overrides for instance placement. Unlisted algCodes fall back to
    // kDefaultInstanceFpsBudget. Populate from per-model stress-test results.
    float LookupInstanceFpsBudget(const std::string& alg_code) {
        const auto raw_value = LookupPlacementEnv(kEnvFpsBudget, alg_code);
        if (!raw_value.empty()) {
            const float parsed = util::ParseFloat(raw_value, -1.0f);
            if (ai_detector_fps::HasConfiguredFps(parsed)) {
                return parsed;
            }
            LOG_WARN("{}Invalid {} value:{}, fallback:{}", kTag, kEnvFpsBudget, raw_value,
                     kDefaultInstanceFpsBudget);
        }

        static const std::unordered_map<std::string, float> kAlgFpsBudget = {
            // {"45626", 36.0f},
        };
        const auto it = kAlgFpsBudget.find(alg_code);
        return (it != kAlgFpsBudget.end()) ? it->second : kDefaultInstanceFpsBudget;
    }

    ai_detector_fps::ReuseProfile LookupReuseProfile(const std::string& alg_code) {
        const auto raw_value = LookupPlacementEnv(kEnvReuseProfile, alg_code);
        if (raw_value.empty()) {
            return BackendDefaultReuseProfile();
        }

        auto profile = ai_detector_fps::ParseReuseProfile(raw_value);
        if (profile.empty()) {
            LOG_WARN("{}Invalid {} value:{}, fallback to default reuse profile", kTag, kEnvReuseProfile,
                     raw_value);
            return BackendDefaultReuseProfile();
        }
        return profile;
    }

    std::string ReuseProfileToString(const ai_detector_fps::ReuseProfile& profile) {
        if (profile.empty()) {
            return "formula";
        }

        std::ostringstream oss;
        for (size_t i = 0; i < profile.size(); ++i) {
            if (i > 0) {
                oss << ",";
            }
            oss << profile[i].max_fps << ":" << profile[i].reuse_count;
        }
        return oss.str();
    }
}  // namespace

AiDetector::~AiDetector() {
    is_detector_inst_initialized_ = false;
    LOG_INFO("{}[{} {}] Stop", kTag, name_, uuid);
    AiDetector::Stop();
    if (detector_) {
        if (running) {
            running = false;
            stop();
        }

        while (data_queue->RestSize() > 0) {
            data_queue->Pop();
        }

        detector_.reset();
        detector_ = nullptr;

        channel_list_.clear();
        task_histories_.clear();
        overview_rec_insts_.clear();
        task_areas_.clear();
    }
    LOG_INFO("{}[{} {}] Delete", kTag, name_, uuid);
}

AiDetector::AiDetector(ActionNode& action)
    : AlgActionBase(AlgActionType::AlgActionAiDetect, action, "", "", action.atomicCode + " AiDetector") {
    action_status = util::ErrorEnum::ActionReady;
    data_queue->SetMaxSize(30);
    alg_code_   = action.atomicCode;
    input_size_ = action.input_size;
    name_       = action.atomicCode;
    uuid        = util::GenerateUUID();

    // Admit the first frame immediately. AiSdkInit replaces this with the
    // loaded model's bounded batch before the next queue drain.
    batch_count_         = 1;
    max_reuse_count_     = LookupMaxReuseCount(alg_code_);
    instance_fps_budget_ = LookupInstanceFpsBudget(alg_code_);
    reuse_profile_       = LookupReuseProfile(alg_code_);
    data_queue->SetMaxSize(8);

    LOG_INFO("{}[{} {}] Init MaxReuse:{} BatchCount:{} FpsBudget:{} ReuseProfile:{}", kTag, name_, uuid,
             max_reuse_count_, batch_count_, instance_fps_budget_, ReuseProfileToString(reuse_profile_));
}

bool AiDetector::AiSdkInit() {
    if (detector_) {
        LOG_INFO("{}[{} {}] Sdk Have Init", kTag, name_, uuid);
        return true;
    }

    constexpr int kMaxRetryBeforeDelay  = 3;
    constexpr int64_t kRetryIntervalMs  = 30 * 1000;
    constexpr int64_t kRequiredGpuMemMB = 512;

    if (init_retry_count_ >= kMaxRetryBeforeDelay) {
        auto now = util::GetMilliseconds();
        if ((now - last_init_fail_time_ms_) < kRetryIntervalMs) {
            return false;
        }
        LOG_INFO("{}[{} {}] Init retry after {}s cooldown (retryCount:{})", kTag, name_, uuid,
                 kRetryIntervalMs / 1000, init_retry_count_);
    }

#ifndef COSMO_NN_USE_HOST_BACKEND
    auto availMB =
        service::ServiceRegistry::Instance().Get<service::IHardwareQuery>().GetAvailableGpuMemoryMB();
    if (availMB >= 0 && availMB < kRequiredGpuMemMB) {
        LOG_WARN("{}[{} {}] Insufficient GPU memory, skipping model load. Available:{}MB Required:{}MB", kTag,
                 name_, uuid, availMB, kRequiredGpuMemMB);
        init_retry_count_++;
        last_init_fail_time_ms_ = util::GetMilliseconds();
        return false;
    }
#else
    static_cast<void>(kRequiredGpuMemMB);
#endif

    std::string cfgPath   = "";
    std::string modelPath = "";
    auto cfgRet = service::ServiceRegistry::Instance().Get<service::IModelPathMapping>().GetModelCfg(
        alg_code_, cfgPath, modelPath);
    if (!cfgRet) {
        LOG_WARN("{}Get Model Configure Failed. AlgCode:{} code:{}", kTag, alg_code_, cfgRet);
        return false;
    }
    LOG_INFO("{}cfgPath:{}, modelPath:{}", kTag, cfgPath, modelPath);
    detector_ = std::make_shared<AiDetectorUnify>(alg_code_, cfgPath, modelPath);
    auto ret  = detector_->Init(input_size_);
    if (util::ErrorEnum::Success != ret) {
        detector_.reset();
        detector_     = nullptr;
        action_status = ret;
        init_retry_count_++;
        last_init_fail_time_ms_ = util::GetMilliseconds();
        LOG_WARN("{}[{} {}] {} Sdk Init Failed Get Ret {} (retryCount:{})", kTag, name_, uuid, alg_code_, ret,
                 init_retry_count_);
        return false;
    }
    init_retry_count_       = 0;
    action_status           = util::ErrorEnum::AI_INST_CREATED;
    labels_                 = detector_->GetLabels();
    size_t model_max_batch  = 1;
    const auto batch_status = detector_->GetMaxBatchSize(model_max_batch);
    if (batch_status != util::ErrorEnum::Success || model_max_batch == 0) {
        LOG_WARN("{}[{} {}] {} invalid model max batch:{}, keep single-frame drain", kTag, name_, uuid,
                 alg_code_, model_max_batch);
        model_max_batch = 1;
    }
    batch_count_ = ai_detector_fps::EffectiveDetectorDrainBatch(ai_detector_fps::kMaxDetectorDrainBatch,
                                                                model_max_batch);
    LOG_INFO("{}[{} {}] {} Init Sdk ModelMaxBatch:{} DrainBatch:{}", kTag, name_, uuid, alg_code_,
             model_max_batch, batch_count_);
    is_detector_inst_initialized_ = true;
    return true;
}

void AiDetector::QueueStatus(std::vector<AlgActionDataQueueStatus>& que_status, unsigned int duration_sec) {
    AlgActionDataQueueStatus status;
    auto durationInfo = duration_stat.ComputeStats();
    status.durationInfos.push_back(durationInfo);
    if (data_queue->Status(status.queueStatus, duration_sec)) {
        status.actionId = GetActionId();
        for (auto& channelNode : channel_list_) {
            status.channelIds.push_back(channelNode.channel);
            for (const auto& binding : channelNode.tasks) {
                status.taskIds.push_back(binding.task);
            }
        }
        status.actionStatus = action_status;
        que_status.push_back(status);
    }
    return;
}

void AiDetector::Stop() {
    if (running) {
        running = false;
        if (data_queue) {
            data_queue->Stop();
        }
        stop();
        action_status = util::ErrorEnum::ActionStop;
        LOG_INFO("{}[{} {}] Stop done, thread joined", kTag, name_, uuid);
    }
}

void AiDetector::HandFrames(std::vector<AlgDataPtr> alg_datas) {
    if (0 == alg_datas.size()) {
        action_status = util::ErrorEnum::FlowDataInvalid;
        return;
    }

    if (!detector_) {
        action_status = util::ErrorEnum::AI_INST_NOTCREATED;
        if (!AiSdkInit())
            return;
    }
    std::vector<VideoFramePtr> images;
    std::vector<media::NativeVideoBufferPtr> native_buffers;
    std::vector<AlgDataPtr> activeAlgDatas;
    for (auto algData : alg_datas) {
        if (!algData) {
            continue;
        }
        auto frame = algData->chanDataDec.inference_frame ? algData->chanDataDec.inference_frame
                                                         : algData->chanDataDec.frame;
        if (frame && frame->Active()) {
            // Different size instances can receive the same decoded frame wrapper.
            if (input_size_)
                algData = AlgDataCopy(algData);
            images.push_back(frame);
            native_buffers.push_back(algData->chanDataDec.native_buffer);
            activeAlgDatas.push_back(algData);
        }
    }

    if (images.empty()) {
        action_status = util::ErrorEnum::FlowDataInvalid;
        return;
    }

    CheckAndActivateConfidence();
    std::vector<AiConfidence> confThres;
    std::vector<std::vector<AiDetectRstEl>> detRsts;

    if (active_confidence_modify_sign_ != active_confidence_active_sign_) {
        active_confidence_active_sign_ = active_confidence_modify_sign_;
        confThres                      = active_confidence_;
        LOG_INFO("{}[{} {}] Confidence Active. confThres size:{}", kTag, name_, uuid, confThres.size());
    }
    {
        const uint64_t detect_started_ms = util::GetMilliseconds();
        action_status = detector_->Detect(images, native_buffers, confThres, detRsts);
        detect_busy_ms_.fetch_add(util::GetMilliseconds() - detect_started_ms);
    }
    native_buffers.clear();
    if (util::ErrorEnum::Success != action_status) {
        LOG_ERRO("{}[{} {}] Detect Failed. Ret:{} images:{} confThres:{}", kTag, name_, uuid, action_status,
                 images.size(), confThres.size());
        return;
    }
    if (detRsts.size() > activeAlgDatas.size()) {
        LOG_WARN("{}[{} {}] Detect result size:{} larger than active data size:{}, extra results ignored",
                 kTag, name_, uuid, detRsts.size(), activeAlgDatas.size());
    }

    for (size_t i = 0; i < detRsts.size() && i < activeAlgDatas.size(); i++) {
        auto algData                        = activeAlgDatas[i];
        DataDetTrackClassifyPtr detTrackRst = std::make_shared<DataDetTrackClassify>();
        detTrackRst->targets                = detRsts[i];
        detTrackRst->streamIndex            = images[i]->GetStreamIndex();
        detTrackRst->frameIndex             = images[i]->GetFrameIndex();
        detTrackRst->timestamp              = images[i]->GetTimestamp();
        detTrackRst->picWidth               = images[i]->GetWidth();
        detTrackRst->picHeight              = images[i]->GetHeight();
        for (auto& target : detTrackRst->targets) {
            target.frameIndex  = images[i]->GetFrameIndex();
            target.streamIndex = images[i]->GetStreamIndex();
        }
        std::vector<std::string> privacyLabels;
        for (const auto& confidence : active_confidence_) {
            if (std::find(labels_.begin(), labels_.end(), confidence.label) != labels_.end()) {
                privacyLabels.push_back(confidence.label);
            }
        }
        CaptureAlarmPrivacySnapshot(*algData, uuid, privacyLabels, *detTrackRst);
        algData->legacyDetect = algData->chanDataDetect;

        algData->chanDataDetect.atomicCode  = alg_code_;
        algData->chanDataDetect.lables      = labels_;
        algData->chanDataDetect.atomicCodes = {alg_code_};
        algData->chanDataDetect.detRet      = detTrackRst;

        algData->dataType = AlgDataType::ChannelDataDetect;
        distributor->DistributorData(
            algData->channelId, algData,
            [this](AlgDataPtr frame, const std::string& taskId) { return ConfidenceFilter(frame, taskId); });
    }
    return;
}

// When detector is shared by multiple tasks, use lowest confidence for detection
// then filter per-task confidence on distribution
AlgDataPtr AiDetector::ConfidenceFilter(AlgDataPtr data_ptr, const std::string& taskId) {
    AlgDataPtr algData = AlgDataCopy(data_ptr);
    if (!algData)
        return nullptr;

    if (!algData->chanDataDetect.detRet) {
        return data_ptr;
    }

    if (!algData->legacyDetect.atomicCodes.empty()) {
        algData->chanDataDetect.atomicCodes.insert(algData->chanDataDetect.atomicCodes.end(),
                                                   algData->legacyDetect.atomicCodes.begin(),
                                                   algData->legacyDetect.atomicCodes.end());
    }
    algData->chanDataDetect.detRet = std::make_shared<DataDetTrackClassify>();
    if (!algData->chanDataDetect.detRet)
        return algData;
    algData->chanDataDetect.detRet->streamIndex = data_ptr->chanDataDetect.detRet->streamIndex;
    algData->chanDataDetect.detRet->frameIndex  = data_ptr->chanDataDetect.detRet->frameIndex;
    algData->chanDataDetect.detRet->timestamp   = data_ptr->chanDataDetect.detRet->timestamp;
    algData->chanDataDetect.detRet->picWidth    = data_ptr->chanDataDetect.detRet->picWidth;
    algData->chanDataDetect.detRet->picHeight   = data_ptr->chanDataDetect.detRet->picHeight;

    algData->chanDataDetect.detRet->dataType = AlgDataType::ChannelDataDetect;

    bool findTask = false;
    for (auto& taskConfidence : active_task_confidence_) {
        if (taskId == taskConfidence.task_id) {
            for (auto& confidenceEl : taskConfidence.label_params) {
                findTask = true;
                for (auto& target : data_ptr->chanDataDetect.detRet->targets) {
                    if ((target.confidence.label == confidenceEl.label) &&
                        (target.confidence.confidence >= confidenceEl.confidence)) {
                        AiDetectRstEl validTarget = target;
                        algData->chanDataDetect.detRet->targets.push_back(validTarget);
                    }
                }
            }
        }
    }

    if (!((!algData->taskId.empty()) && (algData->taskId != taskId))) {
        if (algData->legacyDetect.detRet) {
            algData->chanDataDetect.detRet->targets.insert(algData->chanDataDetect.detRet->targets.end(),
                                                           algData->legacyDetect.detRet->targets.begin(),
                                                           algData->legacyDetect.detRet->targets.end());
        }
    }
    algData->taskId = taskId;
    PublishAlarmPrivacySnapshot(*algData);
    if (!findTask) {
        algData->chanDataDetect.detRet->targets = data_ptr->chanDataDetect.detRet->targets;
    }

    SignTargetAreas(algData, taskId);
    RecordHistory(algData, taskId);
    OverviewRecord(taskId, algData->chanDataDetect.detRet);
    return algData;
}

// SetProcQueSize — moved to AiDetectorTask.cc

void AiDetector::run() {
    int index = 0;
    const bool stats_enabled = [] {
        const char* raw = std::getenv("COSMO_AI_DETECTOR_STATS");
        return raw && std::string(raw) == "1";
    }();
    uint64_t stats_last_ms  = util::GetMilliseconds();
    uint64_t stats_frames   = 0;
    uint64_t stats_batches  = 0;
    uint64_t stats_busy_ms  = 0;
    uint64_t stats_detect_ms = 0;
    auto pipeline_metrics_last = nn::GetInferencePipelineMetrics().Snapshot();
    LOG_INFO("{}[{} {}] Detector stats logging {}", kTag, name_, uuid, stats_enabled ? "enabled" : "disabled");
    while (running) {
        // Tap everything the upstream queues currently hold into per-channel
        // slots, keeping only the newest frame per channel. Frames beyond that
        // are already covered by the next round; retaining them would only add
        // latency without raising throughput.
        while (data_queue->RestSize() > 0) {
            auto data          = data_queue->Pop();
            AlgDataPtr algData = AlgDataCopy(data);
            if (algData && !algData->channelId.empty()) {
                fair_arrived_stats_[algData->channelId] += 1;
                fair_pending_[algData->channelId] = std::move(algData);
            }
        }

        bool have_data = false;
        for (const auto& entry : fair_pending_) {
            if (entry.second) {
                have_data = true;
                break;
            }
        }

        if (have_data) {
            auto inputFpsCalc = input_fps_calc.FpsWithFrame();
            handle_frame_cnt  = inputFpsCalc.first;
            in_fps            = inputFpsCalc.second;

            // Serve the channel that has waited longest.  A positional
            // round-robin depended on all channels being present in the
            // pending map at every turn; when the previously served channel
            // had already been erased (its next frame had not arrived yet),
            // the cursor skipped one more channel and that channel was
            // starved (measured 2.1 vs 4.9 FPS inside one detector instance).
            // Selecting by last-served sequence makes fairness independent of
            // arrival phase and queue occupancy.
            std::vector<AlgDataPtr> alg_datas;
            for (size_t pick = 0; pick < batch_count_; ++pick) {
                std::string best_channel;
                uint64_t best_seq = UINT64_MAX;
                for (const auto& entry : fair_pending_) {
                    if (!entry.second)
                        continue;
                    const auto it = fair_last_seq_.find(entry.first);
                    const uint64_t seq = (it == fair_last_seq_.end()) ? 0 : it->second;
                    if (best_channel.empty() || seq < best_seq ||
                        (seq == best_seq && entry.first < best_channel)) {
                        best_channel = entry.first;
                        best_seq     = seq;
                    }
                }
                if (best_channel.empty())
                    break;
                auto it = fair_pending_.find(best_channel);
                if (it == fair_pending_.end() || !it->second)
                    continue;
                alg_datas.push_back(std::move(it->second));
                fair_pending_.erase(it);
                fair_last_seq_[best_channel] = ++fair_serve_seq_;
                fair_served_stats_[best_channel] += 1;
            }
            if (!alg_datas.empty()) {
                if (service::ServiceRegistry::Instance().Get<service::IConfigReadService>().GetActionSwitch(
                        GetActionId())) {
                    duration_stat.BeginSample();
                    const uint64_t batch_started_ms = util::GetMilliseconds();
                    HandFrames(alg_datas);
                    stats_busy_ms += util::GetMilliseconds() - batch_started_ms;
                    stats_frames += alg_datas.size();
                    stats_batches += 1;
                    duration_stat.EndSample();
                }
            }
            index = 0;
        } else {
            data_queue->WaitForData(10);
            index += 1;
        }
        if (stats_enabled) {
            const uint64_t now_ms = util::GetMilliseconds();
            if (now_ms - stats_last_ms >= 10000) {
                const double seconds = (now_ms - stats_last_ms) / 1000.0;
                stats_detect_ms = detect_busy_ms_.exchange(0);
                const auto pipeline_metrics     = nn::GetInferencePipelineMetrics().Snapshot();
                const auto stage_ms = [&](uint64_t now_ns, uint64_t last_ns, uint64_t frames) {
                    if (frames == 0 || now_ns < last_ns)
                        return 0.0;
                    return static_cast<double>(now_ns - last_ns) / frames / 1e6;
                };
                const uint64_t stage_frames = pipeline_metrics.graph_forward_frames >=
                                                      pipeline_metrics_last.graph_forward_frames
                                                  ? pipeline_metrics.graph_forward_frames -
                                                        pipeline_metrics_last.graph_forward_frames
                                                  : 0;
                const double blob_ms = stage_ms(pipeline_metrics.blob_convert_nanoseconds,
                                                pipeline_metrics_last.blob_convert_nanoseconds, stage_frames);
                const double graph_ms = stage_ms(pipeline_metrics.graph_forward_nanoseconds,
                                                 pipeline_metrics_last.graph_forward_nanoseconds, stage_frames);
                const double parse_ms = stage_ms(pipeline_metrics.result_parse_nanoseconds,
                                                 pipeline_metrics_last.result_parse_nanoseconds, stage_frames);
                const double post_ms  = stage_ms(pipeline_metrics.yolov8_postprocess_nanoseconds,
                                                 pipeline_metrics_last.yolov8_postprocess_nanoseconds,
                                                 stage_frames);
                const double nms_ms   = stage_ms(pipeline_metrics.yolov8_nms_nanoseconds,
                                                 pipeline_metrics_last.yolov8_nms_nanoseconds, stage_frames);
                pipeline_metrics_last = pipeline_metrics;
                LOG_INFO(
                    "{}[{} {}] STATS chs:{} window:{:.1f}s frames:{} batches:{} avgBatch:{:.2f} "
                    "outFps:{:.1f} busyMs:{:.1f} avgBatchMs:{:.2f} detectMs:{:.1f} otherMs:{:.1f} "
                    "queue:{} inFps:{:.1f} stageMs[blob:{:.2f} graph:{:.2f} parse:{:.2f} "
                    "yolopost:{:.2f} nms:{:.2f}]",
                    kTag, name_, uuid, channel_list_.size(), seconds, stats_frames, stats_batches,
                    stats_batches ? static_cast<double>(stats_frames) / stats_batches : 0.0,
                    stats_frames / seconds, static_cast<double>(stats_busy_ms),
                    stats_batches ? static_cast<double>(stats_busy_ms) / stats_batches : 0.0,
                    static_cast<double>(stats_detect_ms),
                    static_cast<double>(stats_busy_ms > stats_detect_ms ? stats_busy_ms - stats_detect_ms : 0),
                    data_queue->RestSize(), in_fps, blob_ms, graph_ms, parse_ms, post_ms, nms_ms);
                std::ostringstream fair_oss;
                float served_min = 1e9f;
                float served_max = 0.0f;
                for (const auto& entry : fair_served_stats_) {
                    const float ch_fps = static_cast<float>(entry.second / seconds);
                    served_min        = std::min(served_min, ch_fps);
                    served_max        = std::max(served_max, ch_fps);
                    fair_oss << ' ' << entry.first << '=' << ch_fps;
                }
                if (!fair_served_stats_.empty()) {
                    fair_oss << " arrived:";
                    for (const auto& entry : fair_arrived_stats_) {
                        fair_oss << ' ' << entry.first << '=' << static_cast<float>(entry.second / seconds);
                    }
                }
                LOG_INFO("{}[{} {}] FAIR min:{:.2f} max:{:.2f}{}", kTag, name_, uuid, served_min, served_max,
                         fair_oss.str());
                fair_arrived_stats_.clear();
                fair_served_stats_.clear();
                stats_last_ms = now_ms;
                stats_frames  = stats_batches = stats_busy_ms = 0;
            }
        }
    }
    // Release model on thread exit to free VRAM (AiSdkInit will reload on next start)
    if (detector_) {
        LOG_INFO("{}[{} {}] Thread exiting, releasing YOLO model to free VRAM", kTag, name_, uuid);
        detector_.reset();
        detector_                     = nullptr;
        is_detector_inst_initialized_ = false;
    }
    LOG_INFO("[{} {}] THREAD [{}] Stop ", name_, uuid, Name());
}

// ChannelExist, TaskExist, TaskIsFull, TaskIsEmpty, ChannelCount, TaskCount,
// AddTask, RemoveTask — moved to AiDetectorTask.cc

}  // namespace cosmo
