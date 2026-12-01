#ifndef ALBUM_ALBUMVIDEOITEM_H
#define ALBUM_ALBUMVIDEOITEM_H

#include <QQuickItem>
#include <QUrl>
#include <QString>
#include <QImage>
#include <QByteArray>
#include <QRectF>

#include "video/sharedclock.h"
#include "video/yuvframe.h"

struct SwsContext;      // FFmpeg 的转换上下文，头文件里只前向声明，避免把 FFmpeg 头带进所有翻译单元

namespace album {

class VideoThread;
class AudioThread;

// QML 里用的播放器画面控件：内部跑 FFmpeg 解码线程 + 音频线程，
// updatePaintNode 里把 YUV 帧转成 RGB 后上传纹理显示。
class AlbumVideoItem : public QQuickItem
{
    Q_OBJECT

    Q_PROPERTY(QUrl source READ source WRITE setSource NOTIFY sourceChanged)
    Q_PROPERTY(bool playing READ playing WRITE setPlaying NOTIFY playingChanged)
    Q_PROPERTY(int positionMs READ positionMs NOTIFY positionMsChanged)
    Q_PROPERTY(int durationMs READ durationMs NOTIFY durationMsChanged)
    // 视频原始分辨率（首帧解出来后才有值），界面用来显示 1080 × 1920 之类的尺寸
    Q_PROPERTY(int videoWidth READ videoWidth NOTIFY videoSizeChanged)
    Q_PROPERTY(int videoHeight READ videoHeight NOTIFY videoSizeChanged)
    Q_PROPERTY(QString resolutionText READ resolutionText NOTIFY videoSizeChanged)
    Q_PROPERTY(qreal volume READ volume WRITE setVolume NOTIFY volumeChanged)
    Q_PROPERTY(QString errorText READ errorText NOTIFY errorTextChanged)
    Q_PROPERTY(bool frameStepping READ frameStepping NOTIFY frameSteppingChanged)
    // 音频时钟（毫秒）：调试/对拍音画同步用，正常情况下应与 positionMs 相差在百毫秒内
    Q_PROPERTY(int clockMs READ clockMs)
    // 上一次 seek 到首帧上屏的耗时（毫秒），可用于转圈提示
    Q_PROPERTY(int seekLatencyMs READ seekLatencyMs)

public:
    explicit AlbumVideoItem(QQuickItem *parent = nullptr);
    ~AlbumVideoItem() override;

    QUrl source() const { return m_source; }
    void setSource(const QUrl &url);

    bool playing() const { return m_playing; }
    void setPlaying(bool playing);

    int positionMs() const { return m_positionMs; }
    int durationMs() const { return m_durationMs; }
    int videoWidth() const { return m_videoWidth; }
    int videoHeight() const { return m_videoHeight; }
    QString resolutionText() const;

    qreal volume() const { return m_volume; }
    void setVolume(qreal volume);

    QString errorText() const { return m_errorText; }
    bool frameStepping() const { return m_frameStepping; }
    int clockMs() const;
    int seekLatencyMs() const { return m_seekLatencyMs; }

    Q_INVOKABLE void play();
    Q_INVOKABLE void pause();
    Q_INVOKABLE void toggle();
    Q_INVOKABLE void stop();
    Q_INVOKABLE void seekTo(int ms);
    // 暂停状态下的拖动预览：只解码并显示目标位置的一帧，不动音频
    Q_INVOKABLE void previewSeek(int ms);
    Q_INVOKABLE QImage captureImage();
    Q_INVOKABLE void stepFrame(int direction);

signals:
    void sourceChanged();
    void playingChanged();
    void positionMsChanged();
    void durationMsChanged();
    void videoSizeChanged();
    void volumeChanged();
    void errorTextChanged();
    void frameSteppingChanged();

protected:
    QSGNode *updatePaintNode(QSGNode *oldNode, UpdatePaintNodeData *) override;

private:
    void startThreads(const QString &path);
    void teardownThreads();
    void setError(const QString &text);
    QImage convertToImage(const YuvFrame &frame);
    QRectF fittedRect(double aspect) const;

    QUrl m_source;
    bool m_playing = false;
    int m_positionMs = 0;
    int m_durationMs = 0;
    int m_videoWidth = 0;
    int m_videoHeight = 0;
    qreal m_volume = 0.9;
    QString m_errorText;

    YuvFrameBuffer m_buffer;
    SharedClock m_clock;
    VideoThread *m_video = nullptr;
    AudioThread *m_audio = nullptr;

    SwsContext *m_sws = nullptr;
    int m_swsW = 0;
    int m_swsH = 0;
    QByteArray m_rgb;             // 带尾部余量的 RGB 缓冲，见 convertToImage 里的说明
    QImage m_image;               // 复用的 RGB 缓冲（只是 m_rgb 的视图，不拥有内存）
    int m_lastSeq = -1;
    int m_seekLatencyMs = 0;
    int m_frameMs = 40;
    int m_lastPreviewMs = -1;
    bool m_frameStepping = false;
    bool m_endedAtEof = false;      // 是"播到结尾自然停"还是用户手动暂停
    double m_aspect = 16.0 / 9.0;
};

} // namespace album

#endif // ALBUM_ALBUMVIDEOITEM_H
