#ifdef NDEBUG
#undef NDEBUG
#endif
#include "ai/Yolo.hpp"
#include <cassert>
#include <cstring>
#include <stdexcept>

int main()
{
    auto f = std::make_shared<CameraFrame>();
    f->size = 12;
    f->data = std::make_unique<uint8_t[]>(12);
    const uint8_t redBlack[]{81,81,16,16,81,81,16,16,90,240,128,128};
    std::memcpy(f->data.get(), redBlack, 12);
    ai::Input input{f,4,2,1,ai::Clock::now()};
    std::vector<uint8_t> rgb;
    auto m = ai::prepareRgb(input,8,8,rgb);
    assert(m.width == 8 && m.height == 4 && m.top == 2 && m.left == 0);
    assert(rgb.size()==192 && rgb[0]==114 && rgb[191]==114);
    assert(rgb[48]>=254 && rgb[49]==0 && rgb[50]==0 && rgb[66]==0);
    const float output[]{
        4,4,4,4,4,4,
        4,4,4,4,0,4,
        4,4,4,4,2,0,
        4,4,4,4,1,4,
        .8f,.9f,0,.1f,.99f,.95f,
        0,0,.85f,0,0,0
    };
    auto boxes = ai::decodeYolo(output,36,6,6,m);
    assert(boxes.size()==2 && boxes[0].classId==0 && boxes[1].classId==1);
    assert(boxes[0].confidence==.9f && boxes[0].left==1 && boxes[0].right==3);
    assert(boxes[0].top==0 && boxes[0].bottom==2);
    try { ai::decodeYolo(output,35,6,6,m); assert(false); }
    catch (const std::invalid_argument&) {}
    input.width=3;
    try { ai::prepareRgb(input,8,8,rgb); assert(false); }
    catch (const std::invalid_argument&) {}
}
