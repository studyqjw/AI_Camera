#pragma once
#include "common/AppConfig.hpp"
#include "common/CameraFrame.hpp"

void drawOsd(CameraFrame& frame, const EncoderConfig& video,
             const RecordingConfig& settings, int64_t wallSeconds);
