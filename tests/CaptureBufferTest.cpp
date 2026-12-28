#ifdef NDEBUG
#undef NDEBUG
#endif
#include "camera/CaptureBuffer.hpp"
#include <cassert>
#include <vector>

int main()
{
    constexpr std::size_t width = 3840, height = 2160, lines = height + height / 2;
    constexpr auto bytes = width * lines;
    CaptureBuffer pool;
    for (std::size_t stride : {width, std::size_t{4096}}) {
        const auto required = captureBytes(width, stride, lines);
        assert(required == stride * lines - (stride - width));
        std::vector<uint8_t> src(required, 255);
        for (std::size_t y = 0; y < lines; ++y)
            std::memset(src.data() + y * stride, y % 251, width);
        auto dst = pool.take(bytes);
        packCaptureRows(dst.get(), src.data(), width, stride, lines);
        for (std::size_t y = 0; y < lines; ++y)
            assert(std::memcmp(dst.get() + y * width, src.data() + y * stride, width) == 0);
        auto address = dst.get();
        pool.recycle({std::move(dst), bytes, 1});
        auto larger = pool.take(width * height * 2);
        assert(larger.get() != address);
        auto reused = pool.take(bytes);
        assert(reused.get() == address);
        assert(pool.take(bytes).get() != address);
    }
}
