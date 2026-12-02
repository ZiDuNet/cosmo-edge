#include "flow/logical/FilterLabelReconcile.h"

#include <algorithm>
#include <map>
#include <set>
#include <vector>

#include <nlohmann/json.hpp>

#include "service/detail/ServiceRegistry.h"
#include "service/model/IModelPathMapping.h"
#include "util/FileUtil.h"
#include "util/Log.h"
#include "util/StringUtil.h"
#include "util/dto/ActionCodes.h"

namespace cosmo {
namespace {

struct ModelLabel {
    std::string id;
    std::string name;
};

using ModelLabels = std::vector<ModelLabel>;

bool IsDetectorAction(const std::string& action_id) {
    return action_id == AADetect_Code || action_id == PADetect_Code || action_id == PDADino_Code ||
           action_id == PDASam_Code;
}

ModelLabels LoadModelLabels(const std::string& atomic_code) {
    if (atomic_code.empty())
        return {};

    std::string cfg_path, model_path, word_dict_path;
    auto& mapping = service::ServiceRegistry::Instance().Get<service::IModelPathMapping>();
    if (!mapping.GetModelCfg(atomic_code, cfg_path, model_path, word_dict_path) || cfg_path.empty())
        return {};

    const auto text = util::ReadFile(cfg_path);
    const auto doc  = nlohmann::json::parse(text, nullptr, false);
    if (doc.is_discarded() || !doc.contains("labels") || !doc["labels"].is_array())
        return {};

    ModelLabels labels;
    for (const auto& entry : doc["labels"]) {
        if (!entry.is_object())
            continue;
        ModelLabel label;
        if (entry.contains("id")) {
            if (entry["id"].is_string())
                label.id = entry["id"].get<std::string>();
            else if (entry["id"].is_number_integer())
                label.id = std::to_string(entry["id"].get<int>());
        }
        if (entry.contains("name") && entry["name"].is_string())
            label.name = entry["name"].get<std::string>();
        if (!label.name.empty())
            labels.push_back(std::move(label));
    }
    return labels;
}

std::string AtomicCodeOf(const ActionNode& node) {
    if (!node.atomicCode.empty())
        return node.atomicCode;
    for (const auto& param : node.configObject.params)
        if (param.key == "atomicCode")
            return param.value.ToString();
    return {};
}

const ActionNode* FindDetector(const ActionNode& filter,
                               const std::map<std::string, const ActionNode*>& nodes) {
    std::set<std::string> visited;
    auto parent_id = filter.preFlowActionId;
    while (!parent_id.empty() && parent_id != "-1" && visited.insert(parent_id).second) {
        const auto it = nodes.find(parent_id);
        if (it == nodes.end())
            return nullptr;
        if (IsDetectorAction(it->second->actionId))
            return it->second;
        parent_id = it->second->preFlowActionId;
    }
    return nullptr;
}

std::string MatchCurrentLabel(const std::string& configured, const ModelLabels& current,
                              const std::vector<std::string>& configured_labels) {
    for (const auto& label : current)
        if (label.name == configured)
            return label.name;

    const auto configured_lower = util::ToLower(configured);
    for (const auto& label : current)
        if (util::ToLower(label.name) == configured_lower)
            return label.name;

    // Single-class detectors are common (face, fire, smoke, plate, ...). A
    // template snapshot such as "face" can safely follow the model's only
    // current label, regardless of localization or vendor naming.
    if (configured_labels.size() == 1 && current.size() == 1)
        return current.front().name;

    // Bulk renames preserve label order. Use it only when the workflow selects
    // the complete label set, otherwise the index could bind a different class.
    if (!configured_labels.empty() && configured_labels.size() == current.size()) {
        auto index = size_t{0};
        for (const auto& label : configured_labels) {
            if (label == configured)
                return current[index].name;
            ++index;
        }
    }
    return {};
}

void RewriteFilterKey(MsgDynamicKeyValue& param, const std::map<std::string, std::string>& mapping) {
    std::vector<std::string> parts;
    for (const auto part : util::Split(param.key.ToRefString(), "."))
        parts.emplace_back(part);
    if (parts.size() != 4 || parts[0] != "filter")
        return;
    const auto replacement = mapping.find(parts[1]);
    if (replacement == mapping.end() || replacement->second == parts[1])
        return;

    const auto old_label = parts[1];
    const auto old_key   = param.key.ToString();
    parts[1]            = replacement->second;
    param.key           = parts[0] + "." + parts[1] + "." + parts[2] + "." + parts[3];
    param.keys          = std::move(parts);
    LOG_INFO("[FilterLabelReconcile] rewrite {} -> {} (label '{}' -> '{}')", old_key,
             param.key.ToRefString(), old_label, replacement->second);
}

}  // namespace

void ReconcileFilterLabels(ActionAlg& algorithm, const std::string& scope) {
    std::map<std::string, const ActionNode*> nodes;
    for (const auto& node : algorithm.workFlow)
        nodes[node.flowActionId] = &node;

    std::map<std::string, std::string> global_mapping;
    std::set<std::string> conflicting;
    for (auto& node : algorithm.workFlow) {
        if (node.actionId != PAFilter_Code && node.actionId != BAFilter_Code)
            continue;

        std::set<std::string> seen_labels;
        std::vector<std::string> configured_labels;
        for (const auto& param : node.configObject.params) {
            const auto parts = util::Split(param.key.ToRefString(), ".");
            if (parts.size() == 4 && parts[0] == "filter" && seen_labels.insert(std::string(parts[1])).second)
                configured_labels.emplace_back(parts[1]);
        }
        if (configured_labels.empty())
            continue;

        const auto* detector = FindDetector(node, nodes);
        if (!detector)
            continue;
        const auto labels = LoadModelLabels(AtomicCodeOf(*detector));
        if (labels.empty())
            continue;

        std::map<std::string, std::string> mapping;
        for (const auto& configured : configured_labels) {
            const auto current = MatchCurrentLabel(configured, labels, configured_labels);
            if (!current.empty() && current != configured)
                mapping[configured] = current;
        }
        if (mapping.empty())
            continue;

        for (auto& param : node.configObject.params)
            RewriteFilterKey(param, mapping);

        for (const auto& [old_label, new_label] : mapping) {
            LOG_INFO("[FilterLabelReconcile][{}] alg={} node={} model={} '{}' -> '{}'", scope,
                     algorithm.algorithmCode, node.flowActionId, AtomicCodeOf(*detector), old_label,
                     new_label);
            const auto existing = global_mapping.find(old_label);
            if (existing == global_mapping.end())
                global_mapping[old_label] = new_label;
            else if (existing->second != new_label)
                conflicting.insert(old_label);
        }
    }

    for (const auto& label : conflicting)
        global_mapping.erase(label);
    if (global_mapping.empty())
        return;

    for (auto& param : algorithm.pictureDefaults)
        RewriteFilterKey(param, global_mapping);
}

}  // namespace cosmo
