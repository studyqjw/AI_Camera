#include "camera/Camera.hpp"

#include <fcntl.h>
#include <iostream>
#include <sys/ioctl.h>
#include <system_error>
#include <sys/mman.h>
#include <poll.h>
#include <cstring>
#include <unistd.h>
#include <linux/videodev2.h>

using namespace std;
namespace {
constexpr auto captureType = V4L2_BUF_TYPE_VIDEO_CAPTURE;
constexpr auto memoryType = V4L2_MEMORY_MMAP;

static int control(int fd, unsigned long request, void *arg) 
{
    int result;
    
    do 
    {
        result = ioctl(fd, request, arg);
    } while (result < 0 && errno == EINTR);

    return result;
}

void checked(int fd, unsigned long request, void *arg, const char *operation) 
{
    if (control(fd, request, arg) < 0) 
    {
        //  抛出异常
        throw system_error( errno, std::generic_category(), operation);
    }
}
}


//  有参构造
V4L2_Camera::V4L2_Camera(const std::string &device,const std::string &format,const CameraConfig &video)
{
    if(format == "MJPG")
    {
        pixelFormat = PixelFormat::MJPG;
    }
    else if(format == "YUYV")
    {
        pixelFormat = PixelFormat::YUYV;
    }
    else {
        //  抛出参数错误的异常
        throw std::invalid_argument("Expected MJPG or YUYV");
    }

    fd = open(device.c_str(), O_RDWR | O_NONBLOCK | O_CLOEXEC);
    if(fd < 0)
    {
        //  抛出异常
        throw system_error( errno, std::generic_category(), device);
    }

    
    //  构造中途失败时对象的析构函数不会运行，必须回收已映射的部分缓冲区。
    try {
        config(video);
        startStreaming();
        cerr << device << " " << format << " " << video.width << "x" << video.height
            << " requested fps=" << video.fps << " buffers_num=" << mapBuffers.size() << '\n';
    } catch (...) {
        release();
        throw;
    }

}



void V4L2_Camera::config(const CameraConfig &video)
{
    //  获取摄像头支持的格式
    v4l2_capability caps{};
    checked(fd, VIDIOC_QUERYCAP, &caps, "VIDIOC_QUERYCAP");


    //  判断摄像头是否支持视频采集模式和流式输出模式
    const auto flags = (caps.capabilities & V4L2_CAP_DEVICE_CAPS) ? 
                                caps.device_caps : caps.capabilities;

    
    if (!(flags & V4L2_CAP_VIDEO_CAPTURE) || !(flags & V4L2_CAP_STREAMING)) 
    {
        throw std::runtime_error("Expected a single-planar V4L2 streaming capture node");
    }

    //  设置图像格式
    v4l2_format format{};
    format.type = captureType;
    auto &pix = format.fmt.pix;
    const auto fourcc = this->pixelFormat == PixelFormat::MJPG ? V4L2_PIX_FMT_MJPEG : V4L2_PIX_FMT_YUYV;
    pix.width = video.width;
    pix.height = video.height;
    pix.pixelformat = fourcc;
    pix.field = V4L2_FIELD_NONE;
    checked(fd, VIDIOC_S_FMT, &format, "VIDIOC_S_FMT");

    //  判断实际设置的图像格式是否符合要求
    if (pix.width != static_cast<unsigned>(video.width) ||
        pix.height != static_cast<unsigned>(video.height) || pix.pixelformat != fourcc ||
        pix.field != V4L2_FIELD_NONE) {
        throw std::runtime_error(
            "Driver changed format, dimensions or field; check v4l2-ctl --list-formats-ext");
    }

    //  例如640*480
    rows = pix.height;          //  行数640行
    rowBytes = pix.width * 2;   //  一行有 480*2 个字节（取决于像素格式）
    stride = pix.bytesperline;  //  行间距
    if (pixelFormat == PixelFormat::YUYV && (stride < rowBytes || stride > pix.sizeimage / rows)) 
    {
        throw std::runtime_error("Invalid YUYV stride or sizeimage");
    }


    // timeperframe 表示每帧占用的秒数。固定帧率设备可只读取当前值。
    v4l2_streamparm params{};
    params.type = captureType;
    //  获取流参数
    checked(fd, VIDIOC_G_PARM, &params, "VIDIOC_G_PARM");

    auto &capture = params.parm.capture;
    auto &period = capture.timeperframe;
    if (capture.capability & V4L2_CAP_TIMEPERFRAME) 
    {
        period = {1, static_cast<unsigned>(video.fps)};
        checked(fd, VIDIOC_S_PARM, &params, "VIDIOC_S_PARM");
    }
    if (!period.numerator || std::uint64_t(period.numerator) * video.fps != period.denominator) 
    {
        throw std::runtime_error("Requested FPS unavailable; driver returned timeperframe " +
                                 std::to_string(period.numerator) + "/" +
                                 std::to_string(period.denominator));
    }
}

