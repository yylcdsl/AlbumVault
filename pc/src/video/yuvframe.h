#ifndef ALBUM_YUVFRAME_H
#define ALBUM_YUVFRAME_H

#include <QByteArray>
#include <QMutex>
#include <QMutexLocker>

namespace album {

// 一帧 YUV420P（紧凑打包：无行距 padding，宽 w 高 h，U/V 为半宽半高）
struct YuvFrame
{
    QByteArray y, u, v;
    int width = 0;
    int height = 0;
};

// 跨线程帧缓冲：解码线程 write，渲染线程 snapshot
// snapshot 只在"有新帧"时拷贝一次，无新帧立即返回 false
class YuvFrameBuffer
{
public:
    void write(YuvFrame &&f)
    {
        QMutexLocker l(&m_mutex);
        m_frame = std::move(f);
        ++m_seq;
    }

    bool snapshot(YuvFrame &out, int &inOutSeq)
    {
        QMutexLocker l(&m_mutex);
        if (m_seq == inOutSeq)
            return false;
        out = m_frame;
        inOutSeq = m_seq;
        return true;
    }

    void reset()
    {
        QMutexLocker l(&m_mutex);
        m_frame = YuvFrame();
        ++m_seq;
    }

private:
    QMutex m_mutex;
    YuvFrame m_frame;
    int m_seq = 0;   // 仅在锁内访问
};

} // namespace album

#endif // ALBUM_YUVFRAME_H
