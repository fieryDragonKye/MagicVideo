#include "player/VideoPlayerController.h"

#ifdef VIDEOMAGIC_USE_LIBMPV
#include "player/MpvPlaybackBackend.h"
#include <QPalette>
#endif

#ifndef VIDEOMAGIC_USE_LIBMPV
#include <QAudioOutput>
#include <QUrl>
#include <QVideoWidget>
#endif
#include <QWidget>
#include <QtGlobal>

VideoPlayerController::VideoPlayerController(QObject *parent)
    : QObject(parent)
#ifndef VIDEOMAGIC_USE_LIBMPV
    , m_player(new QMediaPlayer(this))
    , m_audioOutput(new QAudioOutput(this))
#endif
{
#ifdef VIDEOMAGIC_USE_LIBMPV
    m_mpvBackend = new MpvPlaybackBackend(this);
    connect(m_mpvBackend, &MpvPlaybackBackend::positionChanged,
        this, &VideoPlayerController::positionChanged);
    connect(m_mpvBackend, &MpvPlaybackBackend::timeSeekCommandsDrained,
        this, &VideoPlayerController::timeSeekCommandsDrained);
    connect(m_mpvBackend, &MpvPlaybackBackend::durationChanged,
        this, &VideoPlayerController::durationChanged);
    connect(m_mpvBackend, &MpvPlaybackBackend::playbackStateChanged,
        this, &VideoPlayerController::playbackStateChanged);
    connect(m_mpvBackend, &MpvPlaybackBackend::mediaStatusChanged,
        this, &VideoPlayerController::mediaStatusChanged);
    connect(m_mpvBackend, &MpvPlaybackBackend::errorOccurred,
        this, &VideoPlayerController::errorOccurred);
    connect(m_mpvBackend, &MpvPlaybackBackend::sourceFrameIdentityChanged,
        this, &VideoPlayerController::sourceFrameIdentityChanged);
    connect(m_mpvBackend, &MpvPlaybackBackend::sourceFrameLocationFailed,
        this, &VideoPlayerController::sourceFrameLocationFailed);
    connect(m_mpvBackend, &MpvPlaybackBackend::sourceFrameIndexProgress,
        this, &VideoPlayerController::sourceFrameIndexProgress);
    connect(m_mpvBackend, &MpvPlaybackBackend::sourceFrameImageFinished,
        this, &VideoPlayerController::sourceFrameImageFinished);
#else
    m_player->setAudioOutput(m_audioOutput);

    connect(m_player, &PlaybackTypes::positionChanged,
            this, &VideoPlayerController::positionChanged);
    connect(m_player, &PlaybackTypes::durationChanged,
            this, &VideoPlayerController::durationChanged);
    connect(m_player, &PlaybackTypes::playbackStateChanged,
            this, &VideoPlayerController::playbackStateChanged);
    connect(m_player, &PlaybackTypes::mediaStatusChanged,
            this, &VideoPlayerController::mediaStatusChanged);
#ifdef VIDEOMAGIC_PLAYBACK_DIAGNOSTICS
    connect(m_player, &PlaybackTypes::bufferProgressChanged,
            this, &VideoPlayerController::bufferProgressChanged);
#endif
    connect(m_player, &PlaybackTypes::errorOccurred,
            this, &VideoPlayerController::errorOccurred);
#endif
}

VideoPlayerController::~VideoPlayerController()
{
    shutdown();
}

void VideoPlayerController::shutdown()
{
#ifdef VIDEOMAGIC_USE_LIBMPV
    m_mpvBackend->shutdown();
#endif
}

QString VideoPlayerController::videoPath() const
{
    return m_videoPath;
}

bool VideoPlayerController::supportsPreciseFrameAccess() const
{
#ifdef VIDEOMAGIC_USE_LIBMPV
    return false;
#else
    return true;
#endif
}

bool VideoPlayerController::supportsIndexedFrameLocation() const
{
#ifdef VIDEOMAGIC_LIBMPV_INDEXED
    return true;
#else
    return false;
#endif
}

bool VideoPlayerController::locateIndexedSourceFrame(qint64 ordinal)
{
#ifdef VIDEOMAGIC_LIBMPV_INDEXED
    return m_mpvBackend->locateIndexedSourceFrame(ordinal);
#else
    Q_UNUSED(ordinal);
    return false;
#endif
}

bool VideoPlayerController::locatePausedSourceFrame()
{
#ifdef VIDEOMAGIC_LIBMPV_INDEXED
    return m_mpvBackend->locatePausedSourceFrame();
#else
    return false;
#endif
}

void VideoPlayerController::cancelIndexedSourceFrame()
{
#ifdef VIDEOMAGIC_LIBMPV_INDEXED
    m_mpvBackend->cancelIndexedSourceFrame();
#endif
}

