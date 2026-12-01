#include "video/albumvideoitem.h"

#include "video/audiothread.h"
#include "video/videothread.h"

extern "C" {
#include <libswscale/swscale.h>
#include <libavutil/pixfmt.h>
}

#include <QImage>
#include <QQuickWindow>
#include <QSGSimpleTextureNode>
#include <QSGTexture>
#include <QFile>
#include <QDateTime>

namespace album {

namespace {

// 调试用：设置 ALBUM_TRACE=1 时把播放路径的关键节点写进 logs/play-trace.txt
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
                    << QStringLiteral(" ") << msg << "\n";
}

// libswscale 的 SIMD 写像素会成块写入，可能越过最后一行末尾十几个字节。
// QImage 自己分配的内存是紧凑的（宽*3 刚好等于 stride），越界写就会踩坏堆，
// 表现为"某个分辨率小视频一播就闪退，异常码 c0000374"。所以这里自己分配
// 一块尾部多留 64 字节的缓冲，让 QImage 只是它的视图。
QImage makePaddedRgbImage(int width, int height, QByteArray &keep)
{
    const qsizetype stride = qsizetype(width) * 3;
    keep.resize(stride * height + 64);
    return QImage(reinterpret_cast<uchar *>(keep.data()), width, height, int(stride),
                  QImage::Format_RGB888);
}

bool scaleYuvToRgb(const YuvFrame &frame, SwsContext *sws, QImage &image){
    if (!sws || frame.width <= 0 || frame.height <= 0 || image.isNull())
        return false;

    // 源码是 TV(limited) 范围，目标按显示器的全范围输出，避免发灰
    sws_setColorspaceDetails(sws,
                             sws_getCoefficients(SWS_CS_DEFAULT), 0,
                             sws_getCoefficients(SWS_CS_DEFAULT), 1,
                             0, 1 << 16, 1 << 16);

    uint8_t *srcData[3] = {
        const_cast<uint8_t *>(reinterpret_cast<const uint8_t *>(frame.y.constData())),
        const_cast<uint8_t *>(reinterpret_cast<const uint8_t *>(frame.u.constData())),
        const_cast<uint8_t *>(reinterpret_cast<const uint8_t *>(frame.v.constData()))
    };
    const int srcStride[3] = {
        frame.width,
        (frame.width + 1) / 2,
        (frame.width + 1) / 2
    };
    uint8_t *dstData[1] = { reinterpret_cast<uint8_t *>(image.bits()) };
    const int dstStride[1] = { int(image.bytesPerLine()) };

    return sws_scale(sws, srcData, srcStride, 0, frame.height, dstData, dstStride) == frame.height;
}

} // namespace

AlbumVideoItem::AlbumVideoItem(QQuickItem *parent)
    : QQuickItem(parent)
{
    setFlag(ItemHasContents, true);
}

AlbumVideoItem::~AlbumVideoItem()
{
    teardownThreads();
    if (m_sws) {
        sws_freeContext(m_sws);
        m_sws = nullptr;
    }
}

void AlbumVideoItem::setSource(const QUrl &url)
{
    if (url == m_source)
        return;

    teardownThreads();
    m_source = url;
    m_errorText.clear();
    m_positionMs = 0;
    m_durationMs = 0;
    m_videoWidth = 0;
    m_videoHeight = 0;
    m_lastSeq = -1;
    m_frameMs = 40;
    m_lastPreviewMs = -1;
    m_frameStepping = false;
    m_buffer.reset();
    m_clock.reset();
    emit sourceChanged();
    emit positionMsChanged();
    emit durationMsChanged();
    emit videoSizeChanged();
    emit errorTextChanged();
    emit frameSteppingChanged();

    if (url.isEmpty())
        return;

    // 线程延迟到 play() 时才启动：setSource 只负责换源、清状态
}

