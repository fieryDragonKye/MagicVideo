#include "player/VideoPlayerController.h"

#include <QAudioOutput>
#include <QUrl>
#include <QVideoWidget>
#include <QtGlobal>

VideoPlayerController::VideoPlayerController(QObject *parent)
    : QObject(parent)
    , m_player(new QMediaPlayer(this))
    , m_audioOutput(new QAudioOutput(this))
{
    m_player->setAudioOutput(m_audioOutput);

    connect(m_player, &QMediaPlayer::positionChanged,
            this, &VideoPlayerController::positionChanged);
    connect(m_player, &QMediaPlayer::durationChanged,
            this, &VideoPlayerController::durationChanged);
    connect(m_player, &QMediaPlayer::playbackStateChanged,
            this, &VideoPlayerController::playbackStateChanged);
    connect(m_player, &QMediaPlayer::mediaStatusChanged,
            this, &VideoPlayerController::mediaStatusChanged);
#ifdef VIDEOMAGIC_PLAYBACK_DIAGNOSTICS
    connect(m_player, &QMediaPlayer::bufferProgressChanged,
            this, &VideoPlayerController::bufferProgressChanged);
#endif
    connect(m_player, &QMediaPlayer::errorOccurred,
            this, &VideoPlayerController::errorOccurred);
}

QString VideoPlayerController::videoPath() const
{
    return m_videoPath;
}

void VideoPlayerController::loadVideo(const QString &videoPath)
{
    m_videoPath = videoPath;
    m_player->setSource(QUrl::fromLocalFile(videoPath));
}

void VideoPlayerController::play()
{
    m_player->play();
}

void VideoPlayerController::pause()
{
    m_player->pause();
}

void VideoPlayerController::stop()
{
    m_player->stop();
}

void VideoPlayerController::setPosition(qint64 position)
{
    m_player->setPosition(qMax<qint64>(0, position));
}

void VideoPlayerController::setVolume(int volume)
{
    const int boundedVolume = qBound(0, volume, 100);
    m_audioOutput->setVolume(static_cast<float>(boundedVolume) / 100.0F);
}

void VideoPlayerController::setMuted(bool muted)
{
    m_audioOutput->setMuted(muted);
}

void VideoPlayerController::setVideoOutput(QVideoWidget *videoWidget)
{
    m_player->setVideoOutput(videoWidget);
}
