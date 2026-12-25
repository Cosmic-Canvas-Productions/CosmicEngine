#pragma once
#include "InstanceAttributes.hpp"
#include "Json.h"

namespace cosmic::scene::json {
InstanceAttributes readInstanceAttributes(yyjson_val* source,std::optional<InstancePose> pose);
yyjson_mut_val* writeInstanceAttributes(yyjson_mut_doc* doc,const InstanceAttributes& attributes);
}
