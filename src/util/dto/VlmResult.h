#pragma once

#include <nlohmann/json.hpp>
#include <string>
#include <vector>

namespace cosmo {

// An answer is evidence even when its business decision is negative or unknown.
struct VlmResult {
    std::string nodeId;
    std::string targetId;
    std::string modelCode;
    std::string modelName;
    std::string provider;
    std::string question;
    std::string answer;
    std::string decision;
    std::string category;
    std::string severity;
    std::string description;
    std::vector<std::string> suggestions;
    std::string status;
    float confidence{0.0f};
    bool needHumanReview{false};
    double durationMs{0};
    std::string frameIndex;
    std::string timestamp;
    size_t batchSize{1};
    int promptTokens{0};
    int completionTokens{0};
};

NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(VlmResult, nodeId, targetId, modelCode, modelName, provider,
                                                question, answer, decision, category, severity, description,
                                                suggestions, status, confidence, needHumanReview, durationMs,
                                                frameIndex, timestamp, batchSize, promptTokens,
                                                completionTokens)

}  // namespace cosmo
