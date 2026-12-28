#include "ai/Overlay.hpp"
#include <algorithm>
#include <cstring>
#include <cmath>
#include <string>
#include <string_view>
#include <stdexcept>

namespace ai {
namespace {
// Class order from the supplied YOLOv8n COCO metadata.
constexpr const char* names[] = {
    "PERSON", "BICYCLE", "CAR", "MOTORCYCLE", "AIRPLANE",
    "BUS", "TRAIN", "TRUCK", "BOAT", "TRAFFIC LIGHT",
    "FIRE HYDRANT", "STOP SIGN", "PARKING METER", "BENCH", "BIRD",
    "CAT", "DOG", "HORSE", "SHEEP", "COW",
    "ELEPHANT", "BEAR", "ZEBRA", "GIRAFFE", "BACKPACK",
    "UMBRELLA", "HANDBAG", "TIE", "SUITCASE", "FRISBEE",
    "SKIS", "SNOWBOARD", "SPORTS BALL", "KITE", "BASEBALL BAT",
    "BASEBALL GLOVE", "SKATEBOARD", "SURFBOARD", "TENNIS RACKET", "BOTTLE",
    "WINE GLASS", "CUP", "FORK", "KNIFE", "SPOON",
    "BOWL", "BANANA", "APPLE", "SANDWICH", "ORANGE",
    "BROCCOLI", "CARROT", "HOT DOG", "PIZZA", "DONUT",
    "CAKE", "CHAIR", "COUCH", "POTTED PLANT", "BED",
    "DINING TABLE", "TOILET", "TV", "LAPTOP", "MOUSE",
    "REMOTE", "KEYBOARD", "CELL PHONE", "MICROWAVE", "OVEN",
    "TOASTER", "SINK", "REFRIGERATOR", "BOOK", "CLOCK",
    "VASE", "SCISSORS", "TEDDY BEAR", "HAIR DRIER", "TOOTHBRUSH",
};

// Five bits per row, one blank column between characters.
constexpr std::string_view alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789%";
constexpr uint8_t glyphs[][7] = {
    {14,17,17,31,17,17,17}, {30,17,17,30,17,17,30}, // AB
    {15,16,16,16,16,16,15}, {30,17,17,17,17,17,30},
    {31,16,16,30,16,16,31}, {31,16,16,30,16,16,16},
    {14,17,16,23,17,17,14}, {17,17,17,31,17,17,17},
    {14,4,4,4,4,4,14}, {7,2,2,2,2,18,12},
    {17,18,20,24,20,18,17}, {16,16,16,16,16,16,31},
    {17,27,21,21,17,17,17}, {17,25,21,19,17,17,17},
    {14,17,17,17,17,17,14}, {30,17,17,30,16,16,16},
    {14,17,17,17,21,18,13}, {30,17,17,30,20,18,17},
    {15,16,16,14,1,1,30}, {31,4,4,4,4,4,4},
    {17,17,17,17,17,17,14}, {17,17,17,17,17,10,4},
    {17,17,17,21,21,21,10}, {17,17,10,4,10,17,17},
    {17,17,10,4,4,4,4}, {31,1,2,4,8,16,31},
    {14,17,19,21,25,17,14}, {4,12,4,4,4,4,14}, // 01
    {14,17,1,2,4,8,31}, {30,1,1,14,1,1,30},
    {2,6,10,18,31,2,2}, {31,16,16,30,1,1,30},
    {14,16,16,30,17,17,14}, {31,1,2,4,8,8,8},
    {14,17,17,14,17,17,14}, {14,17,17,15,1,1,14},
    {25,26,2,4,8,11,19}
};
static_assert(sizeof(glyphs)/sizeof(glyphs[0]) == alphabet.size());

std::string label(const Detection& box)
{
    std::string name = box.classId >= 0 && box.classId < 80
        ? names[box.classId] : "ID " + std::to_string(box.classId);
    const float score = std::isfinite(box.confidence) ? box.confidence : 0.f;
    return name + " " + std::to_string(std::lround(std::clamp(score,0.f,1.f)*100)) + "%";
}

void drawLabel(uint8_t* y, uint8_t* uv, int w, int h, const Detection& box)
{
    if (box.left>=box.right || box.top>=box.bottom || box.right<=0 || box.bottom<=0 ||
        box.left>=w || box.top>=h) return;
    const auto text = label(box);
    constexpr int height = 22;
    const int width = int(text.size())*12+6;
    if (width>w || height>h) return;
    const int x = std::clamp(box.left,0,w-width)&~1;
    const int top = std::max(0,box.top)&~1;
    const int t = top>=height ? top-height : std::min(top+4,h-height);
    // Neutral chroma and high luma contrast keep labels legible after encoding.
    for (int row=t; row<t+height; ++row) {
        std::memset(y+size_t(row)*w+x,24,width);
        if (!(row&1)) std::memset(uv+size_t(row/2)*w+x,128,width);
    }
    int cursor=x+4;
    for (char ch : text) {
        auto index=alphabet.find(ch);
        if (index!=std::string_view::npos) {
            for (int r=0; r<7; ++r) {
                auto* line=y+size_t(t+4+2*r)*w+cursor;
                for (int c=0; c<5; ++c) {
                    if (!(glyphs[index][r] & (16>>c))) continue;
                    line[2*c]=line[2*c+1]=235;
                    line[w+2*c]=line[w+2*c+1]=235;
                }
            }
        }
        cursor+=12;
    }
}
}

SharedFrame overlay(FramePool& pool, SharedFrame source,
                              const CameraConfig& cfg, const std::vector<Detection>& boxes)
{
    if (boxes.empty()) return source;
    const int w = cfg.width, h = cfg.height;
    if (!source || !source->data || w<=0 || h<=0 || w%2 || h%2 ||
        source->size != uint64_t(w)*h*3/2)
        throw std::invalid_argument("Invalid overlay NV12 source");
    auto dst = pool.acquire();
    if (!dst) return source;
    if (dst->size != source->size) throw std::invalid_argument("Overlay pool size mismatch");
    dst->sequence = source->sequence;
    dst->capturedUs = source->capturedUs;
    dst->wallSeconds = source->wallSeconds;
    auto* y = dst->data.get();
    std::memcpy(y,source->data.get(),source->size);
    auto* uv = y + size_t(w)*h;

    // Green BT.601 outline. Each chroma sample covers an aligned 2x2 luma block.
    auto strip = [&](int l,int t,int r,int b) {
        for (int row=t; row<b; row+=2) {
            auto* line = y + size_t(row)*w;
            std::memset(line+l,145,r-l);
            std::memset(line+w+l,145,r-l);
            auto* chroma = uv + size_t(row/2)*w;
            for (int x=l; x<r; x+=2) {
                chroma[x]=54;
                chroma[x+1]=34;
            }
        }
    };
    for (const auto& box : boxes) {
        const int l=std::clamp(box.left,0,w), t=std::clamp(box.top,0,h);
        const int r=std::clamp(box.right,0,w), b=std::clamp(box.bottom,0,h);
        if (l>=r || t>=b) continue;
        const int x0=l&~1, y0=t&~1, x1=(r+1)&~1, y1=(b+1)&~1;
        const int thickness = std::min({4,x1-x0,y1-y0});
        strip(x0,y0,x1,y0+thickness);
        strip(x0,y1-thickness,x1,y1);
        strip(x0,y0,x0+thickness,y1);
        strip(x1-thickness,y0,x1,y1);
    }
    // NMS returns highest confidence first. Draw those labels last.
    for (auto it=boxes.rbegin(); it!=boxes.rend(); ++it)
        drawLabel(y,uv,w,h,*it);
    return dst;
}
}
