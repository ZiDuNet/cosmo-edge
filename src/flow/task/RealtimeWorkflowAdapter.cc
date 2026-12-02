#include "flow/task/RealtimeWorkflowAdapter.h"

#include <algorithm>
#include <map>
#include <set>
#include <string_view>
#include <utility>
#include <vector>

#include "util/dto/ActionCodes.h"

namespace cosmo {
namespace {

constexpr std::string_view kMatchModeMatched   = "matched";
constexpr std::string_view kMatchModeUnmatched = "unmatched";
constexpr std::string_view kMatchModeAll       = "all";

bool IsPictureCode(std::string_view code) {
    return code.rfind("PA_", 0) == 0 || code.rfind("PDA_", 0) == 0 || code.rfind("PB_", 0) == 0;
}

std::string_view VideoActionFor(std::string_view picture_code) {
    if (picture_code == PADetect_Code)
        return AADetect_Code;
    if (picture_code == PAClassify_Code)
        return AAClassify_Code;
    if (picture_code == PALandmark_Code)
        return AALandmark_Code;
    if (picture_code == PARecognizer_Code)
        return AARecognizer_Code;
    if (picture_code == PAOcr_Code)
        return AAOcr_Code;
    if (picture_code == PAFilter_Code)
        return BAFilter_Code;
    if (picture_code == PALogicalJudgment_Code)
        return BALogicalJudgment_Code;
    if (picture_code == PABranch_Code)
        return BAActionBranch_Code;
    if (picture_code == PDADino_Code)
        return DADinoDetect_Code;
    if (picture_code == PDASam_Code)
        return DASam2Segment_Code;
    if (picture_code == PDAQwen3VL_Code)
        return DAQwen3VL_Code;
    return {};
}

ActionNode* FindNode(std::vector<ActionNode>& nodes, std::string_view flow_id) {
    const auto it = std::find_if(nodes.begin(), nodes.end(),
                                 [flow_id](const ActionNode& node) {
                                     return node.flowActionId == flow_id;
                                 });
    return it == nodes.end() ? nullptr : &*it;
}

const MsgDynamicKeyValue* FindParam(const ActionNode& node, std::string_view key) {
    const auto it = std::find_if(node.configObject.params.begin(), node.configObject.params.end(),
                                 [key](const MsgDynamicKeyValue& param) {
                                     return param.key.ToRefString() == key;
                                 });
    return it == node.configObject.params.end() ? nullptr : &*it;
}

void UpsertParam(ActionNode& node, std::string_view key, const std::string& value) {
    auto it = std::find_if(node.configObject.params.begin(), node.configObject.params.end(),
                           [key](const MsgDynamicKeyValue& param) {
                               return param.key.ToRefString() == key;
                           });
    if (it != node.configObject.params.end()) {
        it->value = value;
        return;
    }
    MsgDynamicKeyValue param;
    param.key   = std::string(key);
    param.value = value;
    node.configObject.params.push_back(std::move(param));
}

bool SetMatchFlagFromMode(ActionNode& recognizer, std::string_view mode, std::string& error) {
    if (mode == kMatchModeMatched) {
        UpsertParam(recognizer, "matchFlag", "1");
    } else if (mode == kMatchModeUnmatched) {
        UpsertParam(recognizer, "matchFlag", "0");
    } else if (mode == kMatchModeAll) {
        UpsertParam(recognizer, "matchFlag", "2");
    } else {
        error = "unsupported match.mode '" + std::string(mode) + "' in real-time picture workflow";
        return false;
    }
    return true;
}

void AddAlarmDefaults(ActionNode& alarm) {
    UpsertParam(alarm, "custParam.alarmType", "1");
    UpsertParam(alarm, "alarmProperty", "1");
    UpsertParam(alarm, "triggerEventRecordType", "1");
    UpsertParam(alarm, "realtimeEventRecordType", "0");
    UpsertParam(alarm, "enableLlmReview", "0");
}

std::string ResolveParent(std::string parent, const std::map<std::string, std::string>& folded) {
    std::set<std::string> visited;
    while (true) {
        const auto it = folded.find(parent);
        if (it == folded.end()) {
            return parent;
        }
        if (!visited.emplace(parent).second) {
            return "-1";
        }
        parent = it->second;
    }
}

}  // namespace

bool AdaptPictureWorkflowForRealtime(ActionAlg& algorithm, std::string& error) {
    error.clear();
    const bool is_picture = std::any_of(algorithm.workFlow.begin(), algorithm.workFlow.end(),
                                        [](const ActionNode& node) {
                                            return IsPictureCode(node.actionId);
                                        });
    if (!is_picture) {
        return true;
    }

    std::vector<ActionNode> adapted;
    adapted.reserve(algorithm.workFlow.size() + 1);
    std::map<std::string, std::string> folded_parent;
    bool has_terminal_alarm = false;

    for (auto node : algorithm.workFlow) {
        node.preFlowActionId = ResolveParent(node.preFlowActionId, folded_parent);

        if (node.actionId == PAMatch_Code) {
            auto* parent = FindNode(adapted, node.preFlowActionId);
            if (!parent || parent->actionId != AARecognizer_Code) {
                error = std::string(PAMatch_Code) + " must follow a feature-extraction action";
                return false;
            }

            const auto* mode = FindParam(node, "match.mode");
            if (!mode || !SetMatchFlagFromMode(*parent, mode->value.ToRefString(), error)) {
                if (error.empty())
                    error = "picture library match is missing match.mode";
                return false;
            }
            if (const auto* library_type = FindParam(node, "match.libraryType")) {
                if (library_type->value.ToRefString() == "body") {
                    UpsertParam(*parent, "featureInput", "1");
                } else if (library_type->value.ToRefString() == "face") {
                    UpsertParam(*parent, "featureInput", "0");
                }
            }
            for (const auto& param : node.configObject.params) {
                const auto key = param.key.ToRefString();
                if (key == "param.faceSet" || key == "param.workClothesSet" || key == "param.limitScore") {
                    UpsertParam(*parent, key, param.value.ToString());
                }
            }
            folded_parent[node.flowActionId] = parent->flowActionId;
            continue;
        }

        if (node.actionId == PAPairMatch_Code) {
            error = std::string(PAPairMatch_Code) + " has no real-time stream equivalent";
            return false;
        }

        if (node.actionId == PAOutput_Code) {
            node.actionId   = BATaskAlarm_Code;
            node.actionName = BATaskAlarm_Name;
            node.atomAlgName.clear();
            node.atomicCode.clear();
            node.configObject.params.clear();
            AddAlarmDefaults(node);
            adapted.push_back(std::move(node));
            has_terminal_alarm = true;
            continue;
        }

        const auto mapped = VideoActionFor(node.actionId);
        if (IsPictureCode(node.actionId)) {
            if (mapped.empty()) {
                error = "picture action " + node.actionId + " has no real-time stream equivalent";
                return false;
            }
            node.actionId = std::string(mapped);
        }
        adapted.push_back(std::move(node));
    }

    if (!has_terminal_alarm) {
        ActionNode alarm;
        alarm.actionId   = BATaskAlarm_Code;
        alarm.actionName = BATaskAlarm_Name;
        alarm.flowActionId = "realtime-alarm";
        alarm.preFlowActionId = adapted.empty() ? "-1" : adapted.back().flowActionId;
        AddAlarmDefaults(alarm);
        adapted.push_back(std::move(alarm));
    }

    algorithm.workFlow = std::move(adapted);
    return true;
}

}  // namespace cosmo
