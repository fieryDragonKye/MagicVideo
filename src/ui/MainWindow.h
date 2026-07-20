#pragma once

#include "frame/FrameIndex.h"
#include "media/MediaInfo.h"

#include <QIcon>
#include <QMainWindow>
#include <QMediaPlayer>
#include <QString>

class QFrame;
class QGridLayout;
class QIntValidator;
class QLabel;
class QLineEdit;
class QPushButton;
class QScrollArea;
class QSlider;
class QVideoWidget;
class QVBoxLayout;
class FrameExportService;
class FrameIndexService;
class MediaProbeService;
class VideoPlayerController;

class MainWindow final : public QMainWindow
{
    Q_OBJECT

public:
    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow() override;

private slots:
    void openVideo();
    void playVideo();
    void pauseVideo();
    void stopVideo();
    void seekToEnteredFrame();
    void seekToPreviousFrame();
    void seekToNextFrame();
    void exportCurrentFrame();
    void cancelFrameExport();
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
    void handleIndexStarted(const QString &videoPath);
    void handleIndexProgress(const QString &videoPath,
                             qint64 parsedFrameCount);
    void handleIndexSucceeded(const FrameIndex &frameIndex);
    void handleIndexFailed(const QString &videoPath, const QString &message);
    void handleIndexCanceled(const QString &videoPath);
    void handleExportStarted(const QString &videoPath,
                             qint64 uiFrameNumber,
                             const QString &outputPath);
    void handleExportSucceeded(const QString &videoPath,
                               qint64 uiFrameNumber,
                               const QString &outputPath);
    void handleExportFailed(const QString &videoPath,
                            qint64 uiFrameNumber,
                            const QString &message);
    void handleExportCanceled(const QString &videoPath,
                              qint64 uiFrameNumber);

private:
    static QString formatTime(qint64 milliseconds);
    static QString formatFps(double fps);
    static QString formatBitRate(qint64 bitRate);
    static QString formatFrameCount(qint64 frameCount, FrameCountSource source);
    static QString valueOrUnknown(const QString &value);
    static QString exportPathWithSuffix(const QString &outputPath,
                                        bool isJpegSelected);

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
    void setupFrameControlArea(QWidget *parentWidget,
                               QVBoxLayout *mainLayout);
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
    void connectFrameIndexService();
    void connectFrameExportService();
    bool loadVideoFile(const QString &videoPath);
    void resetPlaybackInfo();
    void resetMediaInfo();
    void resetFrameIndex();
    void resetFrameExport();
    void clearActiveExportTask();
    void recordIndexedFileInfo();
    void clearIndexedFileInfo();
    bool hasIndexedFileChanged() const;
    void invalidateChangedFrameIndex();
    void updateMediaInfo(const MediaInfo &mediaInfo);
    void setMediaInfoStatus(const QString &statusText);
    void setFrameIndexStatus(const QString &statusText);
    bool hasUsableFrameIndex() const;
    QString totalFrameText() const;
    qint64 currentInternalFrameIndex() const;
    void seekToUiFrame(qint64 uiFrameNumber);
    void updateFrameDisplays();
    void updateCurrentFrame(qint64 position);
    void updateFrameControls();
    void updateExportControls();
    QString defaultExportPath(qint64 uiFrameNumber) const;
    bool isCurrentExportTask(const QString &videoPath,
                             qint64 uiFrameNumber,
                             const QString &outputPath) const;
    void finishFrameExportTask();
    void setExportStatus(const QString &statusText);
    void completeMediaUiVerification();
    void updatePlaybackControls();
    void updateTimeLabel(qint64 position);
    void setStatusText(const QString &statusText);
    qint64 positionFromSlider(int sliderValue) const;
    int sliderFromPosition(qint64 position) const;

    VideoPlayerController *m_playerController = nullptr;
    MediaProbeService *m_mediaProbeService = nullptr;
    FrameIndexService *m_frameIndexService = nullptr;
    FrameExportService *m_frameExportService = nullptr;
    QVideoWidget *m_videoWidget = nullptr;
    QPushButton *m_openButton = nullptr;
    QPushButton *m_playButton = nullptr;
    QPushButton *m_pauseButton = nullptr;
    QPushButton *m_stopButton = nullptr;
    QPushButton *m_muteButton = nullptr;
    QPushButton *m_previousFrameButton = nullptr;
    QPushButton *m_nextFrameButton = nullptr;
    QPushButton *m_seekFrameButton = nullptr;
    QPushButton *m_exportFrameButton = nullptr;
    QPushButton *m_cancelExportButton = nullptr;
    QLineEdit *m_frameNumberEdit = nullptr;
    QIntValidator *m_frameNumberValidator = nullptr;
    QSlider *m_progressSlider = nullptr;
    QSlider *m_volumeSlider = nullptr;
    QLabel *m_timeLabel = nullptr;
    QLabel *m_framePositionLabel = nullptr;
    QLineEdit *m_pathEdit = nullptr;
    QLabel *m_statusLabel = nullptr;
    QLabel *m_frameIndexStatusLabel = nullptr;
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
    QLabel *m_exportFrameLabel = nullptr;
    QLabel *m_exportStatusLabel = nullptr;
    QLabel *m_exportPathLabel = nullptr;
    QString m_currentVideoPath;
    QString m_activeExportVideoPath;
    QString m_activeExportOutputPath;
    MediaInfo m_mediaInfo;
    FrameIndex m_frameIndex;
    QMediaPlayer::PlaybackState m_playbackState = QMediaPlayer::StoppedState;
    QMediaPlayer::MediaStatus m_mediaStatus = QMediaPlayer::NoMedia;
    qint64 m_position = 0;
    qint64 m_duration = 0;
    qint64 m_lastIndexProgress = 0;
    qint64 m_currentUiFrameNumber = 0;
    qint64 m_activeExportUiFrameNumber = 0;
    qint64 m_indexedFileSize = -1;
    qint64 m_indexedFileLastModifiedMs = -1;
    bool m_isSeeking = false;
    bool m_hasMedia = false;
    bool m_hasMediaInfo = false;
    bool m_isBuildingFrameIndex = false;
    bool m_isExporting = false;
    bool m_isCancelingExport = false;
    bool m_hasIndexedFileInfo = false;
    bool m_isStyleLoaded = false;
    bool m_isMediaUiVerificationPending = false;
};
