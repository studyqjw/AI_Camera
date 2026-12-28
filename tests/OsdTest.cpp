#ifdef NDEBUG
#undef NDEBUG
#endif
#include "recording/Osd.hpp"
#include <cassert>
#include <algorithm>
#include <cstring>
#include <stdexcept>

int main()
{
    RecordingConfig settings;
    settings.deviceId = "RK-01";
    settings.gps = "31.23,121.47";
    settings.watermark = "PATROL 01";
    for (int w : {2, 160, 640, 3840}) {
        int h = w == 2 ? 2 : w / 2;
        EncoderConfig format{w,h,30,4000000,30};
        size_t size = size_t(w) * h * 3 / 2;
        CameraFrame frame{std::make_unique<uint8_t[]>(size+16), size, 1};
        auto ptr = frame.data.get();
        std::memset(ptr, 101, size+16);
        drawOsd(frame, format, settings, 1700000000);
        for (size_t i = size; i < size+16; ++i) assert(ptr[i] == 101);
        if (w > 2) {
            assert(std::count(ptr, ptr+w*h, 235) > 100);
            assert(ptr[w*h-1] == 101 && ptr[size-1] == 101);
            assert(std::count(ptr+w*h, ptr+size, 128) > 100);
        }
        frame.size--;
        try { drawOsd(frame, format, settings, 1700000000); assert(false); }
        catch (const std::invalid_argument&) {}
    }
}