void AlbumVideoItem::startThreads(const QString &path)
{
    m_video = new VideoThread(&m_clock, &m_buffer, this);
    m_audio = new AudioThread(&m_clock, this);

    connect(m_video, &VideoThread::frameReady, this, [this]() { update(); });
    connect(m_video, &VideoThread::videoError, this, [this](const QString &msg) {
        m_frameStepping = false;
        emit frameSteppingChanged();
        setError(msg);
    });
    connect(m_video, &VideoThread::durationKnown, this, [this](qint64 ms) {
        m_durationMs = int(ms);
        emit durationMsChanged();
    });
    connect(m_video, &VideoThread::frameDurationKnown, this, [this](int ms) {
        m_frameMs = qMax(1, ms);
    });
    connect(m_video, &VideoThread::frameSizeKnown, this, [this](int w, int h) {
        if (w == m_videoWidth && h == m_videoHeight)
            return;
        m_videoWidth = w;
        m_videoHeight = h;
        if (w > 0 && h > 0)
            m_aspect = double(w) / double(h);
        emit videoSizeChanged();
        update();
    });
    connect(m_video, &VideoThread::frameStepFinished, this, [this](bool) {
        m_frameStepping = false;
        emit frameSteppingChanged();
    });
    connect(m_video, &VideoThread::seekLatency, this, [this](int ms) {
        m_seekLatencyMs = ms;
    });
    connect(m_video, &VideoThread::positionChanged, this, [this](qint64 ms) {
        const int value = int(ms);
        if (value == m_positionMs)
            return;
        m_positionMs = value;
        emit positionMsChanged();
    });
    connect(m_video, &VideoThread::playbackEnded, this, [this]() {
        m_endedAtEof = true;
        m_playing = false;
        m_frameStepping = false;
        emit frameSteppingChanged();
        if (m_durationMs > 0) {
            m_positionMs = m_durationMs;
            emit positionMsChanged();
        }
        emit playingChanged();
    });
    connect(m_audio, &AudioThread::audioError, this, [this](const QString &msg) {
        // 没声卡/无声轨不该拦住画面，只作为提示
        if (m_errorText.isEmpty())
            setError(msg);
    });

    m_video->openFile(path);
    m_audio->openFile(path);
    m_video->start();
    m_audio->start();
}

void AlbumVideoItem::teardownThreads()
{
    if (m_video) {
        m_video->stop();
        m_video->wait();
        delete m_video;
        m_video = nullptr;
    }
    if (m_audio) {
        m_audio->stop();
        m_audio->wait();
        delete m_audio;
        m_audio = nullptr;
    }
    m_playing = false;
}

void AlbumVideoItem::setError(const QString &text)
{
    if (m_errorText == text)
        return;
    m_errorText = text;
    emit errorTextChanged();
}

void AlbumVideoItem::setPlaying(bool playing)
{
    if (playing == m_playing)
        return;
    if (playing) {
        play();
    } else {
        pause();
    }
}

void AlbumVideoItem::play()
{
    if (m_source.isEmpty())
        return;
    if (m_frameStepping) {
        m_frameStepping = false;
        emit frameSteppingChanged();
    }

    // 播到结尾再点播放：从头开始，不然停在末尾什么也看不到
    if (m_endedAtEof) {
        m_endedAtEof = false;
        if (m_durationMs > 0 && m_positionMs >= m_durationMs - 100)
            seekTo(0);
    }

    // 线程已经结束（没开过、或上次解码出错退出）→ 重建；否则只是从暂停里恢复
    if (!m_video || m_video->isFinished()) {
        teardownThreads();
        startThreads(m_source.isLocalFile() ? m_source.toLocalFile() : m_source.toString());
    } else {
        m_video->resume();
    }
    if (m_audio && m_audio->isRunning())
        m_audio->resume();

    m_playing = true;
    emit playingChanged();
}

