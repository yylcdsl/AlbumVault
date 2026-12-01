#ifndef ALBUM_SHAREDCLOCK_H
#define ALBUM_SHAREDCLOCK_H

#include <QtGlobal>
#include <atomic>

namespace album {

// 音视频共享时钟：音频线程写，视频线程读，无锁
struct SharedClock
{
    std::atomic<qint64> clockUs{0};          // 当前播放位置（微秒）
    std::atomic<bool>   audioActive{false};  // 音频线程成功启动（有音轨且设备打开）

    // seek 栅栏：视频线程 seek 后置 true，解出第一帧后置 false。
    // 音频线程 seek 完先等它落下，否则声音立刻从新位置播、画面还在解关键帧，
    // 连拖几次之后就变成"声音领先、画面在后面追"。
    std::atomic<bool>   videoSeekPending{false};

    void reset(qint64 startUs = 0)
    {
        clockUs.store(startUs);
        audioActive.store(false);
        videoSeekPending.store(false);
    }
};

} // namespace album

#endif // ALBUM_SHAREDCLOCK_H