void V4L2_Camera::startStreaming()
{
    //  申请4个视频缓冲区
    v4l2_requestbuffers request{};
    request.type = captureType;
    request.memory = memoryType;
    request.count = 4;
    checked(fd, VIDIOC_REQBUFS, &request, "VIDIOC_REQBUFS");
    if (request.count < 2) 
    {
        throw std::runtime_error("Need at least two V4L2 buffers");
    }
    //  预留容量，减少动态扩容
    mapBuffers.reserve(request.count);
    for (unsigned i = 0; i < request.count; ++i) 
    {
        //  请求每个缓冲区的信息（起始地址，长度等）
        v4l2_buffer buffer{};
        buffer.type = captureType;
        buffer.memory = memoryType;
        buffer.index = i;
        checked(fd, VIDIOC_QUERYBUF, &buffer, "VIDIOC_QUERYBUF");
        //  映射缓冲区到用户态
        void *address = mmap(nullptr, buffer.length, PROT_READ | PROT_WRITE, MAP_SHARED, fd, buffer.m.offset);
        if (address == MAP_FAILED) 
        {
            throw std::system_error(errno, std::generic_category(), "mmap");
        }
        mapBuffers.push_back({
            address, 
            buffer.length
        });
        //  映射完成后将缓冲区交给驱动写入数据
        enqueue(i);
    }
    //  开启视频采集
    auto type = captureType;
    checked(fd, VIDIOC_STREAMON, &type, "VIDIOC_STREAMON");
    streaming = true;

}

void V4L2_Camera::enqueue(std::uint32_t index) 
{
    v4l2_buffer buffer{};
    buffer.type = captureType;
    buffer.memory = memoryType;
    buffer.index = index;
    checked(fd, VIDIOC_QBUF, &buffer, "VIDIOC_QBUF");
}


PixelFormat V4L2_Camera::get_format() const 
{
    return pixelFormat;
}


std::optional<CameraFrame> V4L2_Camera::readFrame(int timeoutMs) 
{
    
    pollfd event{};
    event.fd = fd;
    event.events = POLLIN;
    //  监听事件
    const int ready = poll(&event, 1, timeoutMs);
    if (ready == 0 || (ready < 0 && errno == EINTR)) 
    {
        return std::nullopt;    //  暂时没有数据
    }
    if (ready < 0)              //  出错
    {
        throw std::system_error(errno, std::generic_category(), "poll camera");
    }
    if (event.revents & (POLLERR | POLLHUP | POLLNVAL))     //  摄像头断开连接
    {
        throw std::runtime_error("V4L2 device disconnected or stream failed");
    }

    //  有数据，开始拿到内核缓冲区，进行数据读取
    v4l2_buffer buffer{};
    buffer.type = captureType;
    buffer.memory = memoryType;
    if (control(fd, VIDIOC_DQBUF, &buffer) < 0) 
    {
        if (errno == EAGAIN) 
        {
            return std::nullopt;
        }
        throw std::system_error(errno, std::generic_category(), "VIDIOC_DQBUF");
    }
    const auto &mapping = mapBuffers.at(buffer.index);
    const bool raw = pixelFormat == PixelFormat::YUYV;

    //  判断摄像头当前采集到的数据帧是否完整
    if ((buffer.flags & V4L2_BUF_FLAG_ERROR) || !buffer.bytesused ||
        buffer.bytesused > mapping.length ||
        (raw && buffer.bytesused < stride * (rows - 1) + rowBytes)) 
    {
        enqueue(buffer.index);
        cerr << "Dropped invalid camera frame " << buffer.sequence << '\n';
        return std::nullopt;
    }

    // QBUF 后驱动可立即覆盖原内存。只复制一次，后续由调用方接管这份独立数据。
    const auto size = raw ? rowBytes * rows : size_t(buffer.bytesused);
    CameraFrame frame{nullptr, size, buffer.sequence};
    try 
    {
        //  释放原指针地址，指向新地址
        frame.data.reset(new uint8_t[size]);
    }catch (...) 
    {
        enqueue(buffer.index);
        throw;
    }
    auto *src = static_cast<const uint8_t*>(mapping.address);
    if (raw && stride != rowBytes) 
    {
        for (size_t y = 0; y < rows; ++y) 
        {
            memcpy(frame.data.get() + y * rowBytes, src + y * stride, rowBytes);
        }
    } else 
    {
        memcpy(frame.data.get(), src, size);
    }
    enqueue(buffer.index);
    return frame;
}


void V4L2_Camera::release() noexcept
{
    if (streaming) 
    {
        auto type = captureType;
        //  只操作关闭流采集，不抛出异常
        control(fd, VIDIOC_STREAMOFF, &type);
        streaming = false;
    }
    for (const auto &mapping : mapBuffers) 
    {
        munmap(mapping.address, mapping.length);
    }
    mapBuffers.clear();
    if (fd >= 0) {
        close(fd);
        fd = -1;
    }
}

V4L2_Camera::~V4L2_Camera() 
{
    release();
}



