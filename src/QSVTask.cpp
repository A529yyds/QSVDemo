#include "QSVTask.h"

extern "C"
{
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavfilter/buffersrc.h>
#include <libavfilter/buffersink.h>
#include <libavutil/hwcontext_qsv.h>
#include <libavutil/imgutils.h>
#include <libavutil/pixdesc.h>
#include <libavutil/opt.h>
}

#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>

#include <mutex>
#include <iostream>
#define INPUTFILE "/root/lincy/QSVDemo/mediaFiles/4K1.mkv"

QSVTask::QSVTask()
{
    _bRunning = false;
}

QSVTask::~QSVTask()
{
    // 释放资源
    avformat_close_input(&_inputCtx);
    avcodec_free_context(&_decCtx);
}

void QSVTask::start()
{
    _bRunning = initial();
    _worker = std::thread(&QSVTask::task, this);
}

void QSVTask::stop()
{
    std::mutex mutex_;
    std::lock_guard<std::mutex> lock(mutex_);
    {
        _bRunning = false;
    }
    // 无法结束循环原因（无以下代码）
    if (_worker.joinable())
    {
        _worker.join();
    }
}

void QSVTask::setFramerate(int fr)
{
    _iFramerate = fr;
}

bool QSVTask::initial()
{
    bool ret = true;
    // 初始化硬件设备
    // 对应命令行：-hwaccel qsv -hwaccel_output_format qsv
    int result = hwdevConfig();
    // 打开输入文件
    result = avformat_open_input(&_inputCtx, INPUTFILE, NULL, NULL);
    result = avformat_find_stream_info(_inputCtx, NULL);
    result = av_find_best_stream(_inputCtx, AVMEDIA_TYPE_VIDEO, -1, -1, NULL, 0);
    // 配置解码器
    // 输入视频处理：-c:v vp9_qsv -i./ 4K1.mkv
    result = decoderConfig();
    // 创建滤镜链（像素格式转换）
    // 创建滤镜链：-vf 'vpp_qsv=format=vuyx'
    // result = filterConfig();
    if (result < 0)
        ret = false;
    return ret;
}

int QSVTask::hwdevConfig()
{
    if (av_hwdevice_ctx_create(&hw_device_ctx, AV_HWDEVICE_TYPE_QSV, "auto", NULL, 0) != 0)
        return -1;

    return 0;
}
static AVPixelFormat get_format(AVCodecContext *avctx, const enum AVPixelFormat *pix_fmts)
{
    while (*pix_fmts != AV_PIX_FMT_NONE)
    {
        if (*pix_fmts == AV_PIX_FMT_QSV)
        {
            fprintf(stderr, "AV_PIX_FMT_QSV success\n");
            return AV_PIX_FMT_QSV;
        }

        pix_fmts++;
    }

    fprintf(stderr, "The QSV pixel format not offered in get_format()\n");

    return AV_PIX_FMT_NONE;
}
int QSVTask::decoderConfig()
{
    // 配置QSV解码器（VP9_QSV）
    AVStream *video_stream = NULL;
    for (int i = 0; i < _inputCtx->nb_streams; i++)
    {
        if (_inputCtx->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_VIDEO)
        {
            _iIndex = i;
            break;
        }
    }
    video_stream = _inputCtx->streams[_iIndex];
    const AVCodec *decoder = avcodec_find_decoder_by_name("vp9_qsv"); // avcodec_find_decoder(video_stream->codecpar->codec_id);
    _decCtx = avcodec_alloc_context3(decoder);
    avcodec_parameters_to_context(_decCtx, video_stream->codecpar);
    _decCtx->framerate = av_guess_frame_rate(_inputCtx, video_stream, NULL);
    _decCtx->hw_device_ctx = av_buffer_ref(hw_device_ctx);
    _decCtx->get_format = get_format;
    _decCtx->time_base = video_stream->time_base;
    _decCtx->pkt_timebase = video_stream->time_base;

    int ret = avcodec_open2(_decCtx, decoder, NULL);
    return ret;
}

