#pragma once

#include "media/MediaInfo.h"

#include <QIcon>
#include <QMainWindow>
#include <QMediaPlayer>
#include <QString>

class QFrame;
class QGridLayout;
class QLabel;
class QLineEdit;
class QPushButton;
class QScrollArea;
class QSlider;
class QVideoWidget;
class QVBoxLayout;
class MediaProbeService;
class VideoPlayerController;

class MainWindow final : public QMainWindow
{
    Q_OBJECT

public:
    explicit MainWindow(QWidget *parent = nullptr);

private slots:
    void openVideo();
    void playVideo();
    void pauseVideo();
    void stopVideo();
    void handleMuteToggled(bool muted);
    void handleVolumeChanged(int volume);
    void handleProgressPressed();
    void handleProgressMoved(int value);
    void handleProgressReleased();
    void handlePositionChanged(qint64 position);
    void handleDurationChanged(qint64 duration);
    void handlePlaybackStateChanged(QMediaPlayer::PlaybackState state);
    void handleMediaStatusChanged(QMediaPlayer::MediaStatus status);
    void handleMediaError(QMediaPlayer::Error error, const QString &errorMessage);
    void handleProbeStarted(const QString &videoPath);
    void handleProbeSucceeded(const MediaInfo &mediaInfo);
    void handleProbeFailed(const QString &videoPath, const QString &message);
    void handleProbeCanceled(const QString &videoPath);

private:
    static QString formatTime(qint64 milliseconds);
    static QString formatFps(double fps);
    static QString formatBitRate(qint64 bitRate);
    static QString formatFrameCount(qint64 frameCount, FrameCountSource source);
    static QString valueOrUnknown(const QString &value);

    void setupUi();
    QFrame *createHeader(QWidget *parentWidget);
    QFrame *createVideoPanel(QWidget *parentWidget);
    QScrollArea *createSidePanel(QWidget *parentWidget);
    QFrame *createInfoCard(QWidget *parentWidget);
    QFrame *createTranscodeCard(QWidget *parentWidget);
    QFrame *createExportCard(QWidget *parentWidget);
    QWidget *createCardHeader(const QString &title,
                              const QString &iconPath,
                              const QString &badgeText,
                              QWidget *parentWidget);
    QLabel *addInfoRow(QGridLayout *layout,
                       int row,
                       const QString &fieldName,
                       QWidget *parentWidget);
    void setupVideoArea(QWidget *parentWidget, QVBoxLayout *mainLayout);
    void setupControlArea(QWidget *parentWidget, QVBoxLayout *mainLayout);
    void setupPathArea(QWidget *parentWidget, QVBoxLayout *mainLayout);
    void setupIcons();
    void setupStartupVerification();
    void setupMediaUiVerification();
    bool loadStyleSheet();
    QIcon loadIcon(const QString &resourcePath) const;
    bool verifyResources() const;
    void connectUi();
    void connectPlayerController();
    void connectMediaProbeService();
    bool loadVideoFile(const QString &videoPath);
    void resetPlaybackInfo();
    void resetMediaInfo();
    void updateMediaInfo(const MediaInfo &mediaInfo);
    void setMediaInfoStatus(const QString &statusText);
    void completeMediaUiVerification(const MediaInfo &mediaInfo);
    void updatePlaybackControls();
    void updateTimeLabel(qint64 position);
    void setStatusText(const QString &statusText);
    qint64 positionFromSlider(int sliderValue) const;
    int sliderFromPosition(qint64 position) const;

    VideoPlayerController *m_playerController = nullptr;
    MediaProbeService *m_mediaProbeService = nullptr;
    QVideoWidget *m_videoWidget = nullptr;
    QPushButton *m_openButton = nullptr;
    QPushButton *m_playButton = nullptr;
    QPushButton *m_pauseButton = nullptr;
    QPushButton *m_stopButton = nullptr;
    QPushButton *m_muteButton = nullptr;
    QSlider *m_progressSlider = nullptr;
    QSlider *m_volumeSlider = nullptr;
    QLabel *m_timeLabel = nullptr;
    QLineEdit *m_pathEdit = nullptr;
    QLabel *m_statusLabel = nullptr;
    QLabel *m_containerFormatLabel = nullptr;
    QLabel *m_videoCodecLabel = nullptr;
    QLabel *m_audioCodecLabel = nullptr;
    QLabel *m_resolutionLabel = nullptr;
    QLabel *m_averageFpsLabel = nullptr;
    QLabel *m_referenceFpsLabel = nullptr;
    QLabel *m_mediaDurationLabel = nullptr;
    QLabel *m_overallBitRateLabel = nullptr;
    QLabel *m_videoBitRateLabel = nullptr;
    QLabel *m_audioBitRateLabel = nullptr;
    QLabel *m_frameCountLabel = nullptr;
    QLabel *m_mediaInfoStatusLabel = nullptr;
    QString m_currentVideoPath;
    QMediaPlayer::PlaybackState m_playbackState = QMediaPlayer::StoppedState;
    QMediaPlayer::MediaStatus m_mediaStatus = QMediaPlayer::NoMedia;
    qint64 m_position = 0;
    qint64 m_duration = 0;
    bool m_isSeeking = false;
    bool m_hasMedia = false;
    bool m_isStyleLoaded = false;
    bool m_isMediaUiVerificationPending = false;
};
