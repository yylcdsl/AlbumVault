#include "video/audiothread.h"

// 关键：FFmpeg 头文件没有 extern "C" 保护，必须显式包裹
extern "C" {
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libswresample/swresample.h>
#include <libavutil/channel_layout.h>
#include <libavutil/samplefmt.h>
#include <libavutil/mathematics.h>
#include <libavutil/error.h>
}

#include <QAudioSink>
#include <QAudioFormat>
#include <QIODevice>
#include <QElapsedTimer>

namespace album {

namespace {

constexpr int OUT_SAMPLE_RATE = 48000;              // 统一重采样到 48kHz
constexpr int OUT_CHANNELS    = 2;                  // 立体声
constexpr int OUT_BYTES_FRAME = OUT_CHANNELS * 2;   // S16 = 2 字节
constexpr double BYTES_PER_SEC = double(OUT_BYTES_FRAME) * OUT_SAMPLE_RATE;

QString avErr(int ret)
{
    char buf[AV_ERROR_MAX_STRING_SIZE] = {0};
    av_strerror(ret, buf, sizeof(buf));
    return QString::fromUtf8(buf);
}

} // namespace

AudioThread::AudioThread(SharedClock *clock, QObject *parent)
    : QThread(parent), m_clock(clock)
{
}

AudioThread::~AudioThread()
{
    stop();
    wait();
}

void AudioThread::openFile(const QString &filePath)
{
    m_filePath = filePath;
}

void AudioThread::stop()
{
    m_stop.store(true);
    m_pauseCond.wakeAll();
}

void AudioThread::pause()
{
    m_pause.store(true);
}

void AudioThread::resume()
{
    m_pause.store(false);
    m_pauseCond.wakeAll();
}

void AudioThread::requestSeek(qint64 targetMs)
{
    if (targetMs < 0)
        targetMs = 0;
    m_seekMs.store(targetMs);
    m_pauseCond.wakeAll();
}

void AudioThread::setVolume(qreal volume)
{
    m_volume.store(qBound(qreal(0.0), volume, qreal(1.0)));
}

void AudioThread::run()
{
    m_stop.store(false);
    m_pause.store(false);
    m_seekMs.store(-1);
    m_clock->audioActive.store(false);

    // ---------- 1. 打开容器、找音频流 ----------
    AVFormatContext *fmt = nullptr;
    if (avformat_open_input(&fmt, m_filePath.toUtf8().constData(), nullptr, nullptr) < 0) {
        emit audioError(QStringLiteral("音频打不开文件"));
        return;
    }
    if (avformat_find_stream_info(fmt, nullptr) < 0) {
        avformat_close_input(&fmt);
        emit audioError(QStringLiteral("读取音频流信息失败"));
        return;
    }
    const int ai = av_find_best_stream(fmt, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
    if (ai < 0) {
        avformat_close_input(&fmt);
        return;                              // 无音轨：静默退出，audioActive 保持 false
    }
    AVStream *st = fmt->streams[ai];

    // ---------- 2. 打开音频解码器 ----------
    const AVCodec *codec = avcodec_find_decoder(st->codecpar->codec_id);
    if (!codec) {
        avformat_close_input(&fmt);
        emit audioError(QStringLiteral("不支持的音频编码"));
        return;
    }
    AVCodecContext *ctx = avcodec_alloc_context3(codec);
    if (!ctx || avcodec_parameters_to_context(ctx, st->codecpar) < 0 ||
        avcodec_open2(ctx, codec, nullptr) < 0) {
        avcodec_free_context(&ctx);
        avformat_close_input(&fmt);
        emit audioError(QStringLiteral("打开音频解码器失败（%1）")
                            .arg(QString::fromUtf8(avcodec_get_name(st->codecpar->codec_id))));
        return;
    }

    // ---------- 3. 重采样：任意源 → 48k / 立体声 / S16 ----------
    auto buildSwr = [&]() -> SwrContext * {
        SwrContext *swr = nullptr;
        AVChannelLayout outLayout = AV_CHANNEL_LAYOUT_STEREO;
        if (swr_alloc_set_opts2(&swr, &outLayout, AV_SAMPLE_FMT_S16, OUT_SAMPLE_RATE,
                                &ctx->ch_layout, ctx->sample_fmt, ctx->sample_rate,
                                0, nullptr) < 0 || !swr || swr_init(swr) < 0) {
            swr_free(&swr);
            return nullptr;
        }
        return swr;
    };
    SwrContext *swr = buildSwr();
    if (!swr) {
        avcodec_free_context(&ctx);
        avformat_close_input(&fmt);
        emit audioError(QStringLiteral("音频重采样初始化失败"));
        return;
    }

    uint8_t **outData = nullptr;
    int outLine = 0;
    const int outCap = OUT_SAMPLE_RATE;      // 1 秒容量，循环复用
    av_samples_alloc_array_and_samples(&outData, &outLine, OUT_CHANNELS,
                                       outCap, AV_SAMPLE_FMT_S16, 1);
    AVFrame *af = av_frame_alloc();
    AVPacket *pkt = av_packet_alloc();

    // ---------- 4. 打开音频设备（QAudioSink） ----------
    QAudioFormat fmtOut;
    fmtOut.setSampleRate(OUT_SAMPLE_RATE);
    fmtOut.setChannelCount(OUT_CHANNELS);
    fmtOut.setSampleFormat(QAudioFormat::Int16);
    QAudioSink sink(fmtOut);
    // 约 200ms 缓冲，抗解码抖动造成的欠载
    sink.setBufferSize(int(OUT_SAMPLE_RATE * OUT_BYTES_FRAME / 5));
    QIODevice *dev = sink.start();
    if (sink.error() != QAudio::NoError) {
        av_frame_free(&af);
        av_packet_free(&pkt);
        if (outData) { av_freep(&outData[0]); av_free(outData); }
        swr_free(&swr);
        avcodec_free_context(&ctx);
        avformat_close_input(&fmt);
        emit audioError(QStringLiteral("打开音频输出设备失败，将静音播放"));
        return;
    }
    sink.setVolume(m_volume.load());
    m_clock->audioActive.store(true);

    // ---------- 5. 时钟与写队列 ----------
    // 时钟 = 段起点 + 本段实际写入量；写入位置不超前于系统流逝时间 → 真实速度
    qint64 baseUs = 0;
    qint64 written = 0;
    // seek 之后要丢掉的音频帧：FFmpeg 只能定位到关键帧，目标时间之前的采样必须跳过去，
    // 否则声音从关键帧起播、画面从目标起播，拖几次之后就是"声音领先画面"
    qint64 seekStartUs = -1;
    bool deviceDead = false;
    QElapsedTimer tick;
    tick.start();

    auto clockNowUs = [&]() { return baseUs + qint64(written / BYTES_PER_SEC * 1e6); };
    auto publish = [&]() { m_clock->clockUs.store(clockNowUs()); };

    // write 写满就返回部分长度（不是阻塞写），必须自己循环补齐，否则音频会残缺
    auto writeAll = [&](const char *data, int len) {
        int off = 0;
        while (off < len && !m_stop.load()) {
            if (!dev) {
                deviceDead = true;
                break;
            }
            const qint64 w = dev->write(data + off, len - off);
            if (w > 0) {
                off += int(w);
                continue;
            }
            // 设备被停住时 write 会一直返回 -1，在这里空转会让时钟永远不动，
            // 视频跟着音频时钟走就会变成慢放（就是"拖完进度条半速"的成因）
            if (sink.state() == QAudio::StoppedState || sink.error() != QAudio::NoError) {
                deviceDead = true;
                break;
            }
            msleep(5);                       // 缓冲满，等设备消费腾出空间
        }
        written += off;
        return off == len;
    };

    auto throttle = [&]() {
        const qint64 playedUs = clockNowUs();
        const qint64 expectedUs = baseUs + qint64(tick.nsecsElapsed() / 1000);
        const qint64 lag = playedUs - expectedUs;
        if (lag > 3000)
            msleep(qMin(qint64(lag / 1000), 100LL));
    };

    // ---------- 6. 主循环：读包 → 解码 → 重采样 → 写入 ----------
    bool eof = false;
    while (!m_stop.load()) {
        // 6.1 seek
        const qint64 targetMs = m_seekMs.exchange(-1);
        if (targetMs >= 0) {
            if (av_seek_frame(fmt, -1, targetMs * 1000, AVSEEK_FLAG_BACKWARD) < 0)
                av_seek_frame(fmt, ai,
                              av_rescale_q(targetMs, AV_TIME_BASE_Q, st->time_base),
                              AVSEEK_FLAG_BACKWARD);
            avcodec_flush_buffers(ctx);
            swr_free(&swr);
            swr = buildSwr();
            if (!swr) {
                emit audioError(QStringLiteral("seek 后重采样重建失败"));
                break;
            }

            // 关键：QAudioSink::reset() 之后设备转入 StoppedState，不再消费任何数据，
            // 继续 write 只会永远返回 -1（表现为"拖完进度就没有声音"）。
            // 这里改成 stop + 重新 start 重建输出设备，seek 之后声音才回得来。
            sink.stop();
            sink.setBufferSize(int(OUT_SAMPLE_RATE * OUT_BYTES_FRAME / 5));
            dev = sink.start();
            if (!dev || sink.error() != QAudio::NoError) {
                m_clock->audioActive.store(false);
                emit audioError(QStringLiteral("拖动进度后无法重启音频输出，改为静音播放"));
                break;
            }
            sink.setVolume(m_volume.load());
            m_clock->audioActive.store(true);

            written = 0;
            baseUs = targetMs * 1000;
            seekStartUs = baseUs;            // 目标之前的音频帧一律丢掉
            deviceDead = false;
            tick.restart();
            eof = false;
            publish();

            // 等视频线程把 seek 后的首帧解出来再开口（最多 1.5 秒）。
            // 不做这一步，声音会立刻从新位置播、画面还在解关键帧：
            // 单次拖动只是"声音抢跑一下"，连续拖几次就会累积成明显不同步。
            QElapsedTimer syncWait;
            syncWait.start();
            while (m_clock->videoSeekPending.load() && !m_stop.load() && syncWait.elapsed() < 1500)
                msleep(5);
        }

        // 6.2 暂停点
        if (m_pause.load()) {
            QMutexLocker l(&m_pauseMutex);
            while (!m_stop.load() && m_pause.load())
                m_pauseCond.wait(&m_pauseMutex);
            if (m_stop.load())
                break;
            // 恢复：把已播量并入段起点，重置本段计数与计时基准，时钟保持连续
            baseUs = clockNowUs();
            written = 0;
            tick.restart();
            publish();
            continue;
        }

        // 6.3 音量跟随（GUI 线程写原子变量，这里应用到设备）
        const qreal wantVolume = m_volume.load();
        if (!qFuzzyCompare(sink.volume() + 1.0, wantVolume + 1.0))
            sink.setVolume(wantVolume);

        int r = av_read_frame(fmt, pkt);
        if (r == AVERROR_EOF) {
            eof = true;
            avcodec_send_packet(ctx, nullptr);   // flush 解码器
        } else if (r < 0) {
            emit audioError(QStringLiteral("读取音频数据出错: %1").arg(avErr(r)));
            break;
        } else {
            if (pkt->stream_index == ai)
                avcodec_send_packet(ctx, pkt);
            av_packet_unref(pkt);
        }

        while (!m_stop.load() && !m_pause.load() && avcodec_receive_frame(ctx, af) == 0) {
            // seek 之后的收尾：整帧都落在目标时间之前就丢掉，
            // 让声音和画面都从用户指定的那个时刻开始（两端对齐才不会有累积偏差）
            if (seekStartUs >= 0) {
                if (af->best_effort_timestamp != AV_NOPTS_VALUE) {
                    const qint64 ptsUs = av_rescale_q(af->best_effort_timestamp,
                                                      st->time_base, AV_TIME_BASE_Q);
                    const qint64 frameUs = af->nb_samples * 1000000LL / qMax(1, ctx->sample_rate);
                    if (ptsUs + frameUs < seekStartUs - 20000)
                        continue;
                }
                seekStartUs = -1;
                written = 0;
                tick.restart();
                publish();
            }

            const int maxOut = av_rescale_rnd(swr_get_delay(swr, ctx->sample_rate) + af->nb_samples,
                                              OUT_SAMPLE_RATE, ctx->sample_rate, AV_ROUND_UP);
            if (maxOut <= outCap) {
                const int outNb = swr_convert(swr, outData, maxOut,
                                              const_cast<const uint8_t **>(af->data), af->nb_samples);
                if (outNb > 0) {
                    const int bytes = av_samples_get_buffer_size(nullptr, OUT_CHANNELS, outNb,
                                                                 AV_SAMPLE_FMT_S16, 1);
                    writeAll(reinterpret_cast<const char *>(outData[0]), bytes);
                    if (deviceDead)
                        break;
                    publish();
                    throttle();
                }
            }
        }
        if (deviceDead)
            break;

        if (eof) {
            // 声音已经播完：驻留等用户拖动进度条，不退出线程。
            // 原先是直接 break 退出，线程一死，之后任何 seek 都没有人处理，
            // 表现就是"拖到末尾后再拖到哪都没声音、也不动"。
            publish();
            while (!m_stop.load() && m_seekMs.load() < 0)
                msleep(20);
            if (m_stop.load())
                break;
            eof = false;
            continue;                       // 回到顶部走 seek 分支，重新读包
        }
    }

    // ---------- 7. 收尾：等设备缓冲里的声音播完，不掐尾 ----------
    if (!m_stop.load()) {
        const qint64 bufUs = qint64(double(sink.bufferSize()) / BYTES_PER_SEC * 1e6);
        msleep(qMin(bufUs / 1000 + 30, 500LL));
    }
    sink.stop();
    publish();

    // ---------- 8. 清理 ----------
    av_frame_free(&af);
    av_packet_free(&pkt);
    if (outData) { av_freep(&outData[0]); av_free(outData); }
    swr_free(&swr);
    avcodec_free_context(&ctx);
    avformat_close_input(&fmt);
}

} // namespace album
