#pragma once

#include "frame/FrameIndex.h"
#include "media/MediaInfo.h"
#include "transcode/VideoTranscodeService.h"

#include <QElapsedTimer>
#include <QIcon>
#include <QHash>
#include <QPixmap>
#include <QJsonObject>
#include <QMainWindow>
#include <QPoint>
#include "player/PlaybackTypes.h"
#include <QString>

class AuroraSection;
class QFrame;
class QFileDialog;
template<typename Result> class QFutureWatcher;
class QComboBox;
class QDoubleSpinBox;
class QEvent;
class QGridLayout;
class QHBoxLayout;
class QIntValidator;
class QLabel;
class QLineEdit;
class QProgressBar;
class QPushButton;
class QScrollArea;
class QSize;
class QSlider;
class QSplitter;
class QTimer;
class QVideoFrame;
class QVideoSink;
class QVideoWidget;
class QVBoxLayout;
class FrameExportService;
class FrameSequenceExportService;
class FrameSequenceVideoService;
class FrameIndexService;
class MediaProbeService;
class PixelPointDialog;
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
    void setSequenceStartToCurrentFrame();
    void setSequenceEndToCurrentFrame();
    void exportFrameRange();
    void exportAllFrames();
    void cancelFrameSequenceExport();
    void selectFrameSequenceVideoDirectory();
    void selectFrameSequenceVideoOutput();
    void createFrameSequenceVideo();
    void cancelFrameSequenceVideo();
    void selectTranscodeOutput();
    void startVideoTranscode();
    void cancelVideoTranscode();
    void handleTranscodeFormatChanged();
    void handleTranscodeResolutionChanged();
    void handleTranscodeFrameRateChanged();
    void handleMuteToggled(bool muted);
    void handleVolumeChanged(int volume);
    void handleProgressPressed();
    void handleProgressMoved(int value);
    void handleProgressReleased();
#ifndef VIDEOMAGIC_USE_LIBMPV
    void handleVideoFrameChanged(const QVideoFrame &frame);
#endif
    void handlePositionChanged(qint64 position);
    void handleDurationChanged(qint64 duration);
    void handlePlaybackStateChanged(PlaybackTypes::PlaybackState state);
    void handleMediaStatusChanged(PlaybackTypes::MediaStatus status);
    void handleBufferProgressChanged(float progress);
    void handleMediaError(PlaybackTypes::Error error, const QString &errorMessage);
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
    void handleSequenceExportStarted(const QString &videoPath,
                                     qint64 startUiFrame,
                                     qint64 endUiFrame,
                                     const QString &outputDirectory);
    void handleSequenceExportProgress(qint64 exportedCount,
                                      qint64 totalCount,
                                      qint64 currentUiFrame);
    void handleSequenceExportSucceeded(const QString &videoPath,
                                       qint64 startUiFrame,
                                       qint64 endUiFrame,
                                       const QString &outputDirectory);
    void handleSequenceExportFailed(const QString &videoPath,
                                    qint64 startUiFrame,
                                    qint64 endUiFrame,
                                    const QString &message);
    void handleSequenceExportCanceled(const QString &videoPath,
                                      qint64 startUiFrame,
                                      qint64 endUiFrame);
    void handleVideoCreationStarted(const QString &sequenceDirectory,
                                    const QString &outputFilePath,
                                    qint64 totalFrames,
                                    qint64 totalDurationUs);
    void handleVideoCreationProgress(qint64 encodedFrames,
                                     qint64 totalFrames,
                                     qint64 outputTimeUs,
                                     qint64 totalDurationUs);
    void handleVideoCreationSucceeded(const QString &sequenceDirectory,
                                      const QString &outputFilePath,
                                      qint64 totalFrames,
                                      qint64 expectedDurationUs,
                                      qint64 actualDurationUs);
    void handleVideoCreationFailed(const QString &sequenceDirectory,
                                   const QString &outputFilePath,
                                   const QString &message);
    void handleVideoCreationCanceled(const QString &sequenceDirectory,
                                     const QString &outputFilePath);
    void handleTranscodeStarted(const VideoTranscodeRequest &request,
                                qint64 totalDurationUs,
                                bool isUpscaling);
    void handleTranscodeProgress(qint64 processedFrames,
                                 qint64 outputTimeUs,
                                 qint64 totalDurationUs);
    void handleTranscodeSucceeded(const VideoTranscodeRequest &request,
                                  const VideoTranscodeResult &result);
    void handleTranscodeFailed(const VideoTranscodeRequest &request,
                               const QString &message);
    void handleTranscodeCanceled(const VideoTranscodeRequest &request);
    void handleFrameSeekTimeout();
    void handleFrameStepHoldTimeout();

