#include "service/camera/dto/CameraGroupDto.h"

#include <nlohmann/json.hpp>

#include "util/JsonFieldOpt.h"

namespace cosmo::cameragroup {

void to_json(nlohmann::json& j, const MsgListSend::ResData& v) {
    j["groups"]     = v.groups;
    j["unassigned"] = v.unassigned;
}

void from_json(const nlohmann::json& j, MsgListSend::ResData& v) {
    JSON_OPT(j, v, groups);
    JSON_OPT(j, v, unassigned);
}

void to_json(nlohmann::json& j, const MsgAddSend::ResData& v) {
    j["id"] = v.id;
}

void from_json(const nlohmann::json& j, MsgAddSend::ResData& v) {
    JSON_OPT(j, v, id);
}

void to_json(nlohmann::json& j, const MsgListSend& v) {
    to_json(j, static_cast<const MsgSendHead&>(v));
    j["resData"] = v.resData;
}

void from_json(const nlohmann::json& j, MsgListSend& v) {
    from_json(j, static_cast<MsgSendHead&>(v));
    JSON_OPT(j, v, resData);
}

void to_json(nlohmann::json& j, const MsgAddRecv& v) {
    to_json(j, static_cast<const MsgRecvHead&>(v));
    j["name"]      = v.name;
    j["parentId"]  = v.parentId;
    j["sortOrder"] = v.sortOrder;
}

void from_json(const nlohmann::json& j, MsgAddRecv& v) {
    from_json(j, static_cast<MsgRecvHead&>(v));
    JSON_OPT(j, v, name);
    JSON_OPT(j, v, parentId);
    JSON_OPT(j, v, sortOrder);
}

void to_json(nlohmann::json& j, const MsgAddSend& v) {
    to_json(j, static_cast<const MsgSendHead&>(v));
    j["resData"] = v.resData;
}

void from_json(const nlohmann::json& j, MsgAddSend& v) {
    from_json(j, static_cast<MsgSendHead&>(v));
    JSON_OPT(j, v, resData);
}

void to_json(nlohmann::json& j, const MsgUpdateRecv& v) {
    to_json(j, static_cast<const MsgRecvHead&>(v));
    j["id"]        = v.id;
    j["name"]      = v.name;
    j["parentId"]  = v.parentId;
    j["sortOrder"] = v.sortOrder;
}

void from_json(const nlohmann::json& j, MsgUpdateRecv& v) {
    from_json(j, static_cast<MsgRecvHead&>(v));
    JSON_OPT(j, v, id);
    JSON_OPT(j, v, name);
    JSON_OPT(j, v, parentId);
    JSON_OPT(j, v, sortOrder);
}

void to_json(nlohmann::json& j, const MsgDeleteRecv& v) {
    to_json(j, static_cast<const MsgRecvHead&>(v));
    j["id"]           = v.id;
    j["moveContents"] = v.moveContents;
}

void from_json(const nlohmann::json& j, MsgDeleteRecv& v) {
    from_json(j, static_cast<MsgRecvHead&>(v));
    JSON_OPT(j, v, id);
    JSON_OPT(j, v, moveContents);
}

void to_json(nlohmann::json& j, const MsgAssignRecv& v) {
    to_json(j, static_cast<const MsgRecvHead&>(v));
    j["cameraIds"] = v.cameraIds;
    j["groupId"]   = v.groupId;
}

void from_json(const nlohmann::json& j, MsgAssignRecv& v) {
    from_json(j, static_cast<MsgRecvHead&>(v));
    JSON_OPT(j, v, cameraIds);
    JSON_OPT(j, v, groupId);
    v.groupSpecified = j.contains("groupId") && !j["groupId"].is_null();
}

void to_json(nlohmann::json& j, const MsgSortRecv& v) {
    to_json(j, static_cast<const MsgRecvHead&>(v));
    j["items"] = v.items;
}

void from_json(const nlohmann::json& j, MsgSortRecv& v) {
    from_json(j, static_cast<MsgRecvHead&>(v));
    JSON_OPT(j, v, items);
}

}  // namespace cosmo::cameragroup