void AlbumVideoItem::pause()
{
    m_endedAtEof = false;               // 手动暂停，别把下次 seek 当成"续播"
    if (m_video)
        m_video->pause();
    if (m_audio)
        m_audio->pause();
    m_playing = false;
    emit playingChanged();
}

void AlbumVideoItem::toggle()
{
    setPlaying(!m_playing);
}

void AlbumVideoItem::stop()
{
    teardownThreads();
    m_positionMs = 0;
    m_lastPreviewMs = -1;
    m_frameStepping = false;
    m_buffer.reset();
    m_lastSeq = -1;
    emit playingChanged();
    emit positionMsChanged();
    emit frameSteppingChanged();
    update();
}

void AlbumVideoItem::seekTo(int ms)
{
    if (m_frameStepping) {
        m_frameStepping = false;
        emit frameSteppingChanged();
    }
    if (ms < 0)
        ms = 0;
    if (m_durationMs > 0 && ms > m_durationMs)
        ms = m_durationMs;
    m_lastPreviewMs = -1;
    if (m_video) {
        // 暂停时普通 seek 不会放行解码线程，画面会停在旧帧；
        // 用单帧定位让目标位置立刻上屏，播放中仍走原来的 seek。
        if (m_playing)
            m_video->requestSeek(ms);
        else
            m_video->requestFrameStep(ms);
    }
    if (m_audio)
        m_audio->requestSeek(ms);
    m_positionMs = ms;
    emit positionMsChanged();

    // 播到结尾后拖回任意位置：解码线程一直驻留着等 seek，这里直接恢复播放
    if (m_endedAtEof) {
        m_endedAtEof = false;
        if (m_video && !m_video->isFinished()) {
            m_video->resume();
            if (m_audio && m_audio->isRunning())
                m_audio->resume();
            m_playing = true;
            emit playingChanged();
        }
    }
}

void AlbumVideoItem::previewSeek(int ms)
{
    if (!m_video || m_video->isFinished() || m_playing)
        return;
    if (ms < 0)
        ms = 0;
    if (m_durationMs > 0 && ms > m_durationMs)
        ms = m_durationMs;
    // 拖动时同一位置会被高频重复请求，跳过没变化的目标，避免无谓的关键帧回退解码
    if (ms == m_lastPreviewMs)
        return;
    m_lastPreviewMs = ms;

    m_positionMs = ms;
    emit positionMsChanged();
    m_video->requestFrameStep(ms);
}

void AlbumVideoItem::stepFrame(int direction)
{
    if (!m_video || m_video->isFinished() || m_frameStepping || direction == 0)
        return;

    pause();
    const int current = m_positionMs;
    if ((direction < 0 && current <= 0)
        || (direction > 0 && m_durationMs > 0 && current >= m_durationMs - m_frameMs))
        return;

    int target = current + (direction > 0 ? m_frameMs : -m_frameMs);
    target = qMax(0, target);
    if (m_durationMs > 0)
        target = qMin(target, m_durationMs);

    m_frameStepping = true;
    emit frameSteppingChanged();
    m_video->requestFrameStep(target);
}

QImage AlbumVideoItem::captureImage()
{
    // 独立转换上下文：updatePaintNode 在渲染线程使用 m_sws，截图在 GUI 线程调用，
    // 两者不能共享上下文或 RGB 缓冲。
    YuvFrame frame;
    int seq = -1;
    m_buffer.snapshot(frame, seq);
    if (frame.width <= 0 || frame.height <= 0)
        return QImage();

    SwsContext *sws = sws_getContext(frame.width, frame.height, AV_PIX_FMT_YUV420P,
                                     frame.width, frame.height, AV_PIX_FMT_RGB24,
                                     SWS_BILINEAR, nullptr, nullptr, nullptr);
    QByteArray keep;
    QImage image = makePaddedRgbImage(frame.width, frame.height, keep);
    const bool ok = scaleYuvToRgb(frame, sws, image);
    sws_freeContext(sws);
    // 外部缓冲由 keep 管理，返回给 QML 前必须拷成自持内存
    return ok ? image.copy() : QImage();
}