int QSVTask::filterConfig(AVHWFramesContext *hw_frames_ctx)
{
    // 初始化滤镜图
    AVFilterGraph *filter_graph = avfilter_graph_alloc();
    /* 功能描述：初始化buffer滤镜
       注意事项：
                1. 需要对video_size、pix_fmt以及time_base进行初始化赋值[赋值，后续可以改]，否则avfilter_graph_create_filter报错：
                    (1) [in @ 0x7fffe81a7640] Invalid size 0x0
                    (2) [in @ 0x7fffe81a7640] Unspecified pixel format
                    (3) [in @ 0x7fffe81a7640] Invalid time base 0/1
                2. 因为解码器用的是qsv硬件解码，故此处输入源图像格式应为QSV格式
                3. 不能直接在args里配置pix_fmt=AV_PIX_FMT_QSV，否则avfilter_graph_config会报硬件帧上下文找不到此格式：
                    [in @ 0x7fffe01a7640] Setting BufferSourceContext.pix_fmt to a HW format requires hw_frames_ctx to be non-NULL!
                    [in @ 0x7fffe01a7640] Query format failed for 'in': Invalid argument
                3. colorspace、range需要对应输入流的配置，不配会出现警告
                    [in @ 0x7fffe81a7640] Changing video frame properties on the fly is not supported by all filters.
                    [in @ 0x7fffe81a7640] filter context - w: 3840 h: 2160 fmt: 114 csp: unknown range: unknown, incoming frame - w: 3840 h: 2160 fmt: 114 csp: bt2020nc range: tv pts_time: 0
                4. avfilter_graph_create_filter创建完buffer后，需对AVBufferSrcParameters配置后，使用av_buffersrc_parameters_set对其参数进行修改，即可成功修改buffer的pix_fmt为QSV
                5. 如果对应buffer过滤器的pix_fmt不设置为qsv，会导致后续vpp_qsv滤镜配置无效
                6. 传入硬件上下文需要在解码器解码第一帧将硬件上下文传入此函数进行硬件上下文绑定，否则硬件帧上下文无法初始化【后续task函数注释会解释】
     */
    char args[1024];
    snprintf(args, sizeof(args),
             "video_size=%dx%d:pix_fmt=%d:time_base=%d/%d",
             _decCtx->width, _decCtx->height, AV_PIX_FMT_QSV,
             _decCtx->time_base.num, _decCtx->time_base.den);
    std::cout << args << std::endl;
    int result = avfilter_graph_create_filter(&_buffersrcCtx,
                                              avfilter_get_by_name("buffer"), "in", args, NULL, filter_graph);
    // _buffersrcCtx->hw_device_ctx = av_buffer_ref(_decCtx->hw_device_ctx);
    AVBufferSrcParameters *params = av_buffersrc_parameters_alloc();
    params->hw_frames_ctx = av_buffer_ref(_decCtx->hw_frames_ctx);
    params->format = AV_PIX_FMT_QSV;
    params->width = _decCtx->width;
    params->height = _decCtx->height;
    params->frame_rate = (AVRational){_decCtx->time_base.den, 1};
    params->time_base = (AVRational){1, _decCtx->time_base.den};
    av_buffersrc_parameters_set(_buffersrcCtx, params);
    av_freep(&params);

    AVFilterContext *vppCtx;
    // AVBufferRef *vpp_hw = av_buffer_ref(_decCtx->hw_device_ctx);
    snprintf(args, sizeof(args), "async_depth=0:framerate=%d:format=vuyx", _iFramerate);
    result = avfilter_graph_create_filter(&vppCtx,
                                          avfilter_get_by_name("vpp_qsv"), "vpp_qsv", args, NULL, filter_graph);
    vppCtx->hw_device_ctx = av_buffer_ref(_decCtx->hw_device_ctx);
    // av_opt_set_bin(vppCtx, "hw_device_ctx",
    //                (uint8_t *)&_decCtx->hw_device_ctx,
    //                sizeof(_decCtx->hw_device_ctx),
    //                AV_OPT_SEARCH_CHILDREN);
    result = avfilter_graph_create_filter(&_buffersinkCtx,
                                          avfilter_get_by_name("buffersink"), "out", NULL, NULL, filter_graph);
    // 连接滤镜链
    result = avfilter_link(_buffersrcCtx, 0, vppCtx, 0);
    result = avfilter_link(vppCtx, 0, _buffersinkCtx, 0); // 检查滤镜间格式支持

    // 初始化图
    result = avfilter_graph_config(filter_graph, nullptr);

    /*
    功能描述：打印滤镜图当前滤镜连接状态
    输出结果：
        +----------+
        |    in    |default--[3840x2160 0:1 qsv]--vpp_qsv:default
        | (buffer) |
        +----------+
                                                +-----------+
        in:default--[3840x2160 0:1 qsv]--default|  vpp_qsv  |default--[3840x2160 0:1 qsv]--out:default
                                                | (vpp_qsv) |
                                                +-----------+
                                                     +--------------+
        vpp_qsv:default--[3840x2160 0:1 qsv]--default|     out      |
                                                     | (buffersink) |
                                                     +--------------+
    解释说明：因为QSV传入滤镜做处理，即使过滤器内部过滤成功，输出滤镜得到的也是qsv，后续将qsv转码成对应的vuyx即可
    */
    char *graph_dump = avfilter_graph_dump(filter_graph, NULL);
    if (graph_dump)
    {
        std::cout << graph_dump << std::endl;
        av_free(graph_dump);
    }

    return result;
}

