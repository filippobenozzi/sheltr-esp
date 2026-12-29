#pragma once
#include <vector>
#include "bus.h"
namespace sequences { extern std::vector<String> stopped; inline void stop(const String &id) { stopped.push_back(id); } }
