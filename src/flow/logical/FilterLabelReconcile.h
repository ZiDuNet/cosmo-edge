#pragma once

#include <string>

#include "util/dto/AlgorithmMsgTypes.h"

namespace cosmo {

// Reconcile filter.<label> parameters with the labels currently exposed by the
// upstream detector model. Algorithm templates and saved workflows keep a
// snapshot of label names; model imports, localization or model replacement can
// make that snapshot stale. A stale filter silently rejects every target, so
// resolve it once when the task is built rather than mutating shared caches.
void ReconcileFilterLabels(ActionAlg& algorithm, const std::string& scope);

}  // namespace cosmo
