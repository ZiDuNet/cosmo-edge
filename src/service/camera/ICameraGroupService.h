// Camera group management — tree CRUD and camera assignment.
#pragma once

#include <string>
#include <vector>

#include "util/ErrorCode.h"
#include "util/dto/CameraMsgTypes.h"

namespace cosmo::service {

/// Manages the persisted camera group tree and group membership.
///
/// Groups are independent of cameras so empty groups survive restarts.
/// Membership lives on the camera as `groupId`; `channelGroup` is kept as a
/// denormalized display name for backward compatibility.
class ICameraGroupService {
public:
    virtual ~ICameraGroupService() = default;

    /// List every group with direct-member counts plus ungrouped counts.
    virtual util::ErrorEnum ListGroups(std::vector<cosmo::CameraGroupNode>& groups,
                                       cosmo::CameraGroupUnassignedCounts& unassigned) = 0;

    /// Create a group. Empty parentId creates a root group.
    virtual util::ErrorEnum AddGroup(cosmo::CameraGroup& group) = 0;

    /// Rename or reparent a group. Renaming cascades to member cameras.
    virtual util::ErrorEnum UpdateGroup(const cosmo::CameraGroup& group) = 0;

    /// Delete a group. When moveContents is false, non-empty groups are rejected;
    /// when true, child groups move to the deleted group's parent and cameras
    /// become ungrouped.
    virtual util::ErrorEnum DeleteGroup(const std::string& groupId, bool moveContents) = 0;

    /// Assign cameras to a group; empty groupId unassigns them.
    virtual util::ErrorEnum AssignCameras(const std::vector<std::string>& cameraIds,
                                          const std::string& groupId) = 0;

    /// Persist sibling ordering for the supplied groups.
    virtual util::ErrorEnum SortGroups(const std::vector<cosmo::CameraGroup>& groups) = 0;
};

}  // namespace cosmo::service