int AlbumVideoItem::clockMs() const
{
    return int(m_clock.clockUs.load() / 1000);
}

QString AlbumVideoItem::resolutionText() const
{
    if (m_videoWidth <= 0 || m_videoHeight <= 0)
        return QString();
    return QStringLiteral("%1 × %2").arg(m_videoWidth).arg(m_videoHeight);
}

void AlbumVideoItem::setVolume(qreal volume)
{
    const qreal clamped = qBound(qreal(0.0), volume, qreal(1.0));
    if (qFuzzyCompare(clamped + 1.0, m_volume + 1.0))
        return;
    m_volume = clamped;
    if (m_audio)
        m_audio->setVolume(clamped);
    emit volumeChanged();
}

QImage AlbumVideoItem::convertToImage(const YuvFrame &frame)
{
    if (frame.width <= 0 || frame.height <= 0)
        return QImage();

    if (!m_sws || m_swsW != frame.width || m_swsH != frame.height) {
        if (m_sws)
            sws_freeContext(m_sws);
        m_sws = sws_getContext(frame.width, frame.height, AV_PIX_FMT_YUV420P,
                               frame.width, frame.height, AV_PIX_FMT_RGB24,
                               SWS_BILINEAR, nullptr, nullptr, nullptr);
        m_swsW = frame.width;
        m_swsH = frame.height;
        m_image = makePaddedRgbImage(frame.width, frame.height, m_rgb);
        trace(QStringLiteral("sws rebuilt %1x%2 sws=%3 imageNull=%4 stride=%5")
                  .arg(frame.width).arg(frame.height)
                  .arg(m_sws != nullptr).arg(m_image.isNull())
                  .arg(m_image.bytesPerLine()));
    }
    if (!m_sws || m_image.isNull())
        return QImage();

    const bool ok = scaleYuvToRgb(frame, m_sws, m_image);
    trace(QStringLiteral("sws scaled ok=%1").arg(ok));
    return ok ? m_image : QImage();
}

QRectF AlbumVideoItem::fittedRect(double aspect) const
{
    const QRectF box = boundingRect();
    if (box.width() <= 0 || box.height() <= 0 || aspect <= 0)
        return box;

    const double boxAspect = box.width() / box.height();
    if (boxAspect > aspect) {
        const double w = box.height() * aspect;
        return QRectF(box.x() + (box.width() - w) / 2.0, box.y(), w, box.height());
    }
    const double h = box.width() / aspect;
    return QRectF(box.x(), box.y() + (box.height() - h) / 2.0, box.width(), h);
}

QSGNode *AlbumVideoItem::updatePaintNode(QSGNode *oldNode, UpdatePaintNodeData *)
{
    QSGSimpleTextureNode *node = static_cast<QSGSimpleTextureNode *>(oldNode);
    if (!node) {
        node = new QSGSimpleTextureNode();
        node->setOwnsTexture(true);
        node->setFiltering(QSGTexture::Linear);
    }

    YuvFrame frame;
    if (m_buffer.snapshot(frame, m_lastSeq)) {
        trace(QStringLiteral("paint frame %1x%2 y=%3 u=%4 v=%5")
                  .arg(frame.width).arg(frame.height)
                  .arg(frame.y.size()).arg(frame.u.size()).arg(frame.v.size()));
        const QImage image = convertToImage(frame);
        if (!image.isNull() && window()) {
            QSGTexture *texture = window()->createTextureFromImage(image);
            node->setTexture(texture);
            trace(QStringLiteral("paint texture ok"));
            if (frame.height > 0)
                m_aspect = double(frame.width) / double(frame.height);
        }
    }

    node->setRect(fittedRect(m_aspect));
    return node;
}

} // namespace album
