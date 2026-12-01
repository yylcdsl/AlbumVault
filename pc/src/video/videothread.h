#ifndef ALBUM_VIDEOTHREAD_H
#define ALBUM_VIDEOTHREAD_H

#include <QThread>
#include <QMutex>
#include <QWaitCondition>
#include <QString>
#include <atomic>

#include "video/sharedclock.h"
#include "video/yuvframe.h"

namespace album {

// 视频线程：独立解封装 → 解码 → YUV420P → 写入共享帧缓冲 → 通知渲染
// 注意：本线程自己 avformat_open_input 一份独立句柄，与音频线程互不影响
class VideoThread : public QThread
{
    Q_OBJECT

public:
    explicit VideoThread(SharedClock *clock, YuvFrameBuffer *yuv, QObject *parent = nullptr);
    ~VideoThread() override;

    void openFile(const QString &filePath);
    void stop();
    void pause();                       // 挂起（保留文件 session，不销毁资源）
    void resume();
    void requestSeek(qint64 targetMs);  // 异步 seek：置目标，线程自己执行
    void requestFrameStep(qint64 targetMs); // 定位并只交付一帧，随后保持暂停

signals:
    void frameReady();                  // 新帧已写入 YuvFrameBuffer（无负载，仅通知）
    void videoError(const QString &msg);
    void playbackEnded();
    void durationKnown(qint64 ms);      // 打开成功后上报总时长
    void frameSizeKnown(int width, int height);  // 解码器实际输出分辨率（画面尺寸可能中途变化）
    void frameDurationKnown(int ms);    // 根据视频帧率得到逐帧调整步长
    void frameStepFinished(bool ok);    // 逐帧定位完成；到末尾无帧可取时 ok=false
    void positionChanged(qint64 ms);    // 视频 pts 推进（无音频时作为进度来源）
    void seekLatency(int ms);           // seek 到首帧上屏的耗时（调试/加载指示用）

protected:
    void run() override;

private:
    SharedClock *m_clock = nullptr;
    YuvFrameBuffer *m_yuv = nullptr;
    QString m_filePath;
    std::atomic<bool> m_stop{false};
    std::atomic<bool> m_pause{false};
    std::atomic<bool> m_singleStep{false};
    std::atomic<qint64> m_seekMs{-1};
    QMutex m_pauseMutex;
    QWaitCondition m_pauseCond;
};

} // namespace album

#endif // ALBUM_VIDEOTHREAD_H