QJsonObject VideoPlayerController::confirmedSourceFrame() const
{
#ifdef VIDEOMAGIC_LIBMPV_INDEXED
    return m_mpvBackend->confirmedSourceFrame();
#else
    return {};
#endif
}

bool VideoPlayerController::sourceFrameMatches(const QJsonObject &expected) const
{
#ifdef VIDEOMAGIC_LIBMPV_INDEXED
    return m_mpvBackend->sourceFrameMatches(expected);
#else
    Q_UNUSED(expected);
    return false;
#endif
}

QSize VideoPlayerController::sourceFramePixelSize() const
{
#ifdef VIDEOMAGIC_LIBMPV_INDEXED
    return m_mpvBackend->sourceFramePixelSize();
#else
    return {};
#endif
}

quint64 VideoPlayerController::requestSourceFrameImage(const QJsonObject &expected)
{
#ifdef VIDEOMAGIC_LIBMPV_INDEXED
    return m_mpvBackend->requestSourceFrameImage(expected);
#else
    Q_UNUSED(expected);
    return 0;
#endif
}

void VideoPlayerController::cancelSourceFrameImage()
{
#ifdef VIDEOMAGIC_LIBMPV_INDEXED
    m_mpvBackend->cancelSourceFrameImage();
#endif
}

bool VideoPlayerController::isSourceFrameImagePending() const
{
#ifdef VIDEOMAGIC_LIBMPV_INDEXED
    return m_mpvBackend->isSourceFrameImagePending();
#else
    return false;
#endif
}

bool VideoPlayerController::supportsNativeFrameStep() const
{
#ifdef VIDEOMAGIC_USE_LIBMPV
    return true;
#else
    return false;
#endif
}

bool VideoPlayerController::stepFrame(int direction)
{
#ifdef VIDEOMAGIC_USE_LIBMPV
    return m_mpvBackend->stepFrame(direction);
#else
    Q_UNUSED(direction);
    return false;
#endif
}

QWidget *VideoPlayerController::createVideoOutput(QWidget *parent)
{
#ifdef VIDEOMAGIC_USE_LIBMPV
    auto *videoWidget = new QWidget(parent);
    videoWidget->setAttribute(Qt::WA_NativeWindow);
    videoWidget->setAttribute(Qt::WA_DontCreateNativeAncestors);
    videoWidget->setAutoFillBackground(true);
    QPalette palette = videoWidget->palette();
    palette.setColor(QPalette::Window, Qt::black);
    videoWidget->setPalette(palette);
    m_mpvBackend->initialize(videoWidget->winId());
#else
    auto *videoWidget = new QVideoWidget(parent);
    setVideoOutput(videoWidget);
#endif
    return videoWidget;
}

void VideoPlayerController::loadVideo(const QString &videoPath)
{
    m_videoPath = videoPath;
#ifdef VIDEOMAGIC_USE_LIBMPV
    m_mpvBackend->loadVideo(videoPath);
#else
    m_player->setSource(QUrl::fromLocalFile(videoPath));
#endif
}

void VideoPlayerController::play()
{
#ifdef VIDEOMAGIC_USE_LIBMPV
    m_mpvBackend->play();
#else
    m_player->play();
#endif
}

void VideoPlayerController::pause()
{
#ifdef VIDEOMAGIC_USE_LIBMPV
    m_mpvBackend->pause();
#else
    m_player->pause();
#endif
}

void VideoPlayerController::stop()
{
#ifdef VIDEOMAGIC_USE_LIBMPV
    m_mpvBackend->stop();
#else
    m_player->stop();
#endif
}

void VideoPlayerController::setPosition(qint64 position)
{
#ifdef VIDEOMAGIC_USE_LIBMPV
    m_mpvBackend->setPosition(position);
#else
    m_player->setPosition(qMax<qint64>(0, position));
#endif
}

void VideoPlayerController::setVolume(int volume)
{
    const int boundedVolume = qBound(0, volume, 100);
#ifdef VIDEOMAGIC_USE_LIBMPV
    m_mpvBackend->setVolume(boundedVolume);
#else
    m_audioOutput->setVolume(static_cast<float>(boundedVolume) / 100.0F);
#endif
}

void VideoPlayerController::setMuted(bool muted)
{
#ifdef VIDEOMAGIC_USE_LIBMPV
    m_mpvBackend->setMuted(muted);
#else
    m_audioOutput->setMuted(muted);
#endif
}

#ifndef VIDEOMAGIC_USE_LIBMPV
void VideoPlayerController::setVideoOutput(QVideoWidget *videoWidget)
{
    m_player->setVideoOutput(videoWidget);
}
#endif
