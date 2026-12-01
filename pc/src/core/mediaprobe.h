#pragma once

#include <QList>
#include <QObject>
#include <QString>

class QMediaPlayer;
class QVideoSink;
class QTimer;
class QVideoFrame;

namespace album {

// 视频首帧 + 元数据探测。
//
// 为什么不用 FFmpeg：本机 Qt Multimedia 自带 FFmpeg 后端，但没有 FFmpeg 开发头文件；
// 用 QMediaPlayer 播一下抓一帧，可以零额外依赖拿到缩略图与时长。
// QMediaPlayer 必须在主线程，任务排队串行执行，避免同时开一堆解码器。
class MediaProbe : public QObject {
    Q_OBJECT
public:
    explicit MediaProbe(QObject *parent = nullptr);
    ~MediaProbe() override;

    void setEnabled(bool enabled) { m_enabled = enabled; }
    bool isEnabled() const { return m_enabled; }

    // thumbPath 为空表示只要元数据、不要首帧
    void enqueue(int id, const QString &filePath, const QString &thumbPath);

    void clear();

signals:
    void probed(int id, int durationMs, int width, int height, bool thumbSaved);

private slots:
    void onMediaStatusChanged(int status);
    void onVideoFrame(const QVideoFrame &frame);
    void onTimeout();

private:
    struct Job {
        int id = -1;
        QString path;
        QString thumbPath;
    };

    void processNext();
    void finishCurrent(bool thumbSaved);

    QMediaPlayer *m_player = nullptr;
    QVideoSink   *m_sink   = nullptr;
    QTimer       *m_timeout = nullptr;

    QList<Job> m_queue;
    Job m_current;
    bool m_busy = false;
    bool m_enabled = true;
    bool m_playing = false;
    int  m_width = 0;
    int  m_height = 0;
    int  m_durationMs = 0;
};

} // namespace album
