#pragma once

#include "MeshMotion.hpp"
#include "Json.h"

namespace cosmic::scene::json {
MeshMotion readMotion(yyjson_val* source);
yyjson_mut_val* writeMotion(yyjson_mut_doc* doc, const MeshMotion& value);
} // namespace cosmic::scene::json
