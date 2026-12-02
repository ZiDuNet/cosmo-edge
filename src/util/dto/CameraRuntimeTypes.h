// Per-camera runtime status types returned by the management API.
// The four stages intentionally stay separate: an online device can still
// fail to decode, and a decoding stream can still have no running analysis.

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "util/MsgBaseTypes.h"

namespace cosmo {

struct CameraRuntimeStage {
    // Stable machine-readable states, for example online/offline/flowing/
    // stalled/running/degraded/failed/active/inactive/idle.
    std::string state;
    // Stable reason code; never contains stream URLs or credentials.
    std::string reason;

    friend void to_json(nlohmann::json& j, const CameraRuntimeStage& v);
    friend void from_json(const nlohmann::json& j, CameraRuntimeStage& v);
};

struct CameraRuntimeTaskStatus {
    std::string taskId;
    std::string algorithmId;
    std::string algorithmName;
    std::string runtimeState;
    bool enabled{false};
    bool ready{false};
    double fps{0.0};
    uint64_t queueDepth{0};
    double processFps{0.0};
    double discardFps{0.0};
    double averageNodeDurationMs{0.0};
    int failedNodes{0};

    friend void to_json(nlohmann::json& j, const CameraRuntimeTaskStatus& v);
    friend void from_json(const nlohmann::json& j, CameraRuntimeTaskStatus& v);
};

struct CameraRuntimeMetrics {
    double sourceFps{0.0};
    int64_t lastFrameAgeMs{-1};
    uint64_t reconnectCount{0};
    double inferenceFps{0.0};
    uint64_t queueDepth{0};
    double processFps{0.0};
    double discardFps{0.0};
    double averageNodeDurationMs{0.0};
    int failedNodes{0};

    friend void to_json(nlohmann::json& j, const CameraRuntimeMetrics& v);
    friend void from_json(const nlohmann::json& j, CameraRuntimeMetrics& v);
};

struct CameraRuntimeLastAlarm {
    std::string eventId;
    int64_t timestamp{0};
    std::string category;
    std::string algorithmCode;

    friend void to_json(nlohmann::json& j, const CameraRuntimeLastAlarm& v);
    friend void from_json(const nlohmann::json& j, CameraRuntimeLastAlarm& v);
};

struct CameraRuntimeStatus {
    std::string videoChannelId;
    std::string channelName;
    std::string groupId;
    std::string groupName;
    int channelType{0};
    std::string decoder;
    std::string decoderBackend;
    int width{0};
    int height{0};
    std::string codec;
    int64_t sampledAtMs{0};
    std::string overall;  // healthy/attention/error/idle/unknown

    CameraRuntimeStage access;
    CameraRuntimeStage decode;
    CameraRuntimeStage inference;
    CameraRuntimeStage patrol;
    CameraRuntimeMetrics metrics;
    std::vector<CameraRuntimeTaskStatus> tasks;
    CameraRuntimeLastAlarm lastAlarm;

    friend void to_json(nlohmann::json& j, const CameraRuntimeStatus& v);
    friend void from_json(const nlohmann::json& j, CameraRuntimeStatus& v);
};

struct CameraSelfCheckStage {
    std::string key;
    std::string state;   // passed/failed/skipped
    std::string reason;  // Stable code; never contains source URLs or credentials.
    std::string detail;
    int64_t durationMs{0};

    friend void to_json(nlohmann::json& j, const CameraSelfCheckStage& v);
    friend void from_json(const nlohmann::json& j, CameraSelfCheckStage& v);
};

struct CameraSelfCheckModel {
    std::string algorithmCode;
    std::string algorithmName;
    std::string taskId;
    bool boundToCamera{false};
    bool ready{false};
    std::string status;  // passed/failed/skipped
    size_t targetCount{0};
    size_t nodeCount{0};
    size_t failedNodeCount{0};
    int64_t inferenceMs{0};
    std::string errorNodeId;

    friend void to_json(nlohmann::json& j, const CameraSelfCheckModel& v);
    friend void from_json(const nlohmann::json& j, CameraSelfCheckModel& v);
};

struct CameraSelfCheckReport {
    std::string checkId;
    std::string videoChannelId;
    std::string channelName;
    int64_t startedAtMs{0};
    int64_t completedAtMs{0};
    int64_t durationMs{0};
    std::string overall;  // passed/failed
    std::string decoder;
    std::string decoderBackend;
    int width{0};
    int height{0};
    std::string pixelFormat;
    std::string codec;
    size_t jpegBytes{0};
    std::vector<CameraSelfCheckStage> stages;
    CameraSelfCheckModel model;
    std::vector<std::string> recommendations;

    friend void to_json(nlohmann::json& j, const CameraSelfCheckReport& v);
    friend void from_json(const nlohmann::json& j, CameraSelfCheckReport& v);
};

}  // namespace cosmo