private:
    enum class FrameStepDirection {
        None,
        Backward,
        Forward
    };

    enum class VideoFrameTimestampOrigin {
        Unknown,
        PlaybackTimeline,
        SourceTimeline
    };

    bool event(QEvent *event) override;
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dropEvent(QDropEvent *event) override;
    void handleVideoDrop(QDropEvent *event, bool openFile);
    bool eventFilter(QObject *watched, QEvent *event) override;
    static QString formatTime(qint64 milliseconds);
    static QString formatFps(double fps);
    static QString formatBitRate(qint64 bitRate);
    static QString formatFrameCount(qint64 frameCount, FrameCountSource source);
    static QString valueOrUnknown(const QString &value);
    static QString exportPathWithSuffix(const QString &outputPath,
                                        bool isJpegSelected);
    static QString mp4PathWithSuffix(const QString &outputPath);
    static QString formatDurationUs(qint64 durationUs);
    static QString transcodePathWithSuffix(const QString &outputPath,
                                           const QString &suffix);
    static QString conciseUiError(const QString &message,
                                  const QString &fallbackMessage);
    static void logTaskError(const QString &taskName,
                             const QString &message);

    void setupUi();
    void setFocusPlayback(bool enabled);
    void trackPlayerCursor(const QPoint &position);
    void togglePlaybackFullScreen();
    void setPlayerControlsVisible(bool visible);
    void updatePlayerWaitNotice();
    void wakePlayerControls();
    QFrame *createHeader(QWidget *parentWidget);
    QFrame *createVideoPanel(QWidget *parentWidget);
    QScrollArea *createSidePanel(QWidget *parentWidget);
    QFrame *createInfoCard(QWidget *parentWidget);
    QFrame *createTranscodeCard(QWidget *parentWidget);
    QFrame *createExportCard(QWidget *parentWidget);
    QFrame *createFrameSequenceVideoCard(QWidget *parentWidget);
    void setupSingleFrameExportArea(QWidget *parentWidget,
                                    QVBoxLayout *cardLayout);
    void setupFrameSequenceExportArea(QWidget *parentWidget,
                                      QVBoxLayout *cardLayout);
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
    void setupFrameSequenceVideoUiVerification();
    void setupVideoTranscodeUiVerification();
    void setupFrameStepKeyVerification();
    void setupFrameDeliveryVerification();
    void setupPlaybackDiagnostics();
    void setupBasicPlaybackVerification();
    void setupIndexedLocationVerification();
    void setupIndexedPngExport();
#ifdef VIDEOMAGIC_LIBMPV_INDEXED
    void setupPixelPointTool();
    void openPixelPointTool();