void QSVTask::task()
{
    // 转码主循环（需补充完整帧处理逻辑）
    AVPacket *pkt = av_packet_alloc();
    AVFrame *frame = av_frame_alloc();
    AVFrame *outFrame = av_frame_alloc();
    AVFrame *sw_frame = av_frame_alloc();
    // 分配P010LE帧内存
    av_frame_get_buffer(sw_frame, 32);
    // VUYX数据长度
    int frame_size = _decCtx->width * _decCtx->height * 4;

    FILE *pipe_out = popen("ffplay -f rawvideo -pixel_format vuyx -video_size 3840x2160 -framerate 60 -", "w");
    bool bConfig = true;
    int beforePts = 0;
    while (_bRunning && av_read_frame(_inputCtx, pkt) >= 0)
    {
        // 解码->滤镜处理->编码流程/ 解码VP9帧
        if (pkt->stream_index == _iIndex && avcodec_send_packet(_decCtx, pkt) >= 0)
        {
            while (avcodec_receive_frame(_decCtx, frame) >= 0)
            {
                // 硬件解码器解码得到的视频帧，格式为QSV，解码后第一帧即可自动生成硬件帧上下文hw_frames_ctx
                if (bConfig)
                {
                    AVHWFramesContext *hw_frames_ctx = (AVHWFramesContext *)frame->hw_frames_ctx->data;
                    bConfig = false;
                    filterConfig(hw_frames_ctx);
                }
                std::cout << "【in】frame is " << frame->format << std::endl;
                // 将qsv视频帧发送到滤镜图里处理
                av_buffersrc_add_frame(_buffersrcCtx, frame);
                av_frame_unref(frame);
                while (av_buffersink_get_frame(_buffersinkCtx, outFrame) >= 0)
                {
                    // 过滤后接收到的：从QSV显存转换到系统内存VUYX
                    sw_frame->format = AV_PIX_FMT_VUYX;
                    av_hwframe_transfer_data(sw_frame, outFrame, 0);
                    // // 在写入管道前显式设置帧属性
                    sw_frame->colorspace = AVCOL_SPC_BT2020_NCL; // BT.2020非恒定亮度
                    sw_frame->color_range = AVCOL_RANGE_MPEG;    // TV范围
                    sw_frame->time_base = outFrame->time_base;
                    sw_frame->pts = outFrame->pts;
                    sw_frame->pkt_dts = outFrame->pkt_dts;
                    fwrite(sw_frame->data[0], 1, frame_size, pipe_out);
                    std::string outRetPrint = " is AV_PIX_FMT_QSV";
                    if (outFrame->format != AV_PIX_FMT_QSV)
                        outRetPrint = " not is AV_PIX_FMT_QSV, this is " + outFrame->format;
                    std::cout << "【out】filter frame pts offset is " << outFrame->pkt_dts - beforePts << " pts is " << outFrame->pkt_dts << std::endl;
                    beforePts = outFrame->pkt_dts;
                    av_frame_unref(outFrame);
                }
            }
        }
        av_packet_unref(pkt);
    }
    av_frame_unref(sw_frame);
    av_frame_free(&frame);
    pclose(pipe_out);
}
