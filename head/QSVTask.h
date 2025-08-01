/*************************************
 * QSVTask.h
 * 命令原型：ffmpeg -hwaccel qsv -hwaccel_output_format qsv -c:v vp9_qsv -i ./4K1.mkv -vf 'vpp_qsv=format=vuyx' -c:v hevc_qsv out.mp4
 * 命令分析：这个FFmpeg命令是使用Intel QSV硬件加速进行视频转码
 * 使用场景：1. 将VP9编码的4K视频转码为HEVC编码
 *          2. 利用Intel核显实现硬件加速转码（降低CPU负载）
 *          3. 转换视频像素格式以适应下游处理需求
 * 注意事项：vuyx格式通常用于Intel硬件处理流水线，若需其他输出格式可改为format=nv12等标准格式。此命令会保留原始分辨率/帧率但重新编码所有帧
 * 功能描述：使用QSV硬件解码+QSV有的硬件过滤器vpp_qsv
 * 创建时间：2025.06.16
 *************************************/
#pragma once

#include <thread>

class AVFrame;
class AVCodec;
class AVPacket;
class AVBufferRef;
class AVCodecContext;
class AVFormatContext;
class AVFilterContext;
class AVFilterGraph;
class AVHWFramesContext;

class QSVTask
{
public:
    QSVTask();
    ~QSVTask();
    void start();
    void stop();
    void setFramerate(int fr);

private:
    bool initial();
    int hwdevConfig();
    int decoderConfig();
    int filterConfig(AVHWFramesContext *);
    void task();

private:
    bool _bRunning;
    std::thread _worker;
    AVBufferRef *hw_device_ctx;

    AVCodecContext *_decCtx;
    AVFormatContext *_inputCtx;
    AVFilterContext *_buffersrcCtx;
    AVFilterContext *_buffersinkCtx;
    int _iFramerate = 60;

    int _iIndex;

protected:
};