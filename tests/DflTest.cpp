#ifdef NDEBUG
#undef NDEBUG
#endif
#include "ai/Yolo.hpp"
#include "ai/Overlay.hpp"
#include <cassert>
#include <cstring>
#include <stdexcept>

static void testHeads(bool nhwc, bool sum)
{
    std::vector<std::vector<float>> storage;
    std::vector<ai::Tensor> heads;
    for (int grid : {4,2,1}) {
        auto add = [&](int channels) {
            storage.emplace_back(grid*grid*channels,0.f);
            heads.push_back({channels,grid,grid,nhwc,storage.back().data()});
        };
        add(64);
        add(2);
        if (sum) add(1);
    }
    // Grid cell (1,1), stride 8. All four sides peak at bin 1.
    for (int c=1; c<64; c+=16) storage[0][nhwc ? 5*64+c : c*16+5]=1000;
    storage[1][nhwc ? 11 : 21]=0.9f;
    const ai::Letterbox map{32,24,0,4,64,48};
    if (sum) {
        assert(ai::decodeDfl(heads,32,32,map).empty());
        storage[2][5]=1;
    }
    auto boxes=ai::decodeDfl(heads,32,32,map);
    assert(boxes.size()==1 && boxes[0].classId==1);
    assert(boxes[0].left==8 && boxes[0].right==40);
    assert(boxes[0].top==0 && boxes[0].bottom==32);
    heads.back().width=3;
    try { ai::validateDfl(heads,32,32); assert(false); }
    catch (const std::invalid_argument&) {}
}

static void testLabels()
{
    CameraConfig cfg;
    cfg.width=640;
    cfg.height=480;
    FramePool pool(2,640*480*3/2);
    auto src=pool.acquire();
    std::memset(src->data.get(),128,src->size);
    auto frame=ai::overlay(pool,src,cfg,{{0,.926f,20,100,200,240},{2,.999f,610,0,640,64}});
    // PERSON 93% above the box. P and 9 retain their strokes at half scale.
    auto pixel=[&](int x,int y) {
        const auto* a=frame->data.get()+y*640+x;
        return (a[0]+a[1]+a[640]+a[641])/4;
    };
    assert(pixel(20,78)==24 && pixel(24,82)==235 && pixel(32,82)==24);
    assert(pixel(24+7*12,82)==24 && pixel(26+7*12,82)==235);
    assert(pixel(24+9*12,82)==235 && pixel(20,100)==145);
    // CAR 100% is clamped to the right edge and below the top border.
    assert(pixel(538,4)==24 && pixel(638,24)==24 && pixel(636,0)==145);
    assert(src->data[82*640+24]==128);
}

int main()
{
    testLabels();
    for (bool layout : {false,true})
        for (bool sum : {false,true}) testHeads(layout,sum);
    FramePool pool(2,384);
    CameraConfig cfg;
    cfg.width=cfg.height=16;
    auto src=pool.acquire();
    src->sequence=17;
    std::memset(src->data.get(),128,384);
    assert(ai::overlay(pool,src,cfg,{})==src);
    std::vector<ai::Detection> boxes{{1,.9f,-2,0,20,17}};
    auto painted=ai::overlay(pool,src,cfg,boxes);
    assert(painted!=src && painted->sequence==17 && src->data[0]==128);
    assert(painted->data[0]==145 && painted->data[255]==145);
    assert(painted->data[256]==54 && painted->data[383]==34);
    assert(painted->data[8*16+8]==128);
    assert(ai::overlay(pool,src,cfg,boxes)==src);
}
