#include "recording/Osd.hpp"
#include <algorithm>
#include <cctype>
#include <ctime>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace {
// 5x7 点阵，按列存储，低位在上。
constexpr std::string_view alphabet = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ-+.,:/_";
constexpr uint8_t glyphs[][5] = {
    {62,65,65,65,62},{0,66,127,64,0},{98,81,73,73,70},{34,65,73,73,54},
    {24,20,18,127,16},{39,69,69,69,57},{60,74,73,73,48},{1,113,9,5,3},
    {54,73,73,73,54},{6,73,73,41,30},
    {126,9,9,9,126},{127,73,73,73,54},{62,65,65,65,34},{127,65,65,34,28},
    {127,73,73,73,65},{127,9,9,9,1},{62,65,73,73,122},{127,8,8,8,127},
    {0,65,127,65,0},{32,64,65,63,1},{127,8,20,34,65},{127,64,64,64,64},
    {127,2,12,2,127},{127,4,8,16,127},{62,65,65,65,62},{127,9,9,9,6},
    {62,65,81,33,94},{127,9,25,41,70},{38,73,73,73,50},{1,1,127,1,1},
    {63,64,64,64,63},{31,32,64,32,31},{127,32,24,32,127},{99,20,8,20,99},
    {3,4,120,4,3},{97,81,73,69,67},
    {8,8,8,8,8},{8,8,62,8,8},{0,96,96,0,0},{0,64,48,0,0},
    {0,0,54,0,0},{96,16,8,4,3},{64,64,64,64,64}
};
static_assert(sizeof glyphs / 5 == alphabet.size());
}

void drawOsd(CameraFrame& frame, const EncoderConfig& video,
             const RecordingConfig& settings, int64_t wallSeconds)
{
    const int w = video.width, h = video.height;
    if (!frame.data || w <= 0 || h <= 0 || (w|h)&1 || frame.size != size_t(w)*h*3/2)
        throw std::invalid_argument("OSD requires packed NV12");
    std::time_t seconds = wallSeconds;
    std::tm local{};
    char stamp[32];
    if (!localtime_r(&seconds, &local) ||
        !std::strftime(stamp, sizeof stamp, "REC %Y-%m-%d %H:%M:%S", &local))
        throw std::runtime_error("Invalid OSD timestamp");
    std::vector<std::string> lines{stamp};
    if (!settings.deviceId.empty()) lines.push_back("ID " + settings.deviceId);
    if (!settings.gps.empty()) lines.push_back("GPS " + settings.gps);
    if (!settings.watermark.empty()) lines.push_back(settings.watermark);
    int scale = std::max(1, h / 270);
    for (const auto& line : lines)
        scale = std::min(scale, std::max(1, w / int(6 * line.size() + 8)));
    auto y = frame.data.get();
    auto uv = y + size_t(w) * h;
    int top = 2 * scale;
    for (const auto& line : lines) {
        int left = 2 * scale;
        int right = std::min(w, left + int(line.size()*6+2)*scale);
        int bottom = std::min(h, top + 10 * scale);
        if (left >= w || top >= h) break;
        for (int r = top; r < bottom; ++r) {
            auto row = y + size_t(r)*w;
            for (int x = left; x < right; ++x) row[x] = 16 + row[x]/4;
            if (!(r & 1)) {
                auto chroma = uv + size_t(r/2)*w;
                std::fill(chroma+left, chroma+right, 128);
            }
        }
        int x = left + scale;
        for (unsigned char ch : line) {
            auto pos = alphabet.find(char(std::toupper(ch)));
            if (pos != alphabet.npos)
                for (int col=0; col<5*scale && x+col<w; ++col)
                    for (int r=0; r<7*scale && top+scale+r<h; ++r)
                        if (glyphs[pos][col/scale] & (1 << (r/scale)))
                            y[size_t(top+scale+r)*w+x+col] = 235;
            x += 6 * scale;
        }
        top = bottom;
    }
}
