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
    if (video.width <= 0 || video.height <= 0 || video.fps <= 0)
        throw invalid_argument("Camera dimensions and FPS must be positive");

    if(format == "MJPG")
    {
        pixelFormat = PixelFormat::MJPG;
    }
    else if(format == "YUYV")
    {
        pixelFormat = PixelFormat::YUYV;
    }
    else if(format == "NV12" || format == "AUTO")
    {
        pixelFormat = PixelFormat::NV12;
    }
    else {
        //  抛出参数错误的异常
        throw std::invalid_argument("Expected format");
    }

    fd = open(device.c_str(), O_RDWR | O_NONBLOCK | O_CLOEXEC);
    if(fd < 0)
    {
        //  抛出异常
        throw system_error( errno, std::generic_category(), device);
    }

    
    //  构造中途失败时对象的析构函数不会运行，必须回收已映射的部分缓冲区。
    try {
        config(video, format == "AUTO");
        startStreaming();
        cerr << device << " " << (format == "AUTO" ? (pixelFormat == PixelFormat::NV12 ? "NV12" : "YUYV") : format) << " " << video.width << "x" << video.height
            << " requested fps=" << video.fps << " buffers_num=" << mapBuffers.size() << '\n';
    } catch (...) {
        release();
        throw;
    }

}



