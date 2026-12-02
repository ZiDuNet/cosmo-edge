#include "util/dto/CameraRuntimeTypes.h"

#include <nlohmann/json.hpp>

#include "util/JsonFieldOpt.h"

namespace cosmo {

void to_json(nlohmann::json& j, const CameraRuntimeStage& v) {
    j["state"]  = v.state;
    j["reason"] = v.reason;
}

void from_json(const nlohmann::json& j, CameraRuntimeStage& v) {
    JSON_OPT(j, v, state);
    JSON_OPT(j, v, reason);
}

void to_json(nlohmann::json& j, const CameraRuntimeTaskStatus& v) {
    j["taskId"]                = v.taskId;
    j["algorithmId"]           = v.algorithmId;
    j["algorithmName"]         = v.algorithmName;
    j["runtimeState"]          = v.runtimeState;
    j["enabled"]               = v.enabled;
    j["ready"]                 = v.ready;
    j["fps"]                   = v.fps;
    j["queueDepth"]            = v.queueDepth;
    j["processFps"]            = v.processFps;
    j["discardFps"]            = v.discardFps;
    j["averageNodeDurationMs"] = v.averageNodeDurationMs;
    j["failedNodes"]           = v.failedNodes;
}

void from_json(const nlohmann::json& j, CameraRuntimeTaskStatus& v) {
    JSON_OPT(j, v, taskId);
    JSON_OPT(j, v, algorithmId);
    JSON_OPT(j, v, algorithmName);
    JSON_OPT(j, v, runtimeState);
    JSON_OPT(j, v, enabled);
    JSON_OPT(j, v, ready);
    JSON_OPT(j, v, fps);
    JSON_OPT(j, v, queueDepth);
    JSON_OPT(j, v, processFps);
    JSON_OPT(j, v, discardFps);
    JSON_OPT(j, v, averageNodeDurationMs);
    JSON_OPT(j, v, failedNodes);
}

void to_json(nlohmann::json& j, const CameraRuntimeMetrics& v) {
    j["sourceFps"]             = v.sourceFps;
    j["lastFrameAgeMs"]        = v.lastFrameAgeMs;
    j["reconnectCount"]        = v.reconnectCount;
    j["inferenceFps"]          = v.inferenceFps;
    j["queueDepth"]            = v.queueDepth;
    j["processFps"]            = v.processFps;
    j["discardFps"]            = v.discardFps;
    j["averageNodeDurationMs"] = v.averageNodeDurationMs;
    j["failedNodes"]           = v.failedNodes;
}

void from_json(const nlohmann::json& j, CameraRuntimeMetrics& v) {
    JSON_OPT(j, v, sourceFps);
    JSON_OPT(j, v, lastFrameAgeMs);
    JSON_OPT(j, v, reconnectCount);
    JSON_OPT(j, v, inferenceFps);
    JSON_OPT(j, v, queueDepth);
    JSON_OPT(j, v, processFps);
    JSON_OPT(j, v, discardFps);
    JSON_OPT(j, v, averageNodeDurationMs);
    JSON_OPT(j, v, failedNodes);
}

void to_json(nlohmann::json& j, const CameraRuntimeLastAlarm& v) {
    j["eventId"]       = v.eventId;
    j["timestamp"]     = v.timestamp;
    j["category"]      = v.category;
    j["algorithmCode"] = v.algorithmCode;
}

void from_json(const nlohmann::json& j, CameraRuntimeLastAlarm& v) {
    JSON_OPT(j, v, eventId);
    JSON_OPT(j, v, timestamp);
    JSON_OPT(j, v, category);
    JSON_OPT(j, v, algorithmCode);
}

void to_json(nlohmann::json& j, const CameraRuntimeStatus& v) {
    j["videoChannelId"] = v.videoChannelId;
    j["channelName"]    = v.channelName;
    j["groupId"]        = v.groupId;
    j["groupName"]      = v.groupName;
    j["channelType"]    = v.channelType;
    j["decoder"]        = v.decoder;
    j["decoderBackend"] = v.decoderBackend;
    j["width"]          = v.width;
    j["height"]         = v.height;
    j["codec"]          = v.codec;
    j["sampledAtMs"]    = v.sampledAtMs;
    j["overall"]        = v.overall;
    j["access"]         = v.access;
    j["decode"]         = v.decode;
    j["inference"]      = v.inference;
    j["patrol"]         = v.patrol;
    j["metrics"]        = v.metrics;
    j["tasks"]          = v.tasks;
    j["lastAlarm"]      = v.lastAlarm;
}

void from_json(const nlohmann::json& j, CameraRuntimeStatus& v) {
    JSON_OPT(j, v, videoChannelId);
    JSON_OPT(j, v, channelName);
    JSON_OPT(j, v, groupId);
    JSON_OPT(j, v, groupName);
    JSON_OPT(j, v, channelType);
    JSON_OPT(j, v, decoder);
    JSON_OPT(j, v, decoderBackend);
    JSON_OPT(j, v, width);
    JSON_OPT(j, v, height);
    JSON_OPT(j, v, codec);
    JSON_OPT(j, v, sampledAtMs);
    JSON_OPT(j, v, overall);
    JSON_OPT(j, v, access);
    JSON_OPT(j, v, decode);
    JSON_OPT(j, v, inference);
    JSON_OPT(j, v, patrol);
    JSON_OPT(j, v, metrics);
    JSON_OPT(j, v, tasks);
    JSON_OPT(j, v, lastAlarm);
}

void to_json(nlohmann::json& j, const CameraSelfCheckStage& v) {
    j["key"]        = v.key;
    j["state"]      = v.state;
    j["reason"]     = v.reason;
    j["detail"]     = v.detail;
    j["durationMs"] = v.durationMs;
}

void from_json(const nlohmann::json& j, CameraSelfCheckStage& v) {
    JSON_OPT(j, v, key);
    JSON_OPT(j, v, state);
    JSON_OPT(j, v, reason);
    JSON_OPT(j, v, detail);
    JSON_OPT(j, v, durationMs);
}

void to_json(nlohmann::json& j, const CameraSelfCheckModel& v) {
    j["algorithmCode"]   = v.algorithmCode;
    j["algorithmName"]   = v.algorithmName;
    j["taskId"]          = v.taskId;
    j["boundToCamera"]   = v.boundToCamera;
    j["ready"]           = v.ready;
    j["status"]          = v.status;
    j["targetCount"]     = v.targetCount;
    j["nodeCount"]       = v.nodeCount;
    j["failedNodeCount"] = v.failedNodeCount;
    j["inferenceMs"]     = v.inferenceMs;
    j["errorNodeId"]     = v.errorNodeId;
}

void from_json(const nlohmann::json& j, CameraSelfCheckModel& v) {
    JSON_OPT(j, v, algorithmCode);
    JSON_OPT(j, v, algorithmName);
    JSON_OPT(j, v, taskId);
    JSON_OPT(j, v, boundToCamera);
    JSON_OPT(j, v, ready);
    JSON_OPT(j, v, status);
    JSON_OPT(j, v, targetCount);
    JSON_OPT(j, v, nodeCount);
    JSON_OPT(j, v, failedNodeCount);
    JSON_OPT(j, v, inferenceMs);
    JSON_OPT(j, v, errorNodeId);
}

void to_json(nlohmann::json& j, const CameraSelfCheckReport& v) {
    j["checkId"]         = v.checkId;
    j["videoChannelId"]  = v.videoChannelId;
    j["channelName"]     = v.channelName;
    j["startedAtMs"]     = v.startedAtMs;
    j["completedAtMs"]   = v.completedAtMs;
    j["durationMs"]      = v.durationMs;
    j["overall"]         = v.overall;
    j["decoder"]         = v.decoder;
    j["decoderBackend"]  = v.decoderBackend;
    j["width"]           = v.width;
    j["height"]          = v.height;
    j["pixelFormat"]     = v.pixelFormat;
    j["codec"]           = v.codec;
    j["jpegBytes"]       = v.jpegBytes;
    j["stages"]          = v.stages;
    j["model"]           = v.model;
    j["recommendations"] = v.recommendations;
}

void from_json(const nlohmann::json& j, CameraSelfCheckReport& v) {
    JSON_OPT(j, v, checkId);
    JSON_OPT(j, v, videoChannelId);
    JSON_OPT(j, v, channelName);
    JSON_OPT(j, v, startedAtMs);
    JSON_OPT(j, v, completedAtMs);
    JSON_OPT(j, v, durationMs);
    JSON_OPT(j, v, overall);
    JSON_OPT(j, v, decoder);
    JSON_OPT(j, v, decoderBackend);
    JSON_OPT(j, v, width);
    JSON_OPT(j, v, height);
    JSON_OPT(j, v, pixelFormat);
    JSON_OPT(j, v, codec);
    JSON_OPT(j, v, jpegBytes);
    JSON_OPT(j, v, stages);
    JSON_OPT(j, v, model);
    JSON_OPT(j, v, recommendations);
}

}  // namespace cosmo
