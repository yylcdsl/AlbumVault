#ifndef ALBUM_AUDIOTHREAD_H
#define ALBUM_AUDIOTHREAD_H

#include <QThread>
#include <QMutex>
#include <QWaitCondition>
#include <QString>
#include <atomic>

#include "video/sharedclock.h"

namespace album {

// 音频线程：独立解封装 → 解码 → 重采样到 48k/立体声/S16 → QAudioSink
// 它同时是播放时钟的发布者：clockUs = 段起点 + 实际写入量
class AudioThread : public QThread
{
    Q_OBJECT

public:
    explicit AudioThread(SharedClock *clock, QObject *parent = nullptr);
    ~AudioThread() override;

    void openFile(const QString &filePath);
    void stop();
    void pause();
    void resume();
    void requestSeek(qint64 targetMs);
    void setVolume(qreal volume);       // 0.0~1.0，线程内应用

signals:
    void audioError(const QString &msg);

protected:
    void run() override;

private:
    SharedClock *m_clock = nullptr;
    QString m_filePath;
    std::atomic<bool> m_stop{false};
    std::atomic<bool> m_pause{false};
    std::atomic<qint64> m_seekMs{-1};
    std::atomic<qreal> m_volume{0.9};
    QMutex m_pauseMutex;
    QWaitCondition m_pauseCond;
};

} // namespace album

#endif // ALBUM_AUDIOTHREAD_H