void V4L2_Camera::config(const CameraConfig &video, bool automatic)
{
    //  获取摄像头支持的格式
    v4l2_capability caps{};
    checked(fd, VIDIOC_QUERYCAP, &caps, "VIDIOC_QUERYCAP");


    //  判断摄像头是否支持视频采集模式和流式输出模式
    const auto flags = (caps.capabilities & V4L2_CAP_DEVICE_CAPS) ? 
                                caps.device_caps : caps.capabilities;

    // 2. 检查是否支持流式采集
    if (!(flags & V4L2_CAP_STREAMING))
    {
        throw std::runtime_error("Device does not support streaming");
    }
    // 3. 自动选择采集接口，并检查请求的像素格式
    uint32_t fourcc{};
    switch (pixelFormat)
    {
        case PixelFormat::MJPG:
            fourcc = V4L2_PIX_FMT_MJPEG;
            break;

        case PixelFormat::YUYV:
            fourcc = V4L2_PIX_FMT_YUYV;
            break;

        case PixelFormat::NV12:
            fourcc = V4L2_PIX_FMT_NV12;
            break;
    }
    auto supportsFormat = [&](v4l2_buf_type type)
    {
        v4l2_fmtdesc desc{};
        desc.type = type;

        for (desc.index = 0; ; ++desc.index)
        {
            if (control(fd, VIDIOC_ENUM_FMT, &desc) < 0)
            {
                if (errno == EINVAL)
                    return false;

                throw std::system_error( errno, std::generic_category(), "VIDIOC_ENUM_FMT");
            }

            if (desc.pixelformat == fourcc)
                return true;
        }
    };
    auto selectCapture = [&]() {
        if ((flags & V4L2_CAP_VIDEO_CAPTURE) && supportsFormat(V4L2_BUF_TYPE_VIDEO_CAPTURE))
            captureType = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        else if ((flags & V4L2_CAP_VIDEO_CAPTURE_MPLANE) && supportsFormat(V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE))
            captureType = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
        else
            return false;
        return true;
    };
    if (!selectCapture())
    {
        if (!automatic)
            throw runtime_error("Requested capture format is unsupported");
        fourcc = V4L2_PIX_FMT_YUYV;
        pixelFormat = PixelFormat::YUYV;
        if (!selectCapture())
            throw runtime_error("Expected NV12 or YUYV. For IMX415 select the ISP output, not a RAW capture node.");
    }

    //  设置图像格式
    v4l2_format format{};
    format.type = captureType;

    uint32_t actualWidth = 0;
    uint32_t actualHeight = 0;
    uint32_t actualFormat = 0;
    uint32_t actualField = 0;
    size_t sizeImage = 0;
    if (isMultiPlanar())
    {
        // 多平面 API
        auto &pix = format.fmt.pix_mp;

        pix.width = video.width;
        pix.height = video.height;
        pix.pixelformat = fourcc;
        pix.field = V4L2_FIELD_NONE;

        checked(fd, VIDIOC_S_FMT, &format, "VIDIOC_S_FMT");

        actualWidth = pix.width;
        actualHeight = pix.height;
        actualFormat = pix.pixelformat;
        actualField = pix.field;

        numPlanes = pix.num_planes;

        if (numPlanes != 1)
        {
            throw std::runtime_error(
                "Only one memory plane is supported");
        }

        stride = pix.plane_fmt[0].bytesperline;
        sizeImage = pix.plane_fmt[0].sizeimage;
    }
    else
    {
        // 单平面 API
        auto &pix = format.fmt.pix;

        pix.width = video.width;
        pix.height = video.height;
        pix.pixelformat = fourcc;
        pix.field = V4L2_FIELD_NONE;

        checked(fd, VIDIOC_S_FMT, &format, "VIDIOC_S_FMT");

        actualWidth = pix.width;
        actualHeight = pix.height;
        actualFormat = pix.pixelformat;
        actualField = pix.field;

        numPlanes = 1;
        stride = pix.bytesperline;
        sizeImage = pix.sizeimage;
    }
    // 5. 统一检查实际返回的格式
    if (actualWidth != static_cast<unsigned>(video.width) ||
        actualHeight != static_cast<unsigned>(video.height) ||
        actualFormat != fourcc ||
        actualField != V4L2_FIELD_NONE)
    {
        throw std::runtime_error(
            "Driver returned " + to_string(actualWidth) + "x" + to_string(actualHeight) +
            " fourcc=" + to_string(actualFormat) + " field=" + to_string(actualField) +
            ". Check ISP output size and pixel format.");
    }
    //  行数为实际分辨率的高
    rows = actualHeight;

    // 6. 根据像素格式计算每行有效字节数
    switch (pixelFormat)
    {
        case PixelFormat::YUYV:
        {
            rowBytes = size_t(actualWidth) * 2;

            if ((actualWidth & 1) ||
                stride < rowBytes ||
                sizeImage < size_t(stride) * rows)
            {
                throw std::runtime_error( "Invalid YUYV layout");
            }

            break;
        }
        case PixelFormat::NV12:
        {
            rowBytes = actualWidth;

            if ((actualWidth & 1) ||
                (actualHeight & 1) ||
                stride < rowBytes ||
                sizeImage < size_t(stride) * rows * 3 / 2)
            {
                throw std::runtime_error( "Invalid NV12 layout");
            }

            break;
        }
        case PixelFormat::MJPG:
        {
            // MJPG 是压缩数据，不按固定行大小处理
            rowBytes = 0;

            if (sizeImage == 0)
            {
                throw std::runtime_error( "Invalid MJPG sizeimage");
            }

            break;
        }
    }

    // 7. 设置帧率
    v4l2_streamparm params{};
    params.type = captureType;

    if (control(fd, VIDIOC_G_PARM, &params) == 0)
    {
        auto &capture = params.parm.capture;

        if (capture.capability & V4L2_CAP_TIMEPERFRAME)
        {
            capture.timeperframe.numerator = 1;
            capture.timeperframe.denominator = video.fps;

            checked(fd, VIDIOC_S_PARM, &params, "VIDIOC_S_PARM");
        }

        const auto &period = capture.timeperframe;

        if (period.numerator && period.denominator)
        {
            double actualFps = static_cast<double>(period.denominator) / period.numerator;

            std::cerr << "Camera FPS: " << actualFps << '\n';
        }
    }
    else
    {
        if (errno != EINVAL && errno != ENOTTY)
        {
            throw std::system_error(errno, std::generic_category(), "VIDIOC_G_PARM");
        }

        std::cerr << "Camera does not expose frame rate control\n";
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
    // 2. 查询并映射每个缓冲区
    for (unsigned i = 0; i < request.count; ++i) 
    {
        //  请求每个缓冲区的信息（起始地址，长度等）
        v4l2_plane planes[VIDEO_MAX_PLANES]{};
        v4l2_buffer buffer{};
        buffer.type = captureType;
        buffer.memory = memoryType;
        buffer.index = i;
        if (isMultiPlanar())
        {
            buffer.m.planes = planes;
            buffer.length = numPlanes;
        }
        checked(fd, VIDIOC_QUERYBUF, &buffer, "VIDIOC_QUERYBUF");
        // 根据采集接口获取映射长度和偏移
        const auto length = isMultiPlanar() ? planes[0].length : buffer.length;
        const auto offset = isMultiPlanar() ? planes[0].m.mem_offset : buffer.m.offset;
        if (length == 0)
        {
            throw std::runtime_error( "Invalid V4L2 buffer length");
        }
        //  映射缓冲区到用户态
        void *address = mmap(nullptr, length, PROT_READ | PROT_WRITE, MAP_SHARED, fd, offset);
        if (address == MAP_FAILED) 
        {
            throw std::system_error(errno, std::generic_category(), "mmap");
        }
        mapBuffers.push_back({
            address, 
            length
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
    v4l2_plane planes[VIDEO_MAX_PLANES]{};
    v4l2_buffer buffer{};
    buffer.type = captureType;
    buffer.memory = memoryType;
    buffer.index = index;
    if (isMultiPlanar())
    {
        buffer.m.planes = planes;
        buffer.length = numPlanes;
    }
    checked(fd, VIDIOC_QBUF, &buffer, "VIDIOC_QBUF");
}


PixelFormat V4L2_Camera::get_format() const 
{
    return pixelFormat;
}


std::optional<CameraFrame> V4L2_Camera::readFrame(int timeoutMs)
{
    // 1. 等待摄像头数据
    pollfd event{};
    event.fd = fd;
    event.events = POLLIN;

    const int ready = poll(&event, 1, timeoutMs);

    if (ready == 0 || (ready < 0 && errno == EINTR))
    {
        return std::nullopt;
    }

    if (ready < 0)
    {
        throw std::system_error(
            errno, std::generic_category(), "poll camera");
    }

    if (event.revents & (POLLERR | POLLHUP | POLLNVAL))
    {
        throw std::runtime_error(
            "V4L2 device disconnected or stream failed");
    }

    if (!(event.revents & POLLIN))
    {
        return std::nullopt;
    }

    // 2. 初始化 V4L2 缓冲区
    v4l2_plane planes[VIDEO_MAX_PLANES]{};
    v4l2_buffer buffer{};

    buffer.type = captureType;
    buffer.memory = memoryType;

    // 兼容多平面采集接口
    if (isMultiPlanar())
    {
        buffer.m.planes = planes;
        buffer.length = numPlanes;
    }

    // 3. 从驱动中取出已经采集完成的缓冲区
    if (control(fd, VIDIOC_DQBUF, &buffer) < 0)
    {
        if (errno == EAGAIN)
        {
            return std::nullopt;
        }

        throw std::system_error(
            errno, std::generic_category(), "VIDIOC_DQBUF");
    }

    // 4. 获取对应的 MMAP 缓冲区
    const auto &mapping = mapBuffers.at(buffer.index);

    // 统一单平面和多平面的数据获取方式
    const size_t bytesUsed = isMultiPlanar()
        ? planes[0].bytesused
        : buffer.bytesused;

    const size_t dataOffset = isMultiPlanar()
        ? planes[0].data_offset
        : 0;

    // 5. 基础数据校验
    if ((buffer.flags & V4L2_BUF_FLAG_ERROR) ||
        bytesUsed > mapping.length ||
        dataOffset >= bytesUsed)
    {
        enqueue(buffer.index);

        std::cerr << "Dropped invalid camera frame "
                  << buffer.sequence << '\n';

        return std::nullopt;
    }

    // 实际有效数据长度
    const size_t payloadSize = bytesUsed - dataOffset;

    // 实际有效数据起始地址
    const auto *src =
        static_cast<const uint8_t*>(mapping.address)
        + dataOffset;

    // 6. 根据像素格式计算数据大小
    size_t frameSize = 0;
    size_t requiredSize = 0;

    switch (pixelFormat)
    {
        case PixelFormat::MJPG:
        {
            frameSize = payloadSize;
            requiredSize = payloadSize;
            break;
        }

        case PixelFormat::YUYV:
        {
            frameSize = rowBytes * rows;

            requiredSize =
                stride * (rows - 1) + rowBytes;

            break;
        }

        case PixelFormat::NV12:
        {
            frameSize = rowBytes * rows * 3 / 2;

            requiredSize =
                stride * rows +
                stride * (rows / 2 - 1) +
                rowBytes;

            break;
        }

        default:
        {
            enqueue(buffer.index);

            throw std::runtime_error(
                "Unsupported camera pixel format");
        }
    }

    // 7. 检查图像数据是否完整
    if (payloadSize < requiredSize)
    {
        enqueue(buffer.index);

        std::cerr << "Incomplete camera frame "
                  << buffer.sequence << '\n';

        return std::nullopt;
    }

    // 8. 创建独立的用户态图像缓冲区
    CameraFrame frame{
        nullptr,
        frameSize,
        buffer.sequence
    };

    try
    {
        frame.data.reset(new uint8_t[frameSize]);

        auto *dst = frame.data.get();

        // 9. 根据像素格式复制数据
        switch (pixelFormat)
        {
            case PixelFormat::MJPG:
            {
                memcpy(dst, src, frameSize);
                break;
            }

            case PixelFormat::YUYV:
            {
                if (stride == rowBytes)
                {
                    memcpy(dst, src, frameSize);
                }
                else
                {
                    for (size_t y = 0; y < rows; ++y)
                    {
                        memcpy(
                            dst + y * rowBytes,
                            src + y * stride,
                            rowBytes
                        );
                    }
                }

                break;
            }

            case PixelFormat::NV12:
            {
                if (stride == rowBytes)
                {
                    memcpy(dst, src, frameSize);
                }
                else
                {
                    // 复制 Y 分量
                    for (size_t y = 0; y < rows; ++y)
                    {
                        memcpy(
                            dst + y * rowBytes,
                            src + y * stride,
                            rowBytes
                        );
                    }

                    // 获取 UV 分量起始地址
                    const auto *srcUV =
                        src + stride * rows;

                    auto *dstUV =
                        dst + rowBytes * rows;

                    // 复制 UV 分量
                    for (size_t y = 0; y < rows / 2; ++y)
                    {
                        memcpy(
                            dstUV + y * rowBytes,
                            srcUV + y * stride,
                            rowBytes
                        );
                    }
                }

                break;
            }

            default:
                throw std::runtime_error(
                    "Unsupported pixel format");
        }
    }
    catch (...)
    {
        enqueue(buffer.index);
        throw;
    }

    // 10. 将内核缓冲区重新交给驱动
    enqueue(buffer.index);

    // 11. 返回独立的图像帧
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



