// Converts picture-only algorithm graphs into equivalent real-time video graphs.

#pragma once

#include <string>

#include "util/dto/AlgorithmMsgTypes.h"

namespace cosmo {

// Returns false and a diagnostic when a picture workflow uses a construct with
// no real-time equivalent. The algorithm is modified in place on success.
[[nodiscard]] bool AdaptPictureWorkflowForRealtime(ActionAlg& algorithm, std::string& error);

}  // namespace cosmo
