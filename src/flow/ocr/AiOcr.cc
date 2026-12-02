// AiOcr — Landmark-driven license plate OCR action.

#include "flow/ocr/AiOcr.h"

#include <algorithm>
#include <cstdint>

#include "flow/common/AlgDataUnit.h"
#include "infer/AiCommon.h"
#include "service/detail/ServiceRegistry.h"
#include "service/model/IModelPathMapping.h"
#include "util/Log.h"

namespace cosmo {
namespace {

    constexpr const char* kTag = "AI-OCR ";

    int LegacyAlignedSize(int value, int padding, int alignment) {
        return (value + padding) - value % alignment + padding;
    }

}  // namespace

AiOcr::AiOcr(const std::string& a_task_id, ActionNode& action)
    : AlgActionBase(AlgActionType::AlgActionAiOcr, action, "", a_task_id),
      alg_code_(action.atomicCode.empty() ? action.atomAlgName : action.atomicCode) {
    action_status = util::ErrorEnum::ActionReady;
    LOG_INFO("{}[{} {}] Init", kTag, a_task_id, GetFlowActionId());
}

AiOcr::~AiOcr() {
    Stop();
    classifier_.reset();
    LOG_INFO("{}[{} {}] Delete", kTag, task_id, GetFlowActionId());
}

bool AiOcr::AiSdkInit() {
    if (classifier_)
        return true;

    std::string cfg_path;
    std::string model_path;
    std::string word_dict_path;
    if (!service::ServiceRegistry::Instance().Get<service::IModelPathMapping>().GetModelCfg(
            alg_code_, cfg_path, model_path, word_dict_path)) {
        LOG_WARN("{}Get model configuration failed. AlgCode:{}", kTag, alg_code_);
        return false;
    }

    auto classifier =
        std::make_shared<AiOcrWordClassifierUnify>(alg_code_, cfg_path, model_path, word_dict_path);
    const auto ret = classifier->Init();
    if (ret != util::ErrorEnum::Success) {
        action_status = ret;
        LOG_WARN("{}Init OCR classifier failed. AlgCode:{} Ret:{}", kTag, alg_code_, ret);
        return false;
    }

    classifier_   = std::move(classifier);
    action_status = util::ErrorEnum::AI_INST_CREATED;
    return true;
}

bool AiOcr::HandleTarget(const VideoFramePtr& frame, AiDetectRstEl& target, DataDetTrackClassify& input,
                         DataAlarm& alarms) {
    if (target.bFilter)
        return false;

    const auto& landmark = target.relatedEl.bActive ? target.relatedEl.landmark : target.landmark;
    if (landmark.landmark.size() != 4) {
        if (!landmark_mismatch_logged_) {
            LOG_WARN("{}[{}] 车牌 OCR 需要 4 点关键点模型（如 CarPlateKeypoint），当前关键点数为 {}，已跳过。"
                     "请在关键点节点改选车牌关键点模型，勿选人脸关键点模型",
                     kTag, task_id, landmark.landmark.size());
            landmark_mismatch_logged_ = true;
        }
        return false;
    }
    landmark_mismatch_logged_ = false;

    const auto& points = landmark.landmark;
    if (points[0].x > points[3].x || points[1].x > points[2].x || points[0].y > points[1].y ||
        points[3].y > points[2].y) {
        LOG_INFO("{}[{}] skip OCR: landmark order {} {} {} {}", kTag, task_id, points[0].x, points[0].y,
                  points[1].x, points[1].y);
        return false;
    }
    const int span_width  = std::max(points[2].x, points[3].x) - std::min(points[0].x, points[1].x);
    const int span_height = std::max(points[1].y, points[2].y) - std::min(points[0].y, points[3].y);
    if (span_width <= 0 || span_height <= 0) {
        LOG_INFO("{}[{}] skip OCR: span {}x{}", kTag, task_id, span_width, span_height);
        return false;
    }
    const int width  = LegacyAlignedSize(span_width, 16, 16);
    const int height = LegacyAlignedSize(span_height, 8, 8);
    if (width <= 0 || height <= 0 || width > static_cast<int>(frame->GetWidth()) ||
        height > static_cast<int>(frame->GetHeight())) {
        LOG_INFO("{}[{}] skip OCR: crop {}x{} frame {}x{}", kTag, task_id, width, height, frame->GetWidth(),
                  frame->GetHeight());
        return false;
    }

#ifdef COSMO_NN_USE_HOST_BACKEND
    // Host warp affine writes packed BGR directly into the destination frame.
    const auto plate_format = media::PixelFormat::PIXEL_BGR8;
#else
    const auto plate_format = frame->GetPixelFormat();
#endif
    auto plate = std::make_shared<media::VideoFrame>(width, height, plate_format, frame->GetFrameIndex(),
                                                     frame->GetTimestamp());
    if (!plate->Active())
        return false;
    plate->SetStreamIndex(frame->GetStreamIndex());

    AiLandmarkData warp_landmark = landmark;
    if (classifier_->WarpAffine(frame, warp_landmark, plate) != util::ErrorEnum::Success) {
        LOG_INFO("{}[{}] skip OCR: warp failed", kTag, task_id);
        return false;
    }

    std::string text;
    const auto classify_status = classifier_->Classify(plate, util::Box(0, 0, width, height), text);
    if (classify_status != util::ErrorEnum::Success || text.empty()) {
        // A plate that is too small/blurred still produces a crop but no text.
        // Log a periodic summary so "no alarm" can be distinguished from a
        // broken pipeline with a quick log check.
        if (classify_status == util::ErrorEnum::Success && text.empty() &&
            (++empty_text_count_ % 500 == 1)) {
            LOG_INFO("{}[{}] OCR returned empty text on {} crops, last crop {}x{} frame {}x{}", kTag,
                     task_id, empty_text_count_, width, height, frame->GetWidth(), frame->GetHeight());
        }
        LOG_DEBUG("{}[{}] skip OCR: classify status {} text '{}' crop {}x{}", kTag, task_id,
                  static_cast<int>(classify_status), text, width, height);
        return false;
    }
    std::string normalized_plate;
    size_t plate_word_size = 0;
    if (!ValidatePlate(text, normalized_plate, plate_word_size)) {
        // Partial OCR text (for example "单" on a distant plate) must not reach
        // the event store. Reporting it as a plate is worse than dropping the
        // frame: operators cannot act on an invalid number.
        LOG_DEBUG("{}[{}] skip OCR: implausible plate text '{}'", kTag, task_id, text);
        return false;
    }
    text = normalized_plate;
    LOG_INFO("{}[{}] OCR result '{}' crop {}x{}", kTag, task_id, text, width, height);

    target.ocrRst.push_back({text});
    const auto append_alarm = [&](const std::string& area_id, const std::string& area_name) {
        DataAlarmUnit unit;
        unit.flowActionId = GetFlowActionId();
        unit.areaId       = area_id;
        unit.areaName     = area_name;
        unit.trackId      = target.trackId;
        unit.strTrackId   = target.trackIdInfo;
        unit.box          = target.box;
        unit.boxs.push_back(MakeAlarmBox(target));
        unit.haveRelated = target.relatedEl.bActive;
        unit.relatedBox  = target.relatedEl.box;
        unit.confidence  = unit.haveRelated ? target.relatedEl.classifyRst : target.classifyRst;
        unit.attrRsts    = target.attrRst;
        unit.areaInfo    = input.areaInfo;
        unit.reportType  = OnEventsReportType::Realtime;
        unit.ocrString   = text;
        unit.ocrImage    = plate;
        alarms.alarms.push_back(std::move(unit));
    };
    if (target.areaSign.areas.empty() && !input.bHaveArea) {
        // Full-screen tasks have no configured regions; still report every plate.
        append_alarm("", "");
    } else {
        for (const auto& area : target.areaSign.areas) {
            append_alarm(area.area_id, area.area_name);
        }
    }
    return true;
}

void AiOcr::HandFrame(AlgDataPtr alg_data) {
    if (!alg_data || !alg_data->chanDataDec.frame || !alg_data->chanDataDec.frame->Active()) {
        action_status = util::ErrorEnum::FrameDataInvalid;
        return;
    }
    if (alg_data->dataType != AlgDataType::TaskDataLandmark) {
        action_status = util::ErrorEnum::FlowDataInvalid;
        return;
    }
    if (!classifier_) {
        action_status = util::ErrorEnum::AI_INST_NOTCREATED;
        if (!AiSdkInit())
            return;
    }

    auto input = alg_data->GetTaskResult(AlgDataType::TaskDataLandmark);
    if (!input)
        return;

    auto output = AlgDataCopy(alg_data);
    auto result = output->GetTaskResult(AlgDataType::TaskDataLandmark);
    if (!result)
        return;

    DataAlarm alarms;
    for (auto& target : result->targets) {
        static_cast<void>(HandleTarget(output->chanDataDec.frame, target, *result, alarms));
    }
    if (alarms.alarms.empty())
        return;

    alarms.multiAlarms              = 1;
    output->taskDataAlarm.alarmData = std::make_shared<DataAlarm>(std::move(alarms));
    output->dataType                = AlgDataType::TaskDataOcr;
    action_status                   = util::ErrorEnum::Success;
    distributor->DistributorData(output);
}

}  // namespace cosmo
