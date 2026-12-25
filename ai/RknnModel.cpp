#include "ai/RknnModel.hpp"
#include "ai/Yolo.hpp"
#include <rknn_api.h>
#include <stdexcept>

namespace ai {
namespace {
void check(int rc, const char* op)
{
    if (rc != RKNN_SUCC)
        throw std::runtime_error(std::string(op) + " failed: " + std::to_string(rc));
}

struct Model {
    rknn_context ctx{};
    int width{}, height{}, channels{}, candidates{};
    std::vector<uint8_t> rgb;
    std::vector<Tensor> heads;
    std::vector<rknn_output> outputs;

    ~Model() { if (ctx) rknn_destroy(ctx); }

    void init(std::string& path, unsigned worker)
    {
        constexpr rknn_core_mask cores[]{RKNN_NPU_CORE_0, RKNN_NPU_CORE_1, RKNN_NPU_CORE_2};
        if (worker >= 3) throw std::invalid_argument("Expected RK3588 worker 0..2");
        check(rknn_init(&ctx, path.data(), 0, 0, nullptr), "rknn_init");
        check(rknn_set_core_mask(ctx, cores[worker]), "rknn_set_core_mask");
        rknn_input_output_num count{};
        check(rknn_query(ctx, RKNN_QUERY_IN_OUT_NUM, &count, sizeof(count)), "query IO");
        if (count.n_input != 1 || (count.n_output != 1 && count.n_output != 6 && count.n_output != 9))
            throw std::runtime_error("Expected one RGB input and 1, 6 or 9 YOLOv8 outputs");
        rknn_tensor_attr in{}, out{};
        check(rknn_query(ctx, RKNN_QUERY_INPUT_ATTR, &in, sizeof(in)), "query input");

        const bool hwc = in.fmt == RKNN_TENSOR_NHWC;
        if ((!hwc && in.fmt != RKNN_TENSOR_NCHW) || in.n_dims != 4 ||
            in.dims[0] != 1 || in.dims[hwc ? 3 : 1] != 3)
            throw std::runtime_error("Expected a static batch-1 RGB model");
        width = in.dims[hwc ? 2 : 3];
        height = in.dims[hwc ? 1 : 2];
        if (width <= 0 || height <= 0 || width > 4096 || height > 4096 ||
            in.n_elems != unsigned(width * height * 3))
            throw std::runtime_error("Invalid model input size");
        outputs.resize(count.n_output);
        for (uint32_t i=0; i<count.n_output; ++i) {
            out = {};
            out.index = i;
            check(rknn_query(ctx, RKNN_QUERY_OUTPUT_ATTR, &out, sizeof(out)), "query output");
            if (count.n_output==1) break;
            const bool nhwc = out.fmt==RKNN_TENSOR_NHWC;
            if ((!nhwc && out.fmt!=RKNN_TENSOR_NCHW) || out.n_dims!=4 || out.dims[0]!=1 ||
                uint64_t(out.dims[1])*out.dims[2]*out.dims[3]!=out.n_elems)
                throw std::runtime_error("Expected batch-1 NCHW or NHWC DFL output");
            heads.push_back({int(out.dims[nhwc?3:1]),int(out.dims[nhwc?1:2]),
                             int(out.dims[nhwc?2:3]),nhwc,nullptr});
        }
        if (!heads.empty()) {
            validateDfl(heads,width,height);
            return;
        }
        if (out.n_dims != 3 || out.dims[0] != 1 || out.dims[1] < 5 ||
            out.dims[1] > 1028 || !out.dims[2] || out.dims[2] > 100000 ||
            out.n_elems != out.dims[1] * out.dims[2])
            throw std::runtime_error("Expected YOLOv8 output [1,4+classes,N]");
        channels = out.dims[1];
        candidates = out.dims[2];
    }

    std::vector<Detection> run(const Input& frame)
    {
        auto map = prepareRgb(frame, width, height, rgb);
        rknn_input in{};
        in.type = RKNN_TENSOR_UINT8;
        in.fmt = RKNN_TENSOR_NHWC;
        in.buf = rgb.data();
        in.size = static_cast<uint32_t>(rgb.size());
        check(rknn_inputs_set(ctx, 1, &in), "rknn_inputs_set");
        check(rknn_run(ctx, nullptr), "rknn_run");
        const auto count = static_cast<uint32_t>(outputs.size());
        for (uint32_t i=0; i<count; ++i) {
            outputs[i] = {};
            outputs[i].index = i;
            outputs[i].want_float = 1;
        }
        check(rknn_outputs_get(ctx, count, outputs.data(), nullptr), "rknn_outputs_get");
        struct Release {
            rknn_context ctx;
            uint32_t count;
            rknn_output* out;
            ~Release() { rknn_outputs_release(ctx, count, out); }
        } release{ctx, count, outputs.data()};
        if (!heads.empty()) {
            for (uint32_t i=0; i<count; ++i) {
                auto& t = heads[i];
                if (outputs[i].size != sizeof(float)*t.channels*t.width*t.height)
                    throw std::runtime_error("Unexpected RKNN DFL output byte count");
                t.data = static_cast<const float*>(outputs[i].buf);
            }
            return decodeDfl(heads,width,height,map);
        }
        const auto& out = outputs.front();
        if (out.size != size_t(channels) * candidates * sizeof(float))
            throw std::runtime_error("Unexpected RKNN output byte count");
        return decodeYolo(static_cast<float*>(out.buf), out.size / sizeof(float),
                          channels, candidates, map);
    }
};
}

InferencePool::Detector makeRknnDetector(std::string path, unsigned worker)
{
    auto model = std::make_shared<Model>();
    model->init(path, worker);
    return [model](const Input& input) { return model->run(input); };
}
}
