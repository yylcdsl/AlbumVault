#include "mediaprobe.h"

#include "core/thumbnailservice.h"

#include <QDir>
#include <QFileInfo>
#include <QMediaMetaData>
#include <QMediaPlayer>
#include <QTimer>
#include <QUrl>
#include <QVideoFrame>
#include <QVideoSink>

namespace album {

MediaProbe::MediaProbe(QObject *parent)
    : QObject(parent)
{
    m_player = new QMediaPlayer(this);
    m_sink = new QVideoSink(this);
    m_player->setVideoSink(m_sink);

    m_timeout = new QTimer(this);
    m_timeout->setSingleShot(true);
    m_timeout->setInterval(4000);   // 单个文件最多等 4s，超时就只留元数据

    connect(m_sink, &QVideoSink::videoFrameChanged, this, &MediaProbe::onVideoFrame);
    connect(m_timeout, &QTimer::timeout, this, &MediaProbe::onTimeout);
    connect(m_player, &QMediaPlayer::mediaStatusChanged, this,
            [this](QMediaPlayer::MediaStatus st) { onMediaStatusChanged(static_cast<int>(st)); });
    connect(m_player, &QMediaPlayer::errorOccurred, this,
            [this](QMediaPlayer::Error, const QString &) { finishCurrent(false); });
}

MediaProbe::~MediaProbe()
{
    m_timeout->stop();
    m_player->stop();
}

void MediaProbe::clear()
{
    m_queue.clear();
}

void MediaProbe::enqueue(int id, const QString &filePath, const QString &thumbPath)
{
    if (!m_enabled)
        return;
    Job job;
    job.id = id;
    job.path = filePath;
    job.thumbPath = thumbPath;
    m_queue.push_back(job);
    processNext();
}

void MediaProbe::processNext()
{
    if (m_busy || m_queue.isEmpty() || !m_enabled)
        return;

    m_current = m_queue.takeFirst();
    m_busy = true;
    m_playing = false;
    m_width = 0;
    m_height = 0;
    m_durationMs = 0;

    m_player->setSource(QUrl::fromLocalFile(m_current.path));
    m_timeout->start();
}

void MediaProbe::onMediaStatusChanged(int status)
{
    if (!m_busy)
        return;

    const auto st = static_cast<QMediaPlayer::MediaStatus>(status);
    if (st != QMediaPlayer::LoadedMedia && st != QMediaPlayer::BufferedMedia)
        return;

    if (m_durationMs <= 0)
        m_durationMs = static_cast<int>(m_player->duration());

    const QSize res = m_player->metaData().value(QMediaMetaData::Resolution).toSize();
    if (m_width <= 0) {
        if (res.isValid()) {
            m_width = res.width();
            m_height = res.height();
        }
    }

    if (!m_current.thumbPath.isEmpty() && !m_playing) {
        m_playing = true;
        m_player->setPosition(400);   // 跳过可能的黑场
        m_player->play();
    } else if (m_current.thumbPath.isEmpty()) {
        finishCurrent(false);          // 只要元数据，拿到就走
    }
}

void MediaProbe::onVideoFrame(const QVideoFrame &frame)
{
    if (!m_busy || !m_playing || m_current.thumbPath.isEmpty())
        return;

    QImage image = frame.toImage();
    if (image.isNull())
        return;

    if (m_width <= 0) {
        m_width = image.width();
        m_height = image.height();
    }

    ThumbnailService thumbs(QFileInfo(m_current.thumbPath).absolutePath());
    const bool saved = thumbs.saveThumb(m_current.thumbPath, image);
    finishCurrent(saved);
}

void MediaProbe::onTimeout()
{
    if (m_busy)
        finishCurrent(false);
}

void MediaProbe::finishCurrent(bool thumbSaved)
{
    if (!m_busy)
        return;

    m_timeout->stop();

    // duration 必须在重置 source 之前读，否则会被归零
    if (m_durationMs <= 0)
        m_durationMs = static_cast<int>(m_player->duration());

    const int id = m_current.id;
    const int duration = m_durationMs;

    m_player->stop();
    m_player->setSource(QUrl());

    m_busy = false;
    m_playing = false;

    emit probed(id, duration, m_width, m_height, thumbSaved);

    // 下一个任务放到事件循环里做，避免深递归
    QTimer::singleShot(0, this, &MediaProbe::processNext);
}

} // namespace album
