#ifndef _CAMERA_HPP__
#define _CAMERA_HPP__

#include <linux/videodev2.h>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "common/CameraFrame.hpp"
#include "camera/CaptureBuffer.hpp"
#include "common/AppConfig.hpp"

enum class PixelFormat{
    MJPG, 
    YUYV,
    NV12
};

// 定义Camera父类抽象类
class Camera{

    public:
        virtual ~Camera() = default;
        //  获取摄像头格式
        virtual PixelFormat get_format() const = 0;

        // 单线程调用。超时、信号中断或坏帧返回空值，设备故障抛出异常。
        virtual std::optional<CameraFrame> readFrame(int timeoutMs) = 0;
};

class V4L2_Camera : public Camera{

    public:
        V4L2_Camera(const std::string &device,const std::string &format,const CameraConfig &video);
        ~V4L2_Camera() override;

        V4L2_Camera(const V4L2_Camera &) = delete;
        V4L2_Camera &operator=(const V4L2_Camera &) = delete;
    public:
        PixelFormat get_format() const override;
        std::optional<CameraFrame> readFrame(int timeoutMs) override;
        void setCaptureBuffer(CaptureBuffer& buffer) { captureBuffer = &buffer; }

    private:
        struct Mapping {
            void *address;
            std::size_t length;
        };

        int fd = -1;
        CaptureBuffer* captureBuffer = nullptr; // Owned by the pipeline run.
        bool streaming = false;
        PixelFormat pixelFormat;        //  图像格式

        std::vector<Mapping> mapBuffers;  //  映射缓冲区数组

        size_t rowBytes = 0;            //  每行的像素大小
        size_t stride = 0;              //  行间距大小
        size_t rows = 0;                //  行数

        void config(const CameraConfig &video, bool automatic);   //  相机参数配置
        void startStreaming();          //  开启流媒体采集
        void enqueue(uint32_t index);   //  向内核请求缓冲区
        void release() noexcept;        //  承诺不会抛出异常
        bool isMultiPlanar() const noexcept
        {
            return captureType == V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
        }
        v4l2_buf_type captureType = V4L2_BUF_TYPE_VIDEO_CAPTURE;    //  摄像头初始值为单平面
        unsigned int numPlanes = 1;     //  图像平面数
};



#endif

