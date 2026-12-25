#pragma once
#include "ai/InferencePool.hpp"
#include <string>

namespace ai {
InferencePool::Detector makeRknnDetector(std::string path, unsigned worker);
}