#endif
    void exportIndexedPng();
    bool startIndexedPng(const QString &outputPath, const QJsonObject &expected,
                         bool replaceAllowed);
    void cancelIndexedPng();
    void finishIndexedPng();
    void installFrameStepEventFilters();
    bool loadStyleSheet();
    QIcon loadIcon(const QString &resourcePath) const;
    QIcon loadPrimaryIcon(const QString &normalResourcePath,
                          const QString &disabledResourcePath) const;
    bool verifyResources() const;
    void connectUi();
    void connectPlayerController();
    void connectVideoFrameSink();
    void connectMediaProbeService();
    void connectFrameIndexService();
    void connectFrameExportService();
    void connectFrameSequenceExportService();
    void connectFrameSequenceVideoService();
    void connectVideoTranscodeService();
    bool loadVideoFile(const QString &videoPath);
    void resetPlaybackInfo();
    void resetMediaInfo();
    void resetFrameIndex();
    void resetFrameExport();
    void resetFrameSequenceExport();
    void resetFrameSequenceVideoTask(bool clearSelection);
    void resetVideoTranscodeTask(bool resetParameters);
    void resetFrameSequenceRange();
    void clearActiveExportTask();
    void clearActiveFrameSequenceExportTask();
    void clearActiveFrameSequenceVideoTask();
    void clearActiveVideoTranscodeTask();
    bool hasTranscodeSourceFileChanged() const;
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
    qint64 frameSeekReferenceInternalIndex() const;
    void restorePausedSourceFrame();
    bool canRequestPreviewPng() const;
    bool canPrepareFrameStep() const;
    void requestFrameStep(FrameStepDirection direction);
    void resumePendingFrameStep();
    bool stepFrameByDirection(FrameStepDirection direction);
    void seekToUiFrame(qint64 uiFrameNumber, bool keepFrameStepKeys = false);
    void performFrameSeek(qint64 uiFrameNumber);
    void tryFinishFrameSeekRequest();
    void finishFrameSeekRequest();
    void resetFrameSeekRequest();
    void clearFrameSeekDeliveryState();
    void stopFrameSeekDecodePulse();
    void restoreFrameSeekAudio();
    bool mapVideoFrameTimestamp(qint64 startTimeUs,
                                qint64 targetUiFrameNumber,
                                qint64 *internalFrameIndex,
                                qint64 *normalizedTimeUs);
    qint64 internalFrameAtNormalizedTime(qint64 normalizedTimeUs) const;
    void updateCurrentFrameFromInternalIndex(qint64 internalFrameIndex);
    bool canUseFrameStepKeys() const;
    bool isFrameStepDirectionHeld(FrameStepDirection direction) const;
    void handleFrameStepKeyPressed(FrameStepDirection direction);
    void handleFrameStepKeyReleased(FrameStepDirection direction);
    void requestHeldFrameStep();
    void scheduleHeldFrameStep();
    void clearFrameStepKeyState();
    void updateFrameDisplays();
    void updateCurrentFrame(qint64 position);
    void updateFrameControls();
    void updateExportControls();
    void updateFrameSequenceExportControls();
    void updateFrameSequenceVideoControls();
    void updateVideoTranscodeControls();
    void updateTranscodeInputDisplay();
    void updateEstimatedTranscodeSize();
    QString defaultExportPath(qint64 uiFrameNumber) const;
    QString frameSequenceDirectoryName(qint64 startUiFrame,
                                       qint64 endUiFrame) const;
    bool readFrameSequenceRange(qint64 *startUiFrame,
                                qint64 *endUiFrame,
                                QString *errorMessage) const;
    void startFrameSequenceExport(qint64 startUiFrame,
                                  qint64 endUiFrame);
    void launchFrameSequenceExport(const FrameIndex &frameIndex,
                                   const QString &videoPath,
                                   qint64 startUiFrame,
                                   qint64 endUiFrame,
                                   const QString &parentDirectory);
    bool isCurrentExportTask(const QString &videoPath,
                             qint64 uiFrameNumber,
                             const QString &outputPath) const;
    void finishFrameExportTask();
    void setExportStatus(const QString &statusText);
    bool isCurrentFrameSequenceExportTask(
        const QString &videoPath,
        qint64 startUiFrame,
        qint64 endUiFrame,
        const QString &outputDirectory = QString()) const;
    void finishFrameSequenceExportTask();
    void setFrameSequenceExportStatus(const QString &statusText);
    QString defaultFrameSequenceVideoOutputPath(
        const QString &sequenceDirectory) const;
    bool setFrameSequenceVideoDirectory(const QString &sequenceDirectory,
                                        QString *errorMessage = nullptr);
    bool validateFrameSequenceVideoSelection(QString *sequenceDirectory,
                                             QString *outputFilePath,
                                             QString *errorMessage) const;
    bool isCurrentFrameSequenceVideoTask(
        const QString &sequenceDirectory,
        const QString &outputFilePath) const;
    void finishFrameSequenceVideoTask();
    void setFrameSequenceVideoStatus(const QString &statusText);
    QString transcodeOutputSuffix() const;
    QString defaultTranscodeOutputPath() const;
    QSize transcodeResolutionBoundary() const;
    QSize estimatedTranscodeSize(const QSize &sourceSize,
                                 const QSize &boundary) const;
    double selectedTranscodeFrameRate() const;
    bool isTranscodeUpscaling() const;
    bool validateTranscodeRequest(VideoTranscodeRequest *request,
                                  QString *errorMessage) const;
    bool isCurrentTranscodeTask(
        const VideoTranscodeRequest &request) const;
    void finishVideoTranscodeTask();
    void setVideoTranscodeStatus(const QString &statusText);
    void completeFrameSequenceVideoUiVerification(
        const QString &sequenceDirectory);
    void completeVideoTranscodeUiVerification();
    void completeFrameStepKeyVerification();
    void startFrameDeliveryVerification();
    void advanceFrameDeliveryVerification();
    void recordFrameDeliveryVerificationResult(qint64 uiFrameNumber,
                                               qint64 startTimeUs,
                                               qint64 normalizedTimeUs);
    void completeMediaUiVerification();
    void updatePlaybackControls();
    void updateTimeLabel(qint64 position);
    void setStatusText(const QString &statusText);
    void logPlaybackDiagnostic(const QString &eventText) const;
    QString playbackDiagnosticTaskState() const;
    qint64 playbackDiagnosticElapsedMs() const;
    void recordPlaybackPositionTiming(qint64 position);
    void recordVideoFrameTiming();
    qint64 positionFromSlider(int sliderValue) const;
    int sliderFromPosition(qint64 position) const;

    VideoPlayerController *m_playerController = nullptr;
    MediaProbeService *m_mediaProbeService = nullptr;
    FrameIndexService *m_frameIndexService = nullptr;
    FrameExportService *m_frameExportService = nullptr;
    FrameSequenceExportService *m_frameSequenceExportService = nullptr;
    FrameSequenceVideoService *m_frameSequenceVideoService = nullptr;
    VideoTranscodeService *m_videoTranscodeService = nullptr;
    QTimer *m_frameSeekTimeoutTimer = nullptr;
    QTimer *m_frameStepHoldTimer = nullptr;
    void beginStepPresentation();
    void endStepPresentation();
    QTimer *m_stepPresentationTimer = nullptr;
    bool m_stepPresentationActive = false;
    bool m_useConfirmedPosition = false;
    struct StepControlImage {
        QPixmap surface;
        QRect geometry;
        bool restoreBackground;
    };
    QHash<QWidget *, StepControlImage> m_stepButtonImages;
    QVideoSink *m_connectedVideoSink = nullptr;
    QMetaObject::Connection m_videoFrameConnection;
    QWidget *m_videoWidget = nullptr;
    QFrame *m_videoPanel = nullptr;
    QWidget *m_playerStage = nullptr;
    QGridLayout *m_playerGrid = nullptr;
    QHBoxLayout *m_headerDock = nullptr;
    QHBoxLayout *m_transportDock = nullptr;
    QFrame *m_videoFrame = nullptr;
    QFrame *m_playerHeader = nullptr;
    QFrame *m_playerControls = nullptr;
    QLabel *m_playerTitle = nullptr;
    QLabel *m_playerWaitNotice = nullptr;
    QTimer *m_playerHideTimer = nullptr;
    QElapsedTimer m_playerControlsIdleClock;
    QElapsedTimer m_playerWaitClock;
    qint64 m_playerSourceIndexFrames = 0;
    QPoint m_playerCursorPosition;
    QPushButton *m_playerOpenButton = nullptr;
    bool m_playerControlsVisible = true;
    bool m_isChoosingVideo = false;
