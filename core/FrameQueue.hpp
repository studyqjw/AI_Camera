#pragma once

#include "common/CameraFrame.hpp"
#include "core/BoundedQueue.hpp"

using FrameQueue = BoundedQueue<CameraFrame, 5>;
