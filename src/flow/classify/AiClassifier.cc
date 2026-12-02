// AI classifier action implementation.
// Consumes data via registered processing queues.

#include "flow/classify/AiClassifier.h"

#include <algorithm>
#include <cstdlib>

#include "flow/common/AlgDataRecord.h"
#include "flow/common/FlowTaskUtil.h"
#include "service/detail/ServiceRegistry.h"
#include "service/system/IConfigReadService.h"
#include "util/GeometricPos.h"
#include "util/Log.h"
#include "util/TimeUtil.h"

namespace cosmo {
namespace {

int64_t ClassifierCacheTtlMs() {
    static const int64_t ttl_ms = [] {
        constexpr int64_t kDefaultTtlMs = 500;
        const char* raw                 = std::getenv("COSMO_CLASSIFIER_CACHE_MS");
        if (raw == nullptr || *raw == '\0') {
            return kDefaultTtlMs;
        }
        char* end       = nullptr;
        const long long value = std::strtoll(raw, &end, 10);
        if (end == raw || *end != '\0' || value < 0 || value > 10000) {
            return kDefaultTtlMs;
        }
        return static_cast<int64_t>(value);
    }();
    return ttl_ms;
}

std::string ClassificationCacheKey(const AiDetectRstEl& target) {
    if (!target.trackIdInfo.empty()) {
        return target.trackIdInfo;
    }
    if (target.trackId >= 0) {
        return "track:" + std::to_string(target.trackId);
    }
    return {};
}

}  // namespace

AiClassifier::AiClassifier(const std::string& taskId, ActionNode& action)
    : AiClassifierBase(AlgActionType::AlgActionAiClassify, taskId, action, "AI-CLASSIFIER ",
                       "classify_" + action.atomicCode) {
    batch_count_ = 1;
    LOG_INFO("{}[{} {} {}] Init ", log_tag_, GetTaskId(), GetName(), uuid);
}

bool AiClassifier::TryApplyCachedClassification(AiDetectRstEl& target, int64_t now_ms) const {
    const int64_t ttl_ms = ClassifierCacheTtlMs();
    if (ttl_ms <= 0) {
        return false;
    }
    const auto key = ClassificationCacheKey(target);
    if (key.empty()) {
        return false;
    }
    const auto it = classification_cache_.find(key);
    if (it == classification_cache_.end()) {
        return false;
    }
    const auto& cached = it->second;
    if (now_ms - cached.timestamp_ms > ttl_ms) {
        return false;
    }
    if (util::IntersectionUnionRatio(target.box, cached.box) < 0.5f) {
        return false;
    }
    if (cached.classifyRst.empty() && cached.attrRst.empty() && cached.ocrRst.empty()) {
        return false;
    }

    target.classifyRst = cached.classifyRst;
    target.attrRst     = cached.attrRst;
    target.ocrRst      = cached.ocrRst;
    target.matchInfo   = cached.matchInfo;
    return true;
}

void AiClassifier::StoreClassification(const AiDetectRstEl& target, int64_t now_ms) {
    if (ClassifierCacheTtlMs() <= 0) {
        return;
    }
    const auto key = ClassificationCacheKey(target);
    if (key.empty()) {
        return;
    }
    if (target.classifyRst.empty() && target.attrRst.empty() && target.ocrRst.empty()) {
        classification_cache_.erase(key);
        return;
    }
    classification_cache_[key] = ClassificationCacheEntry{target.box, now_ms, target.classifyRst,
                                                          target.attrRst, target.ocrRst, target.matchInfo};
    if (classification_cache_.size() > 512) {
        const int64_t ttl_ms = ClassifierCacheTtlMs();
        for (auto it = classification_cache_.begin(); it != classification_cache_.end();) {
            if (now_ms - it->second.timestamp_ms > ttl_ms) {
                it = classification_cache_.erase(it);
            } else {
                ++it;
            }
        }
    }
}

bool AiClassifier::CheckDataAvailable(AlgDataPtr algData) {
    if (!algData) {
        invalid_frame_cnt += 1;
        if (0 == invalid_frame_cnt % 100) {
            LOG_WARN("{}[{} {} {}] Filter {} Frames", log_tag_, GetTaskId(), GetName(), uuid,
                     invalid_frame_cnt);
        }
        action_status = util::ErrorEnum::FlowDataInvalid;
        return false;
    }
    if (!classifier_) {
        invalid_frame_cnt += 1;
        if (0 == invalid_frame_cnt % 100) {
            LOG_WARN("{}[{} {} {}] Filter {} Frames", log_tag_, GetTaskId(), GetName(), uuid,
                     invalid_frame_cnt);
        }
        action_status = util::ErrorEnum::AI_INST_NOTCREATED;
        if (!AiSdkInit()) {
            return false;
        }
    }

    if (!algData->chanDataDec.frame || !algData->chanDataDec.frame->Active()) {
        action_status = util::ErrorEnum::FrameDataInvalid;
        return false;
    }

    // Validate the incoming data type is supported for classification.
    if (!((AlgDataType::ChannelDataDec == algData->dataType) ||
          (AlgDataType::ChannelDataDetect == algData->dataType) ||
          (AlgDataType::TaskDataTrack == algData->dataType) ||
          (AlgDataType::TaskDataPersonFace == algData->dataType) ||
          (AlgDataType::TaskDataClassify == algData->dataType) ||
          (AlgDataType::TaskDataLandmark == algData->dataType))) {
        invalid_frame_cnt += 1;
        if (0 == invalid_frame_cnt % 100) {
            LOG_WARN("{}[{} {} {}] Filter {} Frames dataType:{}", log_tag_, GetTaskId(), GetName(), uuid,
                     invalid_frame_cnt, algData->dataType);
        }
        action_status = util::ErrorEnum::FlowDataInvalid;
        return false;
    }

    return true;
}

void AiClassifier::HandFramesEx(std::vector<AlgDataPtr> alg_datas) {
    std::vector<AlgDataPtr> alg_out_datas;
    std::vector<VideoFramePtr> in_images;
    std::vector<media::NativeVideoBufferPtr> in_native_buffers;
    std::vector<std::vector<AiDetectRstEl>> io_puts;
    std::vector<int> img_record;
    size_t image_num              = alg_datas.size();
    bool target_have_mult_related = false;
    const int64_t classification_now_ms = util::GetMilliseconds();
    for (size_t i = 0; i < image_num; i++) {
        auto alg_data               = alg_datas[i];
        AlgDataPtr alg_out_data     = AlgDataCopy(alg_data);
        alg_out_data->dataType      = AlgDataType::TaskDataClassify;
        alg_out_data->bHaveClassify = true;
        auto classify_result        = std::make_shared<DataDetTrackClassify>();
        alg_out_data->SetTaskResult(AlgDataType::TaskDataClassify, classify_result);
        if (alg_data->chanDataDetect.detRet) {
            classify_result->frameIndex        = alg_data->chanDataDetect.detRet->frameIndex;
            classify_result->streamIndex       = alg_data->chanDataDetect.detRet->streamIndex;
            classify_result->timestamp         = alg_data->chanDataDetect.detRet->timestamp;
            classify_result->picWidth          = alg_data->chanDataDetect.detRet->picWidth;
            classify_result->picHeight         = alg_data->chanDataDetect.detRet->picHeight;
            classify_result->bHaveArea         = alg_data->chanDataDetect.detRet->bHaveArea;
            classify_result->bHaveShieldedArea = alg_data->chanDataDetect.detRet->bHaveShieldedArea;
        } else if (alg_data->chanDataDec.frame) {
            classify_result->frameIndex  = alg_data->chanDataDec.frame->GetFrameIndex();
            classify_result->streamIndex = alg_data->chanDataDec.frame->GetStreamIndex();
            classify_result->timestamp   = alg_data->chanDataDec.frame->GetTimestamp();
            classify_result->picWidth    = alg_data->chanDataDec.frame->GetWidth();
            classify_result->picHeight   = alg_data->chanDataDec.frame->GetHeight();
        }

        auto input = alg_data->GetTaskResult(AlgDataType::TaskDataTrack);
        if (AlgDataType::ChannelDataDetect == alg_data->dataType) {
            input = alg_data->chanDataDetect.detRet;
        } else if (AlgDataType::TaskDataClassify == alg_data->dataType) {
            input = alg_data->GetTaskResult(AlgDataType::TaskDataClassify);
        } else if (AlgDataType::TaskDataLandmark == alg_data->dataType) {
            input = alg_data->GetTaskResult(AlgDataType::TaskDataLandmark);
        }

        if (input) {
            classify_result->bHaveArea         = input->bHaveArea;
            classify_result->bHaveShieldedArea = input->bHaveShieldedArea;
        }
        alg_out_datas.push_back(alg_out_data);

        bool has_upstream_target_source = FlowHasUpstreamTargetSource(action_alg, action_node.flowActionId);
        if (!input && has_upstream_target_source) {
            continue;
        }

        std::vector<AiDetectRstEl> io_puts_el;
        std::vector<AiDetectRstEl> targets = input ? input->targets : std::vector<AiDetectRstEl>{};
        if (targets.empty() && !has_upstream_target_source) {
            std::vector<MsgTaskArea> areas;
            {
                std::shared_lock<std::shared_mutex> lock(mtx);
                areas = task_area_.areas;
            }
            targets = BuildAreaFallbackTargets(areas, classify_result->picWidth, classify_result->picHeight);
            classify_result->bHaveArea = !targets.empty();
        }
        size_t box_nums          = targets.size();
        target_have_mult_related = input ? input->targetHaveMultRelated : false;
        for (size_t j = 0; j < box_nums; j++) {
            if ((!targets[j].bForceClassify) &&
                ((targets[j].bFilter)                                   // Skip filtered targets
                 || (input && input->bHaveArea                          // When areas are defined
                     && ((!targets[j].areaSign.shielded_areas.empty())  // Skip targets in shielded areas
                         || (targets[j].areaSign.areas.empty())))))     // Skip targets outside all areas
            {
                classify_result->targets.push_back(targets[j]);
                continue;
            }
            if (!targets[j].bForceClassify &&
                TryApplyCachedClassification(targets[j], classification_now_ms)) {
                classify_result->targets.push_back(targets[j]);
                continue;
            }
            io_puts_el.push_back(targets[j]);
        }

        if (io_puts_el.size() < 1) {
            continue;
        }

        io_puts.push_back(io_puts_el);
        in_images.push_back(alg_data->chanDataDec.frame);
        in_native_buffers.push_back(alg_data->chanDataDec.native_buffer);
        img_record.push_back(i);
    }

    action_status =
        classifier_->ClassifyMultSub(in_images, io_puts, target_have_mult_related, true, in_native_buffers);
    for (size_t out = 0; out < io_puts.size(); out++) {
        auto classify_result = alg_out_datas[img_record[out]]->GetTaskResult(AlgDataType::TaskDataClassify);
        if (classify_result) {
            for (const auto& el : io_puts[out]) {
                StoreClassification(el, classification_now_ms);
                classify_result->targets.push_back(el);
            }
        }
    }

    for (size_t i = 0; i < alg_out_datas.size(); i++) {
        RecordHistory(alg_out_datas[i]);
        distributor->DistributorData(alg_out_datas[i]);
    }
}

}  // namespace cosmo
