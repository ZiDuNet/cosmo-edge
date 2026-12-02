#pragma once

#include <string>

#include "flow/action/ActionInstMngBase.h"
#include "flow/output/TaskOutput.h"

namespace cosmo {

class TaskOutputMng : public VectorActionMng<TaskOutput> {
public:
    TaskOutputMng() : VectorActionMng("TaskOutputMng") {}
};

}  // namespace cosmo