#ifdef VIDEOMAGIC_PLAYBACK_DIAGNOSTICS
    bool m_isolatingVisualInput = false;
#endif
    QFrame *m_headerFrame = nullptr;
    QSplitter *m_contentSplitter = nullptr;
    QScrollArea *m_toolsPanel = nullptr;
    AuroraSection *m_transcodeSection = nullptr;
    AuroraSection *m_exportSection = nullptr;
    AuroraSection *m_sequenceSection = nullptr;
    QWidget *m_pathArea = nullptr;
    QPushButton *m_focusPlaybackButton = nullptr;
    QPushButton *m_playbackFullScreenButton = nullptr;
    QPushButton *m_playerPngButton = nullptr;
#ifdef VIDEOMAGIC_LIBMPV_INDEXED
    QPushButton *m_pixelPointButton = nullptr;
#endif
    QList<int> m_toolSplitterSizes;
    QByteArray m_beforeFullScreenGeometry;
    Qt::WindowStates m_beforeFullScreenState;
    bool m_isFocusPlayback = false;
    bool m_focusBeforeFullScreen = false;
    bool m_changingDisplayMode = false;
    FrameStepDirection m_pendingPausedStep = FrameStepDirection::None;
    QPushButton *m_playButton = nullptr;
    QPushButton *m_pauseButton = nullptr;
    QPushButton *m_stopButton = nullptr;
    QPushButton *m_muteButton = nullptr;
    QPushButton *m_previousFrameButton = nullptr;
    QPushButton *m_nextFrameButton = nullptr;
    QPushButton *m_seekFrameButton = nullptr;
    QPushButton *m_exportFrameButton = nullptr;
    QPushButton *m_cancelExportButton = nullptr;
    QPushButton *m_setSequenceStartButton = nullptr;
    QPushButton *m_setSequenceEndButton = nullptr;
    QPushButton *m_exportRangeButton = nullptr;
    QPushButton *m_exportAllButton = nullptr;
    QPushButton *m_cancelSequenceExportButton = nullptr;
    QPushButton *m_selectSequenceVideoDirectoryButton = nullptr;
    QPushButton *m_selectSequenceVideoOutputButton = nullptr;
    QPushButton *m_createSequenceVideoButton = nullptr;
    QPushButton *m_cancelSequenceVideoButton = nullptr;
    QPushButton *m_selectTranscodeOutputButton = nullptr;
    QPushButton *m_startTranscodeButton = nullptr;
    QPushButton *m_cancelTranscodeButton = nullptr;
    QLineEdit *m_frameNumberEdit = nullptr;
    QLineEdit *m_sequenceStartEdit = nullptr;
    QLineEdit *m_sequenceEndEdit = nullptr;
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
    QProgressBar *m_sequenceExportProgressBar = nullptr;
    QLabel *m_sequenceExportCountLabel = nullptr;
    QLabel *m_sequenceExportCurrentFrameLabel = nullptr;
    QLabel *m_sequenceExportStatusLabel = nullptr;
    QLineEdit *m_sequenceExportPathEdit = nullptr;
    QLineEdit *m_sequenceVideoDirectoryEdit = nullptr;
    QLineEdit *m_sequenceVideoOutputEdit = nullptr;
    QProgressBar *m_sequenceVideoProgressBar = nullptr;
    QLabel *m_sequenceVideoCountLabel = nullptr;
    QLabel *m_sequenceVideoTimeLabel = nullptr;
    QLabel *m_sequenceVideoStatusLabel = nullptr;
    QLineEdit *m_sequenceVideoResultEdit = nullptr;
    QLineEdit *m_transcodeInputEdit = nullptr;
    QComboBox *m_transcodeFormatCombo = nullptr;
    QComboBox *m_transcodeResolutionCombo = nullptr;
    QComboBox *m_transcodeFrameRateCombo = nullptr;
    QDoubleSpinBox *m_transcodeCustomFpsSpin = nullptr;
    QLabel *m_transcodeSourceInfoLabel = nullptr;
    QLabel *m_transcodeEstimatedSizeLabel = nullptr;
    QLabel *m_transcodeFrameRateHintLabel = nullptr;
    QLineEdit *m_transcodeOutputEdit = nullptr;
    QProgressBar *m_transcodeProgressBar = nullptr;
    QLabel *m_transcodeFrameCountLabel = nullptr;
    QLabel *m_transcodeTimeLabel = nullptr;
    QLabel *m_transcodeStatusLabel = nullptr;
    QLineEdit *m_transcodeResultEdit = nullptr;
    QString m_currentVideoPath;
    QString m_activeExportVideoPath;
    QString m_activeExportOutputPath;
    QString m_activeSequenceExportVideoPath;
    QString m_activeSequenceExportOutputDirectory;
    QString m_selectedSequenceVideoDirectory;
    QString m_selectedSequenceVideoOutputPath;
    QString m_activeSequenceVideoDirectory;
    QString m_activeSequenceVideoOutputPath;
    QString m_selectedTranscodeOutputPath;
    VideoTranscodeRequest m_activeTranscodeRequest;
    MediaInfo m_mediaInfo;
    FrameIndex m_frameIndex;
    PlaybackTypes::PlaybackState m_playbackState = PlaybackTypes::StoppedState;
    PlaybackTypes::MediaStatus m_mediaStatus = PlaybackTypes::NoMedia;
    qint64 m_position = 0;
    qint64 m_duration = 0;
    qint64 m_lastIndexProgress = 0;
    qint64 m_currentUiFrameNumber = 0;
    qint64 m_activeSeekUiFrameNumber = 0;
    qint64 m_queuedSeekUiFrameNumber = 0;
    QString m_activeSeekVideoPath;
    FrameStepDirection m_frameStepDirection = FrameStepDirection::None;
    VideoFrameTimestampOrigin m_videoFrameTimestampOrigin =
        VideoFrameTimestampOrigin::Unknown;
    quint64 m_mediaGeneration = 0;
