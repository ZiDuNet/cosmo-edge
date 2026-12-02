// Aggregated, read-only per-camera runtime health.
#pragma once

#include <cstddef>
#include <string>
#include <vector>

#include "util/ErrorCode.h"
#include "util/dto/CameraRuntimeTypes.h"

namespace cosmo::service {

class ICameraRuntimeStatusService {
public:
    virtual ~ICameraRuntimeStatusService() = default;

    /// One camera snapshot.  Returns CameraNotExist when the id is unknown.
    virtual util::ErrorEnum GetRuntimeStatus(const std::string& videoChannelId,
                                             cosmo::CameraRuntimeStatus& status) = 0;

    /// Batch snapshot using the same filters and ordering as Camera/Page.
    /// The implementation must query task queues and latest alarms in batches,
    /// never once per camera.
    virtual util::ErrorEnum GetRuntimeStatusPage(const std::string& channelName, int channelStatus,
                                                 int pageNum, int pageSize, size_t& total,
                                                 const std::string& channelGroup, const std::string& groupId,
                                                 std::vector<cosmo::CameraRuntimeStatus>& rows) = 0;

    /// Run an on-demand end-to-end check for one camera. The stream is opened
    /// only for the duration needed to capture a frame. When algorithmCode is
    /// non-empty, one temporary picture-analysis task performs a single
    /// inference and is deleted before returning.
    virtual util::ErrorEnum SelfCheck(const std::string& videoChannelId, const std::string& algorithmCode,
                                      int timeoutMs, cosmo::CameraSelfCheckReport& report) = 0;
};

}  // namespace cosmo::service
