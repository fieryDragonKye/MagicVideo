#pragma once

#include "player/PlaybackTypes.h"
#include <QImage>
#include <QJsonObject>
#include <QObject>
#include <QString>

class QAudioOutput;
class QVideoWidget;
class QWidget;
class MpvPlaybackBackend;

class VideoPlayerController final : public QObject
{
    Q_OBJECT

public:
    explicit VideoPlayerController(QObject *parent = nullptr);
    ~VideoPlayerController() override;

    QString videoPath() const;
    bool supportsPreciseFrameAccess() const;
    bool supportsIndexedFrameLocation() const;
    bool locateIndexedSourceFrame(qint64 ordinal);
    bool locatePausedSourceFrame();
    void cancelIndexedSourceFrame();
    QJsonObject confirmedSourceFrame() const;
    bool sourceFrameMatches(const QJsonObject &expected) const;
    QSize sourceFramePixelSize() const;
    quint64 requestSourceFrameImage(const QJsonObject &expected);
    void cancelSourceFrameImage();
    bool isSourceFrameImagePending() const;
    bool supportsNativeFrameStep() const;
    bool stepFrame(int direction);
    QWidget *createVideoOutput(QWidget *parent);
    void shutdown();

    void loadVideo(const QString &videoPath);
    void play();
    void pause();
    void stop();
    void setPosition(qint64 position);
    void setVolume(int volume);
    void setMuted(bool muted);
#ifndef VIDEOMAGIC_USE_LIBMPV
    void setVideoOutput(QVideoWidget *videoWidget);
#endif

signals:
    void positionChanged(qint64 position);
    void timeSeekCommandsDrained();
    void durationChanged(qint64 duration);
    void playbackStateChanged(PlaybackTypes::PlaybackState state);
    void mediaStatusChanged(PlaybackTypes::MediaStatus status);
    void bufferProgressChanged(float progress);
    void errorOccurred(PlaybackTypes::Error error, const QString &errorMessage);
    void sourceFrameIdentityChanged(const QJsonObject &identity);
    void sourceFrameLocationFailed(const QString &message);
    void sourceFrameIndexProgress(qint64 frames);
    void sourceFrameImageFinished(quint64 ticket, const QImage &image,
        const QJsonObject &expected, const QJsonObject &after, int error);

private:
    MpvPlaybackBackend *m_mpvBackend = nullptr;
#ifndef VIDEOMAGIC_USE_LIBMPV
    QMediaPlayer *m_player = nullptr;
    QAudioOutput *m_audioOutput = nullptr;
#endif
    QString m_videoPath;
};
