// Camera group API DTOs — separate namespace so the route macro can map
// /CameraGroup/<Action> to Msg<Action>Send/Recv without colliding with the
// camera Device DTOs.
#pragma once

#include <string>
#include <vector>

#include "util/MsgBaseTypes.h"
#include "util/dto/CameraMsgTypes.h"

namespace cosmo::cameragroup {

struct MsgListRecv : public MsgRecvHead {};

struct MsgListSend : public MsgSendHead {
    struct ResData {
        std::vector<CameraGroupNode> groups;
        CameraGroupUnassignedCounts unassigned;

        friend void to_json(nlohmann::json& j, const ResData& v);
        friend void from_json(const nlohmann::json& j, ResData& v);
    } resData;
};

void to_json(nlohmann::json& j, const MsgListSend& v);
void from_json(const nlohmann::json& j, MsgListSend& v);

struct MsgAddRecv : public MsgRecvHead {
    std::string name;
    std::string parentId;
    int sortOrder{0};
};

struct MsgAddSend : public MsgSendHead {
    struct ResData {
        std::string id;

        friend void to_json(nlohmann::json& j, const ResData& v);
        friend void from_json(const nlohmann::json& j, ResData& v);
    } resData;
};

void to_json(nlohmann::json& j, const MsgAddRecv& v);
void from_json(const nlohmann::json& j, MsgAddRecv& v);
void to_json(nlohmann::json& j, const MsgAddSend& v);
void from_json(const nlohmann::json& j, MsgAddSend& v);

struct MsgUpdateRecv : public MsgRecvHead {
    std::string id;
    std::string name;
    std::string parentId;
    int sortOrder{-1};
};

struct MsgUpdateSend : public MsgSendHead {};

void to_json(nlohmann::json& j, const MsgUpdateRecv& v);
void from_json(const nlohmann::json& j, MsgUpdateRecv& v);

struct MsgDeleteRecv : public MsgRecvHead {
    std::string id;
    bool moveContents{false};
};

struct MsgDeleteSend : public MsgSendHead {};

void to_json(nlohmann::json& j, const MsgDeleteRecv& v);
void from_json(const nlohmann::json& j, MsgDeleteRecv& v);

struct MsgAssignRecv : public MsgRecvHead {
    std::vector<std::string> cameraIds;
    std::string groupId;
    bool groupSpecified{false};
};

struct MsgAssignSend : public MsgSendHead {};

void to_json(nlohmann::json& j, const MsgAssignRecv& v);
void from_json(const nlohmann::json& j, MsgAssignRecv& v);

struct MsgSortRecv : public MsgRecvHead {
    std::vector<CameraGroup> items;
};

struct MsgSortSend : public MsgSendHead {};

void to_json(nlohmann::json& j, const MsgSortRecv& v);
void from_json(const nlohmann::json& j, MsgSortRecv& v);

}  // namespace cosmo::cameragroup
