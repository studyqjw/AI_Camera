#include "ai/Yolo.hpp"
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <string>

namespace ai {
Letterbox prepareRgb(const Input& in, int w, int h, std::vector<uint8_t>& rgb)
{
    const int sw = in.width, sh = in.height;
    if (sw <= 0 || sh <= 0 || sw % 2 || sh % 2 || !in.nv12 || !in.nv12->data ||
        in.nv12->size != uint64_t(sw) * sh * 3 / 2 ||
        w < 1 || h < 1 || w > 4096 || h > 4096)
        throw std::invalid_argument("Invalid NV12 frame or model dimensions");

    const double scale = std::min(double(w) / sw, double(h) / sh);
    int rw = std::max(1, int(std::round(sw * scale)));
    int rh = std::max(1, int(std::round(sh * scale)));
    const int left = (w - rw) / 2, top = (h - rh) / 2;
    rgb.assign(w * h * 3, 114);
    const auto* yPlane = in.nv12->data.get();
    const auto* uvPlane = yPlane + size_t(sw) * sh;
    // Nearest neighbour sampling, NV12 limited-range BT.601.
    for (int y = 0; y < rh; ++y) {
        const size_t sy = (2 * y + 1) * int64_t(sh) / (2 * rh);
        auto* dst = rgb.data() + ((top + y) * w + left) * 3;
        for (int x = 0; x < rw; ++x) {
            const int sx = (2 * x + 1) * int64_t(sw) / (2 * rw);
            const auto* uv = uvPlane + sy / 2 * sw + (sx & ~1);
            int c = 298 * (yPlane[sy * sw + sx] - 16) + 128;
            int u = uv[0] - 128, v = uv[1] - 128;
            *dst++ = std::clamp((c + 409 * v) / 256, 0, 255);
            *dst++ = std::clamp((c - 100 * u - 208 * v) / 256, 0, 255);
            *dst++ = std::clamp((c + 516 * u) / 256, 0, 255);
        }
    }
    return {rw, rh, left, top, sw, sh};
}

static double area(int w, int h) { return double(std::max(0,w)) * std::max(0,h); }

static bool overlaps(const Detection& a, const Detection& b)
{
    if (a.classId != b.classId) return false;
    double intersection = area(std::min(a.right,b.right) - std::max(a.left,b.left),
                               std::min(a.bottom,b.bottom) - std::max(a.top,b.top));
    double total = area(a.right-a.left,a.bottom-a.top) + area(b.right-b.left,b.bottom-b.top);
    return intersection > 0.45 * (total - intersection);
}

static std::vector<Detection> suppress(std::vector<Detection>& boxes)
{
    std::stable_sort(boxes.begin(), boxes.end(), [](const auto& a, const auto& b) {
        return a.confidence > b.confidence;
    });
    std::vector<Detection> kept;
    for (const auto& b : boxes) {
        if (std::none_of(kept.begin(), kept.end(), [&](const auto& a){ return overlaps(a,b); }))
            kept.push_back(b);
        if (kept.size() == 300) break;
    }
    return kept;
}

static void appendBox(std::vector<Detection>& boxes, const Letterbox& m, int id,
                      float best, double x, double y, double w, double h)
{
    auto coord = [](double x, int pad, int resized, int src) {
        return int(std::round(std::clamp((x - pad) / resized, 0., 1.) * src));
    };
    Detection b{id, best,
        coord(x-w/2,m.left,m.width,m.sourceWidth), coord(y-h/2,m.top,m.height,m.sourceHeight),
        coord(x+w/2,m.left,m.width,m.sourceWidth), coord(y+h/2,m.top,m.height,m.sourceHeight)};
    if (b.right > b.left && b.bottom > b.top) boxes.push_back(b);

}

std::vector<Detection> decodeYolo(const float* data, size_t elements, int channels,
                                  int n, const Letterbox& m)
{
    if (!data || channels < 5 || channels > 1028 || n <= 0 || n > 100000 ||
        elements != size_t(channels) * n || m.width <= 0 || m.height <= 0 ||
        m.sourceWidth <= 0 || m.sourceHeight <= 0)
        throw std::invalid_argument("Invalid YOLO output");
    std::vector<Detection> boxes;
    for (int i = 0; i < n; ++i) {
        int id = -1;
        float best = 0;
        for (int j = 4; j < channels; ++j) {
            float score = data[j*n+i];
            if (score > best && score <= 1) { best = score; id = j - 4; }
        }
        if (best < 0.25f) continue;
        double x = data[i], y = data[n+i], w = data[2*n+i], h = data[3*n+i];
        if (!std::isfinite(x+y+w+h) || w <= 0 || h <= 0) continue;
        appendBox(boxes,m,id,best,x,y,w,h);
    }
    return suppress(boxes);
}

void validateDfl(const std::vector<Tensor>& out, int width, int height)
{
    if ((out.size()!=6 && out.size()!=9) || width<32 || height<32 ||
        width>4096 || height>4096 || width%32 || height%32)
        throw std::invalid_argument("Expected 3 YOLOv8 heads with strides 8/16/32");
    const size_t group = out.size()/3;
    for (size_t i=0; i<out.size(); ++i) {
        const auto& t = out[i];
        const int stride = 8 << (i/group);
        if (t.width != width/stride || t.height != height/stride ||
            (i%group==0 && (t.channels!=out[0].channels || t.channels<8 ||
                            t.channels>256 || t.channels%4)) ||
            (i%group==1 && (t.channels!=out[1].channels || t.channels<1 || t.channels>1024)) ||
            (i%group==2 && t.channels!=1))
            throw std::invalid_argument("Invalid YOLOv8 DFL box/class/sum shape at output " +
                                        std::to_string(i));
    }
}

// Expected distance under a stable softmax over each side's logits.
static double distance(const Tensor& t, int cell, int side)
{
    const int bins = t.channels/4, start = side*bins;
    float peak = t.at(cell,start);
    for (int j=1; j<bins; ++j) peak = std::max(peak,t.at(cell,start+j));
    double sum=0, weighted=0;
    for (int j=0; j<bins; ++j) {
        double weight = std::exp(double(t.at(cell,start+j))-peak);
        sum += weight;
        weighted += j*weight;
    }
    return weighted/sum;
}

std::vector<Detection> decodeDfl(const std::vector<Tensor>& out, int width,
                                 int height, const Letterbox& m)
{
    validateDfl(out,width,height);
    for (const auto& t : out)
        if (!t.data) throw std::invalid_argument("Missing DFL data");
    const size_t group = out.size()/3;
    std::vector<Detection> boxes;
    for (size_t i=0; i<out.size(); i+=group) {
        const auto& box = out[i];
        const auto& scores = out[i+1];
        const int stride = width/box.width;
        for (int k=0; k<box.width*box.height; ++k) {
            if (group==3 && out[i+2].at(k,0)<0.25f) continue;
            float best=0;
            int id=-1;
            for (int c=0; c<scores.channels; ++c) {
                float score=scores.at(k,c);
                if (std::isfinite(score) && score>best) { best=score; id=c; }
            }
            if (best<0.25f) continue;
            double x=k%box.width+0.5, y=k/box.width+0.5;
            double l=(x-distance(box,k,0))*stride, t=(y-distance(box,k,1))*stride;
            double r=(x+distance(box,k,2))*stride, b=(y+distance(box,k,3))*stride;
            if (std::isfinite(l+t+r+b))
                appendBox(boxes,m,id,std::min(best,1.f),(l+r)/2,(t+b)/2,r-l,b-t);
        }
    }
    return suppress(boxes);
}
}
