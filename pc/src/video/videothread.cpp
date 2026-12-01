#include "video/videothread.h"

// 关键：FFmpeg 头文件没有 extern "C" 保护，必须显式包裹
extern "C" {
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libswscale/swscale.h>
#include <libavutil/imgutils.h>
#include <libavutil/error.h>
}

#include <cmath>
#include <cstring>

#include <QElapsedTimer>
#include <QFile>
#include <QDateTime>

namespace album {

namespace {

QString avErr(int ret)
{
    char buf[AV_ERROR_MAX_STRING_SIZE] = {0};
    av_strerror(ret, buf, sizeof(buf));
    return QString::fromUtf8(buf);
}

// 调试用：ALBUM_TRACE=1 时把解码侧关键信息写进 logs/play-trace.txt
void trace(const QString &msg)
{
    if (!qEnvironmentVariableIsSet("ALBUM_TRACE"))
        return;
    const QString path = qEnvironmentVariable("LOCALAPPDATA")
                         + QStringLiteral("/AlbumVault/logs/play-trace.txt");
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text))
        return;
    QTextStream(&f) << QDateTime::currentDateTime().toString(QStringLiteral("HH:mm:ss.fff"))
                    << QStringLiteral(" [video] ") << msg << "\n";
}

// 音画同步阈值
constexpr double SYNC_EARLY_THRESHOLD = 0.010;   // 视频早 10ms 以上 → 等
constexpr double SYNC_LATE_THRESHOLD  = 0.030;   // 视频晚 30ms 以上 → 丢帧
constexpr double SYNC_MAX_WAIT_MS     = 100.0;   // 单帧最大等待，避免卡死感

// 把一帧平面紧凑拷贝进 QByteArray（去掉行距 padding，供上传纹理时直接用）
void copyPlane(QByteArray &dst, const uint8_t *src, int stride, int w, int h)
{
    dst.resize(w * h);
    if (stride == w) {
        memcpy(dst.data(), src, size_t(w) * h);
    } else {
        char *d = dst.data();
        for (int i = 0; i < h; ++i)
            memcpy(d + i * w, src + i * stride, size_t(w));
    }
}

} // namespace

VideoThread::VideoThread(SharedClock *clock, YuvFrameBuffer *yuv, QObject *parent)
    : QThread(parent), m_clock(clock), m_yuv(yuv)
{
}

VideoThread::~VideoThread()
{
    stop();
    wait();
}

void VideoThread::openFile(const QString &filePath)
{
    m_filePath = filePath;
}

void VideoThread::stop()
{
    m_stop.store(true);
    m_singleStep.store(false);
    m_pauseCond.wakeAll();
}

void VideoThread::pause()
{
    m_pause.store(true);
}

void VideoThread::resume()
{
    m_singleStep.store(false);
    m_pause.store(false);
    m_pauseCond.wakeAll();
}

void VideoThread::requestSeek(qint64 targetMs)
{
    if (targetMs < 0)
        targetMs = 0;
    m_singleStep.store(false);
    m_seekMs.store(targetMs);
    m_pauseCond.wakeAll();     // 暂停中 seek 也能立刻执行
}

void VideoThread::requestFrameStep(qint64 targetMs)
{
    if (targetMs < 0)
        targetMs = 0;
    m_pause.store(true);
    m_singleStep.store(true);
    m_seekMs.store(targetMs);
    m_pauseCond.wakeAll();
}

