#pragma once

#include <string>

#include "flow/action/AlgActionBase.h"
#include "flow/common/AlgDataUnit.h"

namespace cosmo {

// Terminal node for the non-alarm flow business line:
//   BA_00011 巡检结果输出 — persist VLM description/structured results
//   BA_00012 样本采集输出 — persist a snapshot into the annotation pool
// Both endpoints are passive sinks: they read evidence already carried by
// AlgData and never dispatch downstream.
class TaskOutput : public AlgActionBase {
public:
    TaskOutput(const std::string& taskId, ActionNode& action);
    ~TaskOutput() override = default;

    void HandFrame(AlgDataPtr algData) override;
    void ActionInfo(std::vector<ActionRuntimeInfo>& actionInfos) override;

private:
    void PersistPatrolResult(const AlgDataPtr& algData);
    void PersistAnnotationSample(const AlgDataPtr& algData);
    std::string SaveJpeg(const AlgDataPtr& algData, const std::string& name_hint);
    std::string GetActionParam(const ActionNode& action, const std::string& key,
                               const std::string& fallback) const;

    std::string output_kind_;
    std::string project_id_;
    std::string output_name_;
};

}  // namespace cosmo
