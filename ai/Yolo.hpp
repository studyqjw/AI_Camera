#pragma once
#include "ai/InferencePool.hpp"

namespace ai {
struct Letterbox {
    int width, height, left, top, sourceWidth, sourceHeight;
};
Letterbox prepareRgb(const Input& input, int width, int height, std::vector<uint8_t>& rgb);

// Decoded YOLOv8: [1, 4 + classes, candidates], xywh in model pixels.
std::vector<Detection> decodeYolo(const float* data, size_t elements, int channels,
                                  int candidates, const Letterbox& map);

struct Tensor {
    int channels, height, width;
    bool nhwc;
    const float* data;
    float at(int cell, int c) const {
        return data[nhwc ? cell * channels + c : c * height * width + cell];
    }
};
void validateDfl(const std::vector<Tensor>& outputs, int width, int height);
std::vector<Detection> decodeDfl(const std::vector<Tensor>& outputs, int width,
                                 int height, const Letterbox& map);
}