void VideoThread::run()
{
    m_stop.store(false);
    m_pause.store(false);
    m_singleStep.store(false);
    m_seekMs.store(-1);

    // ---------- 1. 打开容器、找视频流 ----------
    AVFormatContext *fmtCtx = nullptr;
    if (avformat_open_input(&fmtCtx, m_filePath.toUtf8().constData(), nullptr, nullptr) < 0) {
        emit videoError(QStringLiteral("打不开视频文件"));
        return;
    }
    if (avformat_find_stream_info(fmtCtx, nullptr) < 0) {
        avformat_close_input(&fmtCtx);
        emit videoError(QStringLiteral("读取视频流信息失败"));
        return;
    }

    // 总时长（微秒）→ 毫秒，供进度条使用
    if (fmtCtx->duration > 0)
        emit durationKnown(qint64(fmtCtx->duration / 1000));

    const int videoIdx = av_find_best_stream(fmtCtx, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    if (videoIdx < 0) {
        avformat_close_input(&fmtCtx);
        emit playbackEnded();              // 没有视频流（纯音频文件）
        return;
    }
    AVStream *vStream = fmtCtx->streams[videoIdx];

    // ---------- 2. 打开解码器 ----------
    const AVCodec *vCodec = avcodec_find_decoder(vStream->codecpar->codec_id);
    if (!vCodec) {
        avformat_close_input(&fmtCtx);
        emit videoError(QStringLiteral("不支持的视频编码: %1")
                            .arg(QString::fromUtf8(avcodec_get_name(vStream->codecpar->codec_id))));
        return;
    }
    AVCodecContext *vCtx = avcodec_alloc_context3(vCodec);
    if (!vCtx || avcodec_parameters_to_context(vCtx, vStream->codecpar) < 0 ||
        avcodec_open2(vCtx, vCodec, nullptr) < 0) {
        avcodec_free_context(&vCtx);
        avformat_close_input(&fmtCtx);
        emit videoError(QStringLiteral("打开视频解码器失败"));
        return;
    }

    const int srcW = vCtx->width;
    const int srcH = vCtx->height;
    const AVPixelFormat srcFmt = vCtx->pix_fmt;

    double fps = av_q2d(vStream->avg_frame_rate);
    if (!(fps > 0.0) || !std::isfinite(fps))
        fps = 25.0;
    if (fps > 120.0)
        fps = 120.0;
    const int delayMs = qMax(1, qRound(1000.0 / fps));
    emit frameDurationKnown(delayMs);
    emit frameSizeKnown(srcW, srcH);
    trace(QStringLiteral("open ok %1x%2 pixfmt=%3 fps=%4 decodeTo420=%5")
              .arg(srcW).arg(srcH)
              .arg(int(srcFmt)).arg(fps)
              .arg(srcFmt != AV_PIX_FMT_YUV420P));

    // ---------- 3. 像素格式兜底：优先直传 YUV420P，其他格式用 sws 转一次 ----------
    SwsContext *swsCtx = nullptr;
    AVFrame *convFrame = nullptr;
    uint8_t *convBuf = nullptr;
    if (srcFmt != AV_PIX_FMT_YUV420P) {
        swsCtx = sws_getContext(srcW, srcH, srcFmt,
                                srcW, srcH, AV_PIX_FMT_YUV420P,
                                SWS_BILINEAR, nullptr, nullptr, nullptr);
        const int bytes = av_image_get_buffer_size(AV_PIX_FMT_YUV420P, srcW, srcH, 1);
        convBuf = static_cast<uint8_t *>(av_malloc(bytes));
        convFrame = av_frame_alloc();
        av_image_fill_arrays(convFrame->data, convFrame->linesize, convBuf,
                             AV_PIX_FMT_YUV420P, srcW, srcH, 1);
        // 坑：fill_arrays 只填 data/linesize，不填 width/height；不补会让下游拷 0×0
        convFrame->width  = srcW;
        convFrame->height = srcH;
    }
    auto getYuv420p = [&](AVFrame *f) -> AVFrame * {
        if (!swsCtx)
            return f;                       // 解码器原生 YUV420P：零转换直传
        const int srcRange = (f->color_range == AVCOL_RANGE_JPEG) ? 1 : 0;
        sws_setColorspaceDetails(swsCtx,
                                 sws_getCoefficients(SWS_CS_DEFAULT), srcRange,
                                 sws_getCoefficients(SWS_CS_DEFAULT), 1 /* dst=full */,
                                 0, 1 << 16, 1 << 16);
        sws_scale(swsCtx, f->data, f->linesize, 0, srcH,
                  convFrame->data, convFrame->linesize);
        return convFrame;
    };

    // 交付一帧：紧凑拷贝 → 共享缓冲 → 通知渲染
    QElapsedTimer seekTimer;            // 只在 seek 后有效，用来量"到首帧"的耗时
    int reportedW = srcW;
    int reportedH = srcH;
    auto deliver = [&](AVFrame *f) {
        YuvFrame out;
        out.width  = f->width;
        out.height = f->height;
        // 少数流中途会换分辨率，界面上的尺寸标签要跟着变
        if (f->width != reportedW || f->height != reportedH) {
            reportedW = f->width;
            reportedH = f->height;
            emit frameSizeKnown(reportedW, reportedH);
        }
        trace(QStringLiteral("deliver src %1x%2 linesize=%3,%4,%5")
                  .arg(f->width).arg(f->height)
                  .arg(f->linesize[0]).arg(f->linesize[1]).arg(f->linesize[2]));
        copyPlane(out.y, f->data[0], f->linesize[0], f->width, f->height);
        copyPlane(out.u, f->data[1], f->linesize[1], (f->width + 1) / 2, (f->height + 1) / 2);
        copyPlane(out.v, f->data[2], f->linesize[2], (f->width + 1) / 2, (f->height + 1) / 2);
        m_yuv->write(std::move(out));
        if (m_singleStep.exchange(false)) {
            m_pause.store(true);
            emit frameStepFinished(true);
        }
        emit frameReady();
        // 首帧已交给渲染：解除音频侧的等待，并上报这次 seek 的真实耗时
        if (seekTimer.isValid()) {
            emit seekLatency(int(seekTimer.elapsed()));
            seekTimer.invalidate();
            m_clock->videoSeekPending.store(false);
        }
    };

    // ---------- 4. 主循环：解码 + 按音频时钟同步 ----------
    AVPacket *pkt = av_packet_alloc();
    AVFrame *vframe = av_frame_alloc();
    double lastPts = -1.0;
    qint64 seekTargetMs = -1;           // seek 后要丢掉的"关键帧到目标"之间的旧帧

    while (!m_stop.load()) {
        // 4.1 seek：插到循环顶部，任何时刻都能响应
        const qint64 targetMs = m_seekMs.exchange(-1);
        if (targetMs >= 0) {
            if (av_seek_frame(fmtCtx, -1, targetMs * 1000, AVSEEK_FLAG_BACKWARD) < 0)
                av_seek_frame(fmtCtx, videoIdx,
                              av_rescale_q(targetMs, AV_TIME_BASE_Q, vStream->time_base),
                              AVSEEK_FLAG_BACKWARD);
            avcodec_flush_buffers(vCtx);
            lastPts = -1.0;
            seekTargetMs = targetMs;
            if (!m_singleStep.load())
                m_yuv->reset();
            // 先告诉音频线程"画面还在定位"，别让声音抢跑
            m_clock->videoSeekPending.store(true);
            seekTimer.start();
            if (!m_singleStep.load())
                emit positionChanged(targetMs);
        }

        // 逐帧定位时即使处于暂停态，也放行到第一帧；交付后 deliver 会重新暂停。
        if (m_pause.load() && !m_singleStep.load()) {
            QMutexLocker l(&m_pauseMutex);
            while (!m_stop.load() && m_pause.load() && !m_singleStep.load())
                m_pauseCond.wait(&m_pauseMutex);
            if (m_stop.load())
                break;
            continue;                       // 醒来后回到顶部，先处理可能的新 seek
        }

        int ret = av_read_frame(fmtCtx, pkt);
        if (ret == AVERROR_EOF) {
            const bool steppingAtEof = m_singleStep.load();
            // 解封装到头：先把解码器缓冲里剩下的帧送完
            avcodec_send_packet(vCtx, nullptr);
            while (!m_stop.load() && (!m_pause.load() || m_singleStep.load())
                   && avcodec_receive_frame(vCtx, vframe) == 0) {
                double ptsSec = 0.0;
                if (vframe->best_effort_timestamp != AV_NOPTS_VALUE)
                    ptsSec = vframe->best_effort_timestamp * av_q2d(vStream->time_base);
                if (seekTargetMs >= 0) {
                    if (ptsSec * 1000.0 < double(seekTargetMs) - 20.0)
                        continue;
                    seekTargetMs = -1;
                }
                lastPts = qMax(lastPts, ptsSec);
                emit positionChanged(qint64(ptsSec * 1000));
                deliver(getYuv420p(vframe));
            }
            if (m_stop.load())
                break;
            if (steppingAtEof) {
                // 目标超过最后一帧时保持当前画面，不把它误报成正常播放结束。
                if (m_singleStep.exchange(false)) {
                    m_pause.store(true);
                    seekTimer.invalidate();
                    m_clock->videoSeekPending.store(false);
                    emit frameStepFinished(false);
                }
            } else {
                emit playbackEnded();
            }

            // 驻留等用户拖动，不要退出线程。
            // 之前这里直接 break，线程一结束 seek 请求就再也没人处理，
            // 表现就是"拖到末尾之后，拖回哪里都不动了"。
            while (!m_stop.load() && m_seekMs.load() < 0
                   && (!steppingAtEof || m_pause.load()))
                msleep(20);
            if (m_stop.load())
                break;
            continue;                       // 回到顶部，走 seek 分支重新读包
        }
        if (ret < 0) {
            emit videoError(QStringLiteral("读取视频数据出错: %1").arg(avErr(ret)));
            break;
        }
        if (pkt->stream_index != videoIdx) {
            av_packet_unref(pkt);
            continue;
        }
        avcodec_send_packet(vCtx, pkt);
        av_packet_unref(pkt);

        while (!m_stop.load() && (!m_pause.load() || m_singleStep.load())
               && avcodec_receive_frame(vCtx, vframe) == 0) {
            double ptsSec = 0.0;
            if (vframe->best_effort_timestamp != AV_NOPTS_VALUE)
                ptsSec = vframe->best_effort_timestamp * av_q2d(vStream->time_base);

            // 关键帧可能明显早于目标：目标之前的帧直接丢掉，别先闪一段旧画面再跳。
            // 阈值和音频侧保持一致（20ms），两边都从用户指定的时刻开始才有真正的对齐
            if (seekTargetMs >= 0) {
                if (ptsSec * 1000.0 < double(seekTargetMs) - 20.0)
                    continue;
                seekTargetMs = -1;
            }
            if (!m_singleStep.load()) {
                if (m_clock->audioActive.load()) {
                    const qint64 clockUs = m_clock->clockUs.load();
                    if (clockUs > 0 && ptsSec > lastPts) {
                        const double diff = ptsSec - clockUs / 1e6;
                        if (diff > SYNC_EARLY_THRESHOLD)
                            msleep(qMin(diff * 1000.0, SYNC_MAX_WAIT_MS));
                        else if (diff < -SYNC_LATE_THRESHOLD)
                            continue;           // 画面落后太多 → 丢帧
                    } else if (clockUs <= 0 && ptsSec > 0.5) {
                        msleep(delayMs);        // 音频缓冲期保底
                    }
                } else {
                    msleep(delayMs);            // 纯视频：按帧率控速
                }
            }

            lastPts = qMax(lastPts, ptsSec);
            emit positionChanged(qint64(ptsSec * 1000));
            deliver(getYuv420p(vframe));
        }
    }

    // ---------- 5. 清理 ----------
    av_frame_free(&vframe);
    av_packet_free(&pkt);
    av_free(convBuf);
    av_frame_free(&convFrame);
    sws_freeContext(swsCtx);
    avcodec_free_context(&vCtx);
    avformat_close_input(&fmtCtx);

    if (!m_stop.load())
        emit playbackEnded();
}

} // namespace album
