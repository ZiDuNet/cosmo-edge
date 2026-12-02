#include <string>
#include <vector>

#include "catch_amalgamated.hpp"
#include "flow/task/RealtimeWorkflowAdapter.h"
#include "util/dto/ActionCodes.h"

namespace cosmo {
namespace {

MsgDynamicKeyValue Param(std::string key, std::string value) {
    MsgDynamicKeyValue param;
    param.key   = std::move(key);
    param.value = std::move(value);
    return param;
}

ActionNode Node(std::string action_id, std::string flow_id, std::string parent_id,
                std::vector<MsgDynamicKeyValue> params = {}) {
    ActionNode node;
    node.actionId       = std::move(action_id);
    node.flowActionId   = std::move(flow_id);
    node.preFlowActionId = std::move(parent_id);
    node.configObject.params = std::move(params);
    return node;
}

const ActionNode* Find(const ActionAlg& algorithm, std::string_view action_id) {
    const auto it = std::find_if(algorithm.workFlow.begin(), algorithm.workFlow.end(),
                                 [action_id](const ActionNode& node) {
                                     return node.actionId == action_id;
                                 });
    return it == algorithm.workFlow.end() ? nullptr : &*it;
}

const MsgDynamicKeyValue* ParamValue(const ActionNode& node, std::string_view key) {
    const auto it = std::find_if(node.configObject.params.begin(), node.configObject.params.end(),
                                 [key](const MsgDynamicKeyValue& param) {
                                     return param.key.ToRefString() == key;
                                 });
    return it == node.configObject.params.end() ? nullptr : &*it;
}

}  // namespace

TEST_CASE("picture license-plate workflow becomes a real-time OCR alarm chain",
          "[realtime-workflow][adapter]") {
    ActionAlg algorithm;
    algorithm.algorithmName = "车牌-图片";
    algorithm.workFlow = {
        Node(std::string(PADetect_Code), "2", "-1", {Param("atomicCode", "6380473")}),
        Node(std::string(PALandmark_Code), "3", "2", {Param("atomicCode", "6954354")}),
        Node(std::string(PAOcr_Code), "4", "3", {Param("atomicCode", "3630070")}),
        Node(std::string(PAOutput_Code), "5", "4", {Param("output.targets", "all")}),
    };

    std::string error;
    REQUIRE(AdaptPictureWorkflowForRealtime(algorithm, error));
    CHECK(error.empty());
    REQUIRE(algorithm.workFlow.size() == 4);
    CHECK(algorithm.workFlow[0].actionId == AADetect_Code);
    CHECK(algorithm.workFlow[1].actionId == AALandmark_Code);
    CHECK(algorithm.workFlow[2].actionId == AAOcr_Code);
    CHECK(algorithm.workFlow[3].actionId == BATaskAlarm_Code);
    CHECK(algorithm.workFlow[3].preFlowActionId == "4");
    CHECK(ParamValue(algorithm.workFlow[3], "custParam.alarmType")->value.ToString() == "1");
}

TEST_CASE("picture face match folds library parameters into the recognizer",
          "[realtime-workflow][adapter]") {
    ActionAlg algorithm;
    algorithm.algorithmName = "人脸识别";
    algorithm.workFlow = {
        Node(std::string(PADetect_Code), "det", "-1", {Param("atomicCode", "1000001")}),
        Node(std::string(PAFilter_Code), "filter", "det"),
        Node(std::string(PAClassify_Code), "cls", "filter", {Param("atomicCode", "1000012")}),
        Node(std::string(PALandmark_Code), "lm", "cls", {Param("atomicCode", "1000016")}),
        Node(std::string(PARecognizer_Code), "rec", "lm",
             {Param("atomicCode", "1000005"), Param("featureInput", "0")}),
        Node(std::string(PAMatch_Code), "match", "rec",
             {Param("match.libraryType", "face"), Param("match.mode", "matched"),
              Param("param.faceSet", "face-set"), Param("param.limitScore", "80")}),
        Node(std::string(PAOutput_Code), "out", "match", {Param("output.targets", "matched")}),
    };

    std::string error;
    REQUIRE(AdaptPictureWorkflowForRealtime(algorithm, error));
    REQUIRE(error.empty());
    REQUIRE(algorithm.workFlow.size() == 6);
    CHECK(Find(algorithm, PAMatch_Code) == nullptr);
    const auto* recognizer = Find(algorithm, AARecognizer_Code);
    REQUIRE(recognizer != nullptr);
    CHECK(ParamValue(*recognizer, "matchFlag")->value.ToString() == "1");
    CHECK(ParamValue(*recognizer, "param.faceSet")->value.ToString() == "face-set");
    CHECK(ParamValue(*recognizer, "param.limitScore")->value.ToString() == "80");
    const auto* alarm = Find(algorithm, BATaskAlarm_Code);
    REQUIRE(alarm != nullptr);
    CHECK(alarm->preFlowActionId == "rec");
}

TEST_CASE("unknown picture-only actions fail explicitly instead of becoming video nodes",
          "[realtime-workflow][adapter]") {
    ActionAlg algorithm;
    algorithm.workFlow = {Node("PB_99999", "unknown", "-1")};
    std::string error;
    CHECK_FALSE(AdaptPictureWorkflowForRealtime(algorithm, error));
    CHECK(error.find("PB_99999") != std::string::npos);
}

TEST_CASE("native video workflows are left unchanged", "[realtime-workflow][adapter]") {
    ActionAlg algorithm;
    algorithm.workFlow = {
        Node(std::string(BAStreamChannel_Code), "1", "-1"),
        Node(std::string(AADetect_Code), "2", "1"),
        Node(std::string(BATaskAlarm_Code), "3", "2"),
    };
    const auto before = algorithm.workFlow;
    std::string error;
    REQUIRE(AdaptPictureWorkflowForRealtime(algorithm, error));
    CHECK(error.empty());
    REQUIRE(algorithm.workFlow.size() == before.size());
    for (size_t i = 0; i < before.size(); ++i) {
        CHECK(algorithm.workFlow[i].actionId == before[i].actionId);
        CHECK(algorithm.workFlow[i].preFlowActionId == before[i].preFlowActionId);
    }
}

}  // namespace cosmo
