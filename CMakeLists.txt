cmake_minimum_required(VERSION 3.16)
project(V1Recorder LANGUAGES CXX)

option(V1_BUILD_APP "Build the Rockchip application" ON)
option(V1_FFMPEG "Enable MP4 recording and network publishing" ON)
option(V1_RKNN "Enable RK3588 YOLOv8 inference" OFF)
option(BUILD_TESTING "Build hardware-independent tests" OFF)

set(ROOT "${CMAKE_CURRENT_LIST_DIR}")
set(MPP_INCLUDE "${ROOT}/third_party/mpp/inc" CACHE PATH "MPP headers")
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
find_package(Threads REQUIRED)

if(V1_BUILD_APP OR BUILD_TESTING)
    add_library(video_common STATIC
        "${ROOT}/common/AppConfig.cpp"
        "${ROOT}/recording/Osd.cpp"
        "${ROOT}/core/PipelineStats.cpp"
        "${ROOT}/core/FramePool.cpp"
        "${ROOT}/ai/InferencePool.cpp")
    target_include_directories(video_common PUBLIC "${ROOT}")
    target_link_libraries(video_common PUBLIC Threads::Threads)
endif()

if(BUILD_TESTING OR (V1_BUILD_APP AND V1_RKNN))
    add_library(detection STATIC "${ROOT}/ai/Yolo.cpp" "${ROOT}/ai/Overlay.cpp")
    target_link_libraries(detection PUBLIC video_common)
endif()

if(V1_BUILD_APP)
    add_executable(app
        "${ROOT}/main.cpp"
        "${ROOT}/ai/AiBranch.cpp"
        "${ROOT}/camera/Camera.cpp"
        "${ROOT}/pipeline/VideoPipeline.cpp"
        "${ROOT}/hardware/RgaProcessor.cpp"
        "${ROOT}/hardware/MppEncoder.cpp"
        "${ROOT}/recording/RecordingBranch.cpp"
        "${ROOT}/recording/VideoWriter.cpp")
    target_link_libraries(app PRIVATE video_common)
    include("${ROOT}/cmake/Rockchip.cmake")

    if(V1_FFMPEG)
        target_sources(app PRIVATE "${ROOT}/recording/Mp4Writer.cpp"
                                   "${ROOT}/recording/AudioTrack.cpp"
                                   "${ROOT}/recording/SegmentStorage.cpp"
                                   "${ROOT}/network/NetworkBranch.cpp"
                                   "${ROOT}/network/FFmpegStreamOutput.cpp")
        include("${ROOT}/cmake/FFmpeg.cmake")
    endif()
    if(V1_RKNN)
        target_sources(app PRIVATE "${ROOT}/ai/RknnModel.cpp")
        target_compile_definitions(app PRIVATE V1_RKNN)
        target_link_libraries(app PRIVATE detection)
        include("${ROOT}/cmake/RKNN.cmake")
    endif()

    set_target_properties(app PROPERTIES BUILD_WITH_INSTALL_RPATH TRUE
                                         INSTALL_RPATH "$ORIGIN/lib")
endif()

if(BUILD_TESTING)
    enable_testing()
    add_subdirectory("${ROOT}/tests" tests)
endif()

option(BUILD_BENCHMARKS "Build the standalone NV12 frame pool benchmark" OFF)
if(BUILD_BENCHMARKS)
    add_executable(frame_pool_bench "${ROOT}/benchmarks/FramePoolBench.cpp"
                                    "${ROOT}/core/FramePool.cpp")
    target_include_directories(frame_pool_bench PRIVATE "${ROOT}")
    target_link_libraries(frame_pool_bench PRIVATE Threads::Threads)
endif()