#ifdef VIDEOMAGIC_LIBMPV_INDEXED
    QFileDialog *m_pngDialog = nullptr;
    PixelPointDialog *m_pixelPointDialog = nullptr;
    quint64 m_pixelPointTicket = 0;
    quint64 m_pausedRestoreGenerationAfterCapture = 0;
    QSize m_pixelPointSourceSize;
    QFutureWatcher<QByteArray> *m_pngEncoder = nullptr;
    QJsonObject m_pngExpected;
    quint64 m_pngEpoch = 0;
    quint64 m_pngEncodeEpoch = 0;
    quint64 m_pngMediaGeneration = 0;
    quint64 m_pngTicket = 0;
    bool m_pngEncoding = false;
    bool m_pngReplaceAllowed = false;
#endif
    quint64 m_activeSeekMediaGeneration = 0;
    quint64 m_videoFrameSerial = 0;
    quint64 m_nextFrameSeekRequestId = 0;
    quint64 m_activeFrameSeekRequestId = 0;
    quint64 m_activeSeekFirstVideoFrameSerial = 0;
    qint64 m_activeSeekDeliveredStartTimeUs = -1;
    qint64 m_activeSeekDeliveredNormalizedTimeUs = -1;
    qint64 m_activeSeekDeliveredUiFrameNumber = 0;
    qint64 m_activeExportUiFrameNumber = 0;
    qint64 m_activeSequenceStartUiFrame = 0;
    qint64 m_activeSequenceEndUiFrame = 0;
    qint64 m_sequenceExportedCount = 0;
    qint64 m_sequenceExportTotalCount = 0;
    qint64 m_sequenceVideoEncodedFrames = 0;
    qint64 m_sequenceVideoTotalFrames = 0;
    qint64 m_sequenceVideoOutputTimeUs = 0;
    qint64 m_sequenceVideoTotalDurationUs = 0;
    qint64 m_transcodeProcessedFrames = 0;
    qint64 m_transcodeOutputTimeUs = 0;
    qint64 m_transcodeTotalDurationUs = 0;
    qint64 m_indexedFileSize = -1;
    qint64 m_indexedFileLastModifiedMs = -1;
    bool m_isSeeking = false;
    bool m_isTimePreview = false;
    bool m_pendingPreviewPng = false;
    bool m_isFrameSeekPending = false;
    bool m_isFrameSeekDecodePulse = false;
    bool m_isFrameSeekAudioSuppressed = false;
    bool m_hasFrameSeekPositionReached = false;
    bool m_hasFrameSeekTargetFrameDelivered = false;
    bool m_isDKeyPressed = false;
    bool m_isFKeyPressed = false;
    bool m_isFrameStepContinuous = false;
    bool m_hasMedia = false;
    bool m_hasMediaInfo = false;
    bool m_isBuildingFrameIndex = false;
    bool m_isExporting = false;
    bool m_isCancelingExport = false;
    bool m_isSequenceExporting = false;
    bool m_isCancelingSequenceExport = false;
    bool m_isCreatingSequenceVideo = false;
    bool m_isCancelingSequenceVideo = false;
    bool m_isTranscoding = false;
    bool m_isCancelingTranscode = false;
    bool m_hasIndexedFileInfo = false;
    bool m_isStyleLoaded = false;
    bool m_isMediaUiVerificationPending = false;
    bool m_isTranscodeUiVerificationPending = false;
    bool m_isFrameStepKeyVerificationPending = false;
    bool m_isFrameDeliveryVerificationPending = false;
    bool m_hasFrameDeliveryVerificationStarted = false;
    bool m_transcodeUiInitialStateValid = false;
    bool m_isPlaybackDiagnosticEnabled = false;
    float m_lastLoggedBufferProgress = -1.0F;
    qint64 m_probeDiagnosticStartMs = -1;
    qint64 m_indexDiagnosticStartMs = -1;
    qint64 m_lastDiagnosticPositionNs = -1;
    qint64 m_lastDiagnosticVideoFrameNs = -1;
#ifndef NDEBUG
    QVector<qint64> m_frameDeliveryVerificationTargets;
    qsizetype m_frameDeliveryVerificationIndex = 0;
    qint64 m_frameStepSeekSubmissionCount = 0;
    qint64 m_frameSeekPauseRequestCount = 0;
#endif
    QElapsedTimer m_playbackDiagnosticClock;
};
