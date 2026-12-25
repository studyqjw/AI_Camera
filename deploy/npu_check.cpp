#include <rknn_api.h>
#include <cstdio>
#include <cstdlib>
#include <vector>

static void check(int status, const char* operation) {
    if (status != RKNN_SUCC) {
        std::fprintf(stderr, "%s failed: %d\n", operation, status);
        std::exit(1);
    }
}

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    rknn_context ctx{};
    check(rknn_init(&ctx, argv[1], 0, 0, nullptr), "init");
    rknn_sdk_version v{};
    check(rknn_query(ctx, RKNN_QUERY_SDK_VERSION, &v, sizeof v), "version");
    std::printf("API %s, driver %s\n", v.api_version, v.drv_version);
    rknn_input_output_num io{};
    check(rknn_query(ctx, RKNN_QUERY_IN_OUT_NUM, &io, sizeof io), "counts");
    rknn_tensor_attr a{};
    check(rknn_query(ctx, RKNN_QUERY_INPUT_ATTR, &a, sizeof a), "input");
    if (io.n_input!=1 || io.n_output!=1 || a.n_dims!=4 || a.dims[0]!=1 ||
        a.dims[a.fmt==RKNN_TENSOR_NHWC ? 3 : 1]!=3 || !a.n_elems || a.n_elems>16777216) {
        std::fprintf(stderr,"Expected single RGB input and one classification output\n");
        rknn_destroy(ctx);
        return 1;
    }
    std::vector<unsigned char> pixels(a.n_elems, 128);
    rknn_input in{};
    in.type=RKNN_TENSOR_UINT8;
    in.fmt=RKNN_TENSOR_NHWC;
    in.size=a.n_elems;
    in.buf=pixels.data();
    const rknn_core_mask cores[]={RKNN_NPU_CORE_0,RKNN_NPU_CORE_1,RKNN_NPU_CORE_2};
    for (int i=0;i<3;++i) {
        std::printf("Core %d: ",i);
        std::fflush(stdout);
        check(rknn_set_core_mask(ctx,cores[i]),"core mask");
        check(rknn_inputs_set(ctx,1,&in),"inputs");
        check(rknn_run(ctx,nullptr),"run");
        rknn_output out{};
        out.want_float=1;
        check(rknn_outputs_get(ctx,1,&out,nullptr),"outputs");
        const bool ok=out.buf && out.size>=sizeof(float);
        auto bytes=out.size;
        check(rknn_outputs_release(ctx,1,&out),"release");
        if (!ok) { rknn_destroy(ctx); return 1; }
        std::printf("OK (%u bytes)\n",bytes);
    }
    check(rknn_destroy(ctx),"destroy");
}
