// AI classifier action for per-target classification within the flow pipeline.

#pragma once

#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "flow/classify/AiClassifierBase.h"

namespace cosmo {
class AiClassifier : public AiClassifierBase {
public:
    AiClassifier(const std::string& taskId, ActionNode& action);
    ~AiClassifier() = default;

private:
    bool CheckDataAvailable(AlgDataPtr algData) override;
    void HandFramesEx(std::vector<AlgDataPtr> algDatas) override;

    struct ClassificationCacheEntry {
        util::Box box;
        int64_t timestamp_ms{0};
        std::vector<AiConfidence> classifyRst;
        std::vector<AiAttribute> attrRst;
        std::vector<AiOcrValue> ocrRst;
        AiDetectMatchHighScoreInfo matchInfo;
    };

    bool TryApplyCachedClassification(AiDetectRstEl& target, int64_t now_ms) const;
    void StoreClassification(const AiDetectRstEl& target, int64_t now_ms);

    std::unordered_map<std::string, ClassificationCacheEntry> classification_cache_;
};
using AiClassifierPtr = std::shared_ptr<AiClassifier>;
}  // namespace cosmo
