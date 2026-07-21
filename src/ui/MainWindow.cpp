#include "ui/MainWindow.h"

#include "export/FrameExportService.h"
#include "export/FrameSequenceExportService.h"
#include "frame/FrameIndexService.h"
#include "media/MediaProbeService.h"
#include "player/VideoPlayerController.h"

#include <QApplication>
#include <QComboBox>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QIcon>
#include <QIntValidator>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QProgressBar>
#include <QPushButton>
#include <QRegularExpression>
#include <QRegularExpressionValidator>
#include <QScrollArea>
#include <QScrollBar>
#include <QSizePolicy>
#include <QSlider>
#include <QSplitter>
#include <QStringList>
#include <QTextStream>
#include <QTimer>
#include <QVBoxLayout>
#include <QVideoWidget>
#include <QVideoSink>
#include <QWidget>
#include <QDebug>
#include <QtGlobal>

#include <cstdio>
#include <limits>

namespace
{
constexpr int kProgressMaximum = 10000;
constexpr int kDefaultVolume = 100;
constexpr int kFrameSeekTimeoutMs = 1000;
constexpr qint64 kLargeSequenceExportThreshold = 500;

QString runtimeFfprobePath()
{
    return QDir(QCoreApplication::applicationDirPath())
        .filePath(QStringLiteral("tools/ffmpeg/bin/ffprobe.exe"));
}

QString runtimeFfmpegPath()
{
    return QDir(QCoreApplication::applicationDirPath())
        .filePath(QStringLiteral("tools/ffmpeg/bin/ffmpeg.exe"));
}

bool isDirectoryEmpty(const QString &directoryPath)
{
    return QDir(directoryPath)
        .entryList(QDir::AllEntries | QDir::NoDotAndDotDot)
        .isEmpty();
}

QString playbackStateText(QMediaPlayer::PlaybackState state)
{
    switch (state) {
    case QMediaPlayer::StoppedState:
        return QStringLiteral("Stopped");
    case QMediaPlayer::PlayingState:
        return QStringLiteral("Playing");
    case QMediaPlayer::PausedState:
        return QStringLiteral("Paused");
    }

    return QStringLiteral("Unknown");
}

QString mediaStatusText(QMediaPlayer::MediaStatus status)
{
    switch (status) {
    case QMediaPlayer::NoMedia:
        return QStringLiteral("NoMedia");
    case QMediaPlayer::LoadingMedia:
        return QStringLiteral("LoadingMedia");
    case QMediaPlayer::LoadedMedia:
        return QStringLiteral("LoadedMedia");
    case QMediaPlayer::StalledMedia:
        return QStringLiteral("StalledMedia");
    case QMediaPlayer::BufferingMedia:
        return QStringLiteral("BufferingMedia");
    case QMediaPlayer::BufferedMedia:
        return QStringLiteral("BufferedMedia");
    case QMediaPlayer::EndOfMedia:
        return QStringLiteral("EndOfMedia");
    case QMediaPlayer::InvalidMedia:
        return QStringLiteral("InvalidMedia");
    }

    return QStringLiteral("Unknown");
}
}

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent)
    , m_playerController(new VideoPlayerController(this))
    , m_mediaProbeService(new MediaProbeService(runtimeFfprobePath(), this))
    , m_frameIndexService(new FrameIndexService(runtimeFfprobePath(), this))
    , m_frameExportService(new FrameExportService(runtimeFfmpegPath(), this))
    , m_frameSequenceExportService(
          new FrameSequenceExportService(runtimeFfmpegPath(), this))
    , m_frameSeekTimeoutTimer(new QTimer(this))
{
    m_frameSeekTimeoutTimer->setSingleShot(true);
    connect(m_frameSeekTimeoutTimer,
            &QTimer::timeout,
            this,
            &MainWindow::handleFrameSeekTimeout);
    setupUi();
    m_isStyleLoaded = loadStyleSheet();
    setupIcons();
    connectUi();
    connectPlayerController();
    connectMediaProbeService();
    connectFrameIndexService();
    connectFrameExportService();
    connectFrameSequenceExportService();

    m_playerController->setVideoOutput(m_videoWidget);
    m_playerController->setVolume(m_volumeSlider->value());
    resetMediaInfo();
    resetFrameIndex();
    resetFrameExport();
    resetFrameSequenceExport();
    updatePlaybackControls();
    setupPlaybackDiagnostics();
    setupStartupVerification();
    setupMediaUiVerification();
}

MainWindow::~MainWindow()
{
    m_frameSequenceExportService->cancel();
    m_frameExportService->cancel();
    m_frameIndexService->cancel();
}

void MainWindow::openVideo()
{
    const QString videoPath = QFileDialog::getOpenFileName(
        this,
        tr("选择视频"),
        QString(),
        tr("视频文件 (*.mp4 *.mkv *.avi *.mov *.wmv *.m4v *.webm);;所有文件 (*.*)"));

    if (videoPath.isEmpty()) {
        return;
    }

    loadVideoFile(videoPath);
}

bool MainWindow::loadVideoFile(const QString &videoPath)
{
    const QFileInfo videoFile(videoPath);
    if (!videoFile.exists() || !videoFile.isFile() || !videoFile.isReadable()) {
        QMessageBox::warning(this, tr("无法打开视频"),
                             tr("所选文件不存在、不是普通文件或不可读。"));
        return false;
    }

    const QString absolutePath = videoFile.absoluteFilePath();
    m_frameSequenceExportService->cancel();
    resetFrameSequenceExport();
    m_frameExportService->cancel();
    resetFrameExport();
    m_frameIndexService->cancel();
    m_currentVideoPath = absolutePath;
    m_lastLoggedBufferProgress = -1.0F;
    m_probeDiagnosticStartMs = -1;
    m_indexDiagnosticStartMs = -1;
    m_lastDiagnosticPositionNs = -1;
    m_lastDiagnosticVideoFrameNs = -1;
    m_hasMedia = false;
    m_playbackState = QMediaPlayer::StoppedState;
    m_mediaStatus = QMediaPlayer::LoadingMedia;
    resetPlaybackInfo();
    resetMediaInfo();
    resetFrameIndex();
    m_isBuildingFrameIndex = true;
    setFrameIndexStatus(tr("正在建立帧索引"));
    updateFrameDisplays();
    m_pathEdit->setText(QDir::toNativeSeparators(absolutePath));
    setStatusText(tr("正在加载视频…"));
    updatePlaybackControls();
    m_playerController->loadVideo(absolutePath);
    m_mediaProbeService->probe(absolutePath);
    m_frameIndexService->buildIndex(absolutePath);
    return true;
}

void MainWindow::playVideo()
{
    if (!m_hasMedia
        || m_isFrameSeekPending
        || m_isSequenceExporting
        || m_frameSequenceExportService->isRunning()) {
        return;
    }

    logPlaybackDiagnostic(
        QStringLiteral("PLAY_REQUEST position_ms=%1 %2")
            .arg(m_position)
            .arg(playbackDiagnosticTaskState()));
    m_playerController->play();
}

void MainWindow::pauseVideo()
{
    if (!m_hasMedia || m_playbackState != QMediaPlayer::PlayingState) {
        return;
    }

    logPlaybackDiagnostic(
        QStringLiteral("PAUSE_REQUEST position_ms=%1 %2")
            .arg(m_position)
            .arg(playbackDiagnosticTaskState()));
    m_playerController->pause();
}

void MainWindow::stopVideo()
{
    if (!m_hasMedia) {
        return;
    }

    logPlaybackDiagnostic(
        QStringLiteral("STOP_REQUEST position_ms=%1 %2")
            .arg(m_position)
            .arg(playbackDiagnosticTaskState()));
    resetFrameSeekRequest();
    updatePlaybackControls();
    m_playerController->stop();
}

void MainWindow::seekToEnteredFrame()
{
    bool isFrameNumberValid = false;
    const qint64 uiFrameNumber = m_frameNumberEdit->text().toLongLong(
        &isFrameNumberValid);
    if (!isFrameNumberValid) {
        return;
    }

    seekToUiFrame(uiFrameNumber);
}

void MainWindow::seekToPreviousFrame()
{
    const qint64 internalFrameIndex = frameSeekReferenceInternalIndex();
    if (internalFrameIndex <= 0) {
        return;
    }

    seekToUiFrame(toUiFrameNumber(internalFrameIndex - 1));
}

void MainWindow::seekToNextFrame()
{
    const qint64 internalFrameIndex = frameSeekReferenceInternalIndex();
    const qint64 lastInternalFrameIndex =
        static_cast<qint64>(m_frameIndex.frameTimesUs.size()) - 1;
    if (internalFrameIndex < 0
        || internalFrameIndex >= lastInternalFrameIndex) {
        return;
    }

    seekToUiFrame(toUiFrameNumber(internalFrameIndex + 1));
}

void MainWindow::exportCurrentFrame()
{
    const qint64 uiFrameNumber = m_currentUiFrameNumber;
    if (!m_hasMedia
        || !hasUsableFrameIndex()
        || !isValidUiFrameNumber(uiFrameNumber, m_frameIndex)
        || m_isFrameSeekPending
        || m_isExporting
        || m_frameExportService->isRunning()
        || m_isSequenceExporting
        || m_frameSequenceExportService->isRunning()) {
        return;
    }

    if (hasIndexedFileChanged()) {
        invalidateChangedFrameIndex();
        return;
    }

    const QString pngFilter = tr("PNG 图片 (*.png)");
    const QString jpegFilter = tr("JPEG 图片 (*.jpg *.jpeg)");
    QString selectedFilter = pngFilter;
    QString outputPath = QFileDialog::getSaveFileName(
        this,
        tr("导出当前帧"),
        defaultExportPath(uiFrameNumber),
        tr("%1;;%2").arg(pngFilter, jpegFilter),
        &selectedFilter);
    if (outputPath.isEmpty()) {
        return;
    }

    outputPath = exportPathWithSuffix(outputPath,
                                      selectedFilter == jpegFilter);
    if (hasIndexedFileChanged()) {
        invalidateChangedFrameIndex();
        return;
    }

    if (m_playbackState == QMediaPlayer::PlayingState) {
        m_playerController->pause();
    }

    m_activeExportVideoPath = m_currentVideoPath;
    m_activeExportOutputPath = QFileInfo(outputPath).absoluteFilePath();
    m_activeExportUiFrameNumber = uiFrameNumber;
    m_isExporting = true;
    m_isCancelingExport = false;
    m_exportPathLabel->setText(QStringLiteral("—"));
    setExportStatus(tr("正在导出第%1帧…").arg(uiFrameNumber));
    updateExportControls();
    m_frameExportService->exportFrame(m_frameIndex,
                                      uiFrameNumber,
                                      m_activeExportOutputPath);
}

void MainWindow::cancelFrameExport()
{
    if (!m_isExporting
        || m_isCancelingExport
        || !m_frameExportService->isRunning()) {
        return;
    }

    m_isCancelingExport = true;
    setExportStatus(tr("正在取消导出…"));
    updateExportControls();
    m_frameExportService->cancel();
}

void MainWindow::setSequenceStartToCurrentFrame()
{
    if (!hasUsableFrameIndex()
        || !isValidUiFrameNumber(m_currentUiFrameNumber, m_frameIndex)) {
        return;
    }

    m_sequenceStartEdit->setText(QString::number(m_currentUiFrameNumber));
}

void MainWindow::setSequenceEndToCurrentFrame()
{
    if (!hasUsableFrameIndex()
        || !isValidUiFrameNumber(m_currentUiFrameNumber, m_frameIndex)) {
        return;
    }

    m_sequenceEndEdit->setText(QString::number(m_currentUiFrameNumber));
}

void MainWindow::exportFrameRange()
{
    qint64 startUiFrame = 0;
    qint64 endUiFrame = 0;
    QString errorMessage;
    if (!readFrameSequenceRange(&startUiFrame,
                                &endUiFrame,
                                &errorMessage)) {
        setFrameSequenceExportStatus(errorMessage);
        return;
    }

    startFrameSequenceExport(startUiFrame, endUiFrame);
}

void MainWindow::exportAllFrames()
{
    if (!hasUsableFrameIndex()) {
        return;
    }

    const qint64 endUiFrame = static_cast<qint64>(
        m_frameIndex.frameTimesUs.size());
    if (!isValidUiFrameNumber(1, m_frameIndex)
        || !isValidUiFrameNumber(endUiFrame, m_frameIndex)) {
        setFrameSequenceExportStatus(tr("已扫描帧范围无效。"));
        return;
    }

    m_sequenceStartEdit->setText(QStringLiteral("1"));
    m_sequenceEndEdit->setText(QString::number(endUiFrame));
    startFrameSequenceExport(1, endUiFrame);
}

void MainWindow::cancelFrameSequenceExport()
{
    if (!m_isSequenceExporting
        || m_isCancelingSequenceExport
        || !m_frameSequenceExportService->isRunning()) {
        return;
    }

    m_isCancelingSequenceExport = true;
    setFrameSequenceExportStatus(tr("正在取消连续帧导出……"));
    updateExportControls();
    m_frameSequenceExportService->cancel();
}

void MainWindow::handleMuteToggled(bool muted)
{
    m_playerController->setMuted(muted);
    m_muteButton->setText(muted ? tr("取消静音") : tr("静音"));
    m_muteButton->setIcon(loadIcon(
        muted ? QStringLiteral(":/icons/mute.svg")
              : QStringLiteral(":/icons/volume.svg")));
}

void MainWindow::handleVolumeChanged(int volume)
{
    m_playerController->setVolume(volume);
}

void MainWindow::handleProgressPressed()
{
    if (m_hasMedia
        && m_duration > 0
        && !m_isFrameSeekPending
        && !m_isSequenceExporting
        && !m_frameSequenceExportService->isRunning()) {
        m_isSeeking = true;
    }
}

void MainWindow::handleProgressMoved(int value)
{
    if (!m_isSeeking || m_duration <= 0) {
        return;
    }

    const qint64 previewPosition = positionFromSlider(value);
    updateTimeLabel(previewPosition);
    updateCurrentFrame(previewPosition);
}

void MainWindow::handleProgressReleased()
{
    if (!m_isSeeking) {
        return;
    }

    m_isSeeking = false;
    if (!m_hasMedia
        || m_duration <= 0
        || m_isFrameSeekPending
        || m_isSequenceExporting
        || m_frameSequenceExportService->isRunning()) {
        return;
    }

    m_position = positionFromSlider(m_progressSlider->value());
    updateTimeLabel(m_position);
    updateCurrentFrame(m_position);
    logPlaybackDiagnostic(
        QStringLiteral("SLIDER_SEEK target_ms=%1 playback_state=%2 %3")
            .arg(m_position)
            .arg(playbackStateText(m_playbackState))
            .arg(playbackDiagnosticTaskState()));
    m_playerController->setPosition(m_position);
}

void MainWindow::handlePositionChanged(qint64 position)
{
    m_position = qMax<qint64>(0, position);
    recordPlaybackPositionTiming(m_position);
    if (m_isSeeking) {
        return;
    }

    m_progressSlider->setValue(sliderFromPosition(m_position));
    updateTimeLabel(m_position);
    updateCurrentFrame(m_position);
    if (m_isFrameSeekPending
        && m_currentUiFrameNumber == m_activeSeekUiFrameNumber) {
        logPlaybackDiagnostic(
            QStringLiteral(
                "FRAME_SEEK_COMPLETE target_ui=%1 actual_ms=%2 mapped_ui=%3 %4")
                .arg(m_activeSeekUiFrameNumber)
                .arg(m_position)
                .arg(m_currentUiFrameNumber)
                .arg(playbackDiagnosticTaskState()));
        finishFrameSeekRequest();
    }
}

void MainWindow::handleDurationChanged(qint64 duration)
{
    m_duration = qMax<qint64>(0, duration);
    if (m_duration == 0) {
        m_progressSlider->setValue(0);
    }

    if (!m_isSeeking) {
        updateTimeLabel(m_position);
    }

    updatePlaybackControls();
    completeMediaUiVerification();
}

void MainWindow::handlePlaybackStateChanged(QMediaPlayer::PlaybackState state)
{
    m_playbackState = state;
    if (state == QMediaPlayer::PlayingState) {
        m_lastDiagnosticPositionNs = -1;
        m_lastDiagnosticVideoFrameNs = -1;
    }
    logPlaybackDiagnostic(
        QStringLiteral("PLAYBACK_STATE state=%1 position_ms=%2 %3")
            .arg(playbackStateText(state))
            .arg(m_position)
            .arg(playbackDiagnosticTaskState()));
    updatePlaybackControls();

    if (m_isSequenceExporting
        || m_frameSequenceExportService->isRunning()) {
        setStatusText(tr("连续帧导出期间已暂停播放，以减少性能占用。"));
        return;
    }

    if (!m_hasMedia) {
        return;
    }

    if (m_mediaStatus == QMediaPlayer::EndOfMedia) {
        setStatusText(tr("播放结束"));
        return;
    }

    switch (state) {
    case QMediaPlayer::PlayingState:
        setStatusText(tr("正在播放"));
        break;
    case QMediaPlayer::PausedState:
        setStatusText(tr("已暂停"));
        break;
    case QMediaPlayer::StoppedState:
        setStatusText(tr("已停止"));
        break;
    }
}

void MainWindow::handleMediaStatusChanged(QMediaPlayer::MediaStatus status)
{
    m_mediaStatus = status;
    logPlaybackDiagnostic(
        QStringLiteral("MEDIA_STATUS status=%1 position_ms=%2 %3")
            .arg(mediaStatusText(status))
            .arg(m_position)
            .arg(playbackDiagnosticTaskState()));

    switch (status) {
    case QMediaPlayer::NoMedia:
        m_hasMedia = false;
        setStatusText(tr("未加载视频"));
        break;
    case QMediaPlayer::LoadingMedia:
        m_hasMedia = false;
        setStatusText(tr("正在加载视频…"));
        break;
    case QMediaPlayer::LoadedMedia:
        m_hasMedia = true;
        setStatusText(tr("视频已加载"));
        break;
    case QMediaPlayer::StalledMedia:
        m_hasMedia = true;
        setStatusText(tr("播放暂时停滞"));
        break;
    case QMediaPlayer::BufferingMedia:
        m_hasMedia = true;
        setStatusText(tr("正在缓冲…"));
        break;
    case QMediaPlayer::BufferedMedia:
        m_hasMedia = true;
        setStatusText(tr("缓冲完成"));
        break;
    case QMediaPlayer::EndOfMedia:
        m_hasMedia = true;
        setStatusText(tr("播放结束"));
        updateCurrentFrame(std::numeric_limits<qint64>::max() / 1000);
        break;
    case QMediaPlayer::InvalidMedia:
        m_hasMedia = false;
        m_isSeeking = false;
        resetFrameSeekRequest();
        setStatusText(tr("无法加载所选视频"));
        break;
    }

    updatePlaybackControls();
    if (m_isSequenceExporting
        || m_frameSequenceExportService->isRunning()) {
        setStatusText(tr("连续帧导出期间已暂停播放，以减少性能占用。"));
    }
    completeMediaUiVerification();
}

void MainWindow::handleBufferProgressChanged(float progress)
{
#ifdef VIDEOMAGIC_PLAYBACK_DIAGNOSTICS
    if (!m_isPlaybackDiagnosticEnabled) {
        return;
    }

    const float boundedProgress = qBound(0.0F, progress, 1.0F);
    const float change = m_lastLoggedBufferProgress < 0.0F
        ? 1.0F
        : qAbs(boundedProgress - m_lastLoggedBufferProgress);
    const bool isNewBoundary = (qFuzzyIsNull(boundedProgress)
                                || qFuzzyCompare(boundedProgress, 1.0F))
        && !qFuzzyCompare(boundedProgress + 1.0F,
                          m_lastLoggedBufferProgress + 1.0F);
    if (m_lastLoggedBufferProgress >= 0.0F
        && change < 0.1F
        && !isNewBoundary) {
        return;
    }

    m_lastLoggedBufferProgress = boundedProgress;
    logPlaybackDiagnostic(
        QStringLiteral("BUFFER_PROGRESS value=%1 position_ms=%2 %3")
            .arg(boundedProgress, 0, 'f', 2)
            .arg(m_position)
            .arg(playbackDiagnosticTaskState()));
#else
    Q_UNUSED(progress);
#endif
}

void MainWindow::handleMediaError(QMediaPlayer::Error error, const QString &errorMessage)
{
    logPlaybackDiagnostic(
        QStringLiteral("MEDIA_ERROR code=%1 message=%2 %3")
            .arg(static_cast<int>(error))
            .arg(errorMessage)
            .arg(playbackDiagnosticTaskState()));
    m_hasMedia = false;
    m_isSeeking = false;
    resetFrameSeekRequest();
    updatePlaybackControls();

    const QString message = errorMessage.isEmpty()
        ? tr("媒体播放发生错误，错误代码：%1").arg(static_cast<int>(error))
        : errorMessage;
    setStatusText(message);
    QMessageBox::warning(this, tr("播放错误"), message);
}

void MainWindow::handleProbeStarted(const QString &videoPath)
{
    if (videoPath != m_currentVideoPath) {
        return;
    }

    m_probeDiagnosticStartMs = playbackDiagnosticElapsedMs();
    logPlaybackDiagnostic(
        QStringLiteral("MEDIA_PROBE_START path=%1 %2")
            .arg(videoPath, playbackDiagnosticTaskState()));
    setMediaInfoStatus(tr("正在读取媒体信息…"));
}

void MainWindow::handleProbeSucceeded(const MediaInfo &mediaInfo)
{
    if (mediaInfo.filePath != m_currentVideoPath) {
        return;
    }

    const qint64 probeElapsedMs = m_probeDiagnosticStartMs >= 0
        ? playbackDiagnosticElapsedMs() - m_probeDiagnosticStartMs
        : -1;
    logPlaybackDiagnostic(
        QStringLiteral("MEDIA_PROBE_END result=success elapsed_ms=%1 path=%2 %3")
            .arg(probeElapsedMs)
            .arg(mediaInfo.filePath, playbackDiagnosticTaskState()));
    m_probeDiagnosticStartMs = -1;
    m_mediaInfo = mediaInfo;
    m_hasMediaInfo = true;
    updateMediaInfo(m_mediaInfo);
    setMediaInfoStatus(tr("媒体信息读取完成"));
    completeMediaUiVerification();
}

void MainWindow::handleProbeFailed(const QString &videoPath, const QString &message)
{
    if (videoPath != m_currentVideoPath) {
        return;
    }

    const qint64 probeElapsedMs = m_probeDiagnosticStartMs >= 0
        ? playbackDiagnosticElapsedMs() - m_probeDiagnosticStartMs
        : -1;
    logPlaybackDiagnostic(
        QStringLiteral("MEDIA_PROBE_END result=failed elapsed_ms=%1 path=%2 message=%3 %4")
            .arg(probeElapsedMs)
            .arg(videoPath)
            .arg(message)
            .arg(playbackDiagnosticTaskState()));
    m_probeDiagnosticStartMs = -1;
    m_hasMediaInfo = false;
    setMediaInfoStatus(tr("媒体信息读取失败：%1").arg(message));
    updateFrameDisplays();

#ifndef NDEBUG
    if (m_isMediaUiVerificationPending) {
        m_isMediaUiVerificationPending = false;
        m_frameIndexService->cancel();
        QTextStream errorOutput(stderr);
        errorOutput << "MEDIA_UI_RESULT=failure\n"
                    << "ERROR=" << message << '\n';
        errorOutput.flush();
        QCoreApplication::exit(1);
    }
#endif
}

void MainWindow::handleProbeCanceled(const QString &videoPath)
{
    if (videoPath != m_currentVideoPath) {
        return;
    }

    const qint64 probeElapsedMs = m_probeDiagnosticStartMs >= 0
        ? playbackDiagnosticElapsedMs() - m_probeDiagnosticStartMs
        : -1;
    logPlaybackDiagnostic(
        QStringLiteral("MEDIA_PROBE_END result=canceled elapsed_ms=%1 path=%2 %3")
            .arg(probeElapsedMs)
            .arg(videoPath, playbackDiagnosticTaskState()));
    m_probeDiagnosticStartMs = -1;
    setMediaInfoStatus(tr("媒体信息读取已取消"));
}

void MainWindow::handleIndexStarted(const QString &videoPath)
{
    if (videoPath != m_currentVideoPath) {
        return;
    }

    m_indexDiagnosticStartMs = playbackDiagnosticElapsedMs();
    logPlaybackDiagnostic(
        QStringLiteral("FRAME_INDEX_START path=%1 %2")
            .arg(videoPath, playbackDiagnosticTaskState()));
    m_isBuildingFrameIndex = true;
    m_lastIndexProgress = 0;
    resetFrameSequenceRange();
    setFrameIndexStatus(tr("正在建立帧索引"));
    updateFrameDisplays();
}

void MainWindow::handleIndexProgress(const QString &videoPath,
                                     qint64 parsedFrameCount)
{
    if (videoPath != m_currentVideoPath || !m_isBuildingFrameIndex) {
        return;
    }

    m_lastIndexProgress = qMax<qint64>(0, parsedFrameCount);
    setFrameIndexStatus(
        tr("正在建立帧索引 · 已解析 %1 帧").arg(m_lastIndexProgress));
    updateFrameDisplays();
}

void MainWindow::handleIndexSucceeded(const FrameIndex &frameIndex)
{
    if (frameIndex.filePath != m_currentVideoPath) {
        return;
    }

    const qint64 indexElapsedMs = m_indexDiagnosticStartMs >= 0
        ? playbackDiagnosticElapsedMs() - m_indexDiagnosticStartMs
        : -1;
    logPlaybackDiagnostic(
        QStringLiteral("FRAME_INDEX_END result=success elapsed_ms=%1 frames=%2 path=%3 %4")
            .arg(indexElapsedMs)
            .arg(frameIndex.frameTimesUs.size())
            .arg(frameIndex.filePath, playbackDiagnosticTaskState()));
    m_indexDiagnosticStartMs = -1;
    m_isBuildingFrameIndex = false;
    if (!frameIndex.isComplete || frameIndex.frameTimesUs.isEmpty()) {
        handleIndexFailed(frameIndex.filePath, tr("索引不完整。"));
        return;
    }

    m_frameIndex = frameIndex;
    recordIndexedFileInfo();
    m_lastIndexProgress = frameIndex.frameTimesUs.size();
    m_frameNumberValidator->setRange(
        1, static_cast<int>(qMin<qint64>(
               m_lastIndexProgress,
               std::numeric_limits<int>::max())));
    m_frameNumberEdit->setPlaceholderText(
        tr("1～%1").arg(m_lastIndexProgress));
    m_sequenceStartEdit->setPlaceholderText(
        tr("1～%1").arg(m_lastIndexProgress));
    m_sequenceEndEdit->setPlaceholderText(
        tr("1～%1").arg(m_lastIndexProgress));
    m_sequenceStartEdit->setText(QStringLiteral("1"));
    m_sequenceEndEdit->setText(QString::number(m_lastIndexProgress));
    setFrameIndexStatus(
        tr("帧索引建立完成 · 已扫描 %1 帧").arg(m_lastIndexProgress));
    updateFrameDisplays();
    completeMediaUiVerification();
}

void MainWindow::handleIndexFailed(const QString &videoPath,
                                   const QString &message)
{
    if (videoPath != m_currentVideoPath) {
        return;
    }

    const qint64 indexElapsedMs = m_indexDiagnosticStartMs >= 0
        ? playbackDiagnosticElapsedMs() - m_indexDiagnosticStartMs
        : -1;
    logPlaybackDiagnostic(
        QStringLiteral("FRAME_INDEX_END result=failed elapsed_ms=%1 path=%2 message=%3 %4")
            .arg(indexElapsedMs)
            .arg(videoPath)
            .arg(message)
            .arg(playbackDiagnosticTaskState()));
    m_indexDiagnosticStartMs = -1;
    m_isBuildingFrameIndex = false;
    resetFrameSeekRequest();
    m_frameIndex = FrameIndex{};
    clearIndexedFileInfo();
    resetFrameSequenceRange();
    setFrameIndexStatus(tr("帧索引建立失败：%1").arg(message));
    updateFrameDisplays();

#ifndef NDEBUG
    if (m_isMediaUiVerificationPending) {
        m_isMediaUiVerificationPending = false;
        m_mediaProbeService->cancel();
        QTextStream errorOutput(stderr);
        errorOutput << "MEDIA_UI_RESULT=failure\n"
                    << "ERROR=" << message << '\n';
        errorOutput.flush();
        QCoreApplication::exit(1);
    }
#endif
}

void MainWindow::handleIndexCanceled(const QString &videoPath)
{
    if (videoPath != m_currentVideoPath) {
        return;
    }

    const qint64 indexElapsedMs = m_indexDiagnosticStartMs >= 0
        ? playbackDiagnosticElapsedMs() - m_indexDiagnosticStartMs
        : -1;
    logPlaybackDiagnostic(
        QStringLiteral("FRAME_INDEX_END result=canceled elapsed_ms=%1 path=%2 %3")
            .arg(indexElapsedMs)
            .arg(videoPath, playbackDiagnosticTaskState()));
    m_indexDiagnosticStartMs = -1;
    m_isBuildingFrameIndex = false;
    resetFrameSeekRequest();
    m_frameIndex = FrameIndex{};
    clearIndexedFileInfo();
    resetFrameSequenceRange();
    setFrameIndexStatus(tr("帧索引建立已取消"));
    updateFrameDisplays();
}

void MainWindow::handleExportStarted(const QString &videoPath,
                                     qint64 uiFrameNumber,
                                     const QString &outputPath)
{
    if (!isCurrentExportTask(videoPath, uiFrameNumber, outputPath)) {
        updateExportControls();
        return;
    }

    logPlaybackDiagnostic(
        QStringLiteral("FRAME_EXPORT_START ui=%1 path=%2 %3")
            .arg(uiFrameNumber)
            .arg(videoPath, playbackDiagnosticTaskState()));
    setExportStatus(tr("正在导出第%1帧…").arg(uiFrameNumber));
}

void MainWindow::handleExportSucceeded(const QString &videoPath,
                                       qint64 uiFrameNumber,
                                       const QString &outputPath)
{
    if (!isCurrentExportTask(videoPath, uiFrameNumber, outputPath)) {
        updateExportControls();
        return;
    }

    logPlaybackDiagnostic(
        QStringLiteral("FRAME_EXPORT_END result=success ui=%1 path=%2 %3")
            .arg(uiFrameNumber)
            .arg(videoPath, playbackDiagnosticTaskState()));
    setExportStatus(tr("第%1帧导出成功。").arg(uiFrameNumber));
    m_exportPathLabel->setText(QDir::toNativeSeparators(outputPath));
    m_exportPathLabel->setToolTip(QDir::toNativeSeparators(outputPath));
    finishFrameExportTask();
}

void MainWindow::handleExportFailed(const QString &videoPath,
                                    qint64 uiFrameNumber,
                                    const QString &message)
{
    if (!m_isExporting
        || videoPath != m_activeExportVideoPath
        || uiFrameNumber != m_activeExportUiFrameNumber
        || m_activeExportOutputPath.isEmpty()) {
        updateExportControls();
        return;
    }

    logPlaybackDiagnostic(
        QStringLiteral("FRAME_EXPORT_END result=failed ui=%1 path=%2 message=%3 %4")
            .arg(uiFrameNumber)
            .arg(videoPath)
            .arg(message)
            .arg(playbackDiagnosticTaskState()));
    setExportStatus(tr("第%1帧导出失败：%2")
                        .arg(uiFrameNumber)
                        .arg(message));
    m_exportPathLabel->setText(QStringLiteral("—"));
    m_exportPathLabel->setToolTip(QString());
    finishFrameExportTask();
}

void MainWindow::handleExportCanceled(const QString &videoPath,
                                      qint64 uiFrameNumber)
{
    if (!m_isExporting
        || !m_isCancelingExport
        || videoPath != m_activeExportVideoPath
        || uiFrameNumber != m_activeExportUiFrameNumber
        || m_activeExportOutputPath.isEmpty()) {
        updateExportControls();
        return;
    }

    logPlaybackDiagnostic(
        QStringLiteral("FRAME_EXPORT_END result=canceled ui=%1 path=%2 %3")
            .arg(uiFrameNumber)
            .arg(videoPath, playbackDiagnosticTaskState()));
    setExportStatus(tr("已取消导出。"));
    m_exportPathLabel->setText(QStringLiteral("—"));
    m_exportPathLabel->setToolTip(QString());
    finishFrameExportTask();
}

void MainWindow::handleSequenceExportStarted(
    const QString &videoPath,
    qint64 startUiFrame,
    qint64 endUiFrame,
    const QString &outputDirectory)
{
    if (!isCurrentFrameSequenceExportTask(videoPath,
                                          startUiFrame,
                                          endUiFrame,
                                          outputDirectory)) {
        updatePlaybackControls();
        return;
    }

    logPlaybackDiagnostic(
        QStringLiteral("SEQUENCE_EXPORT_START range=%1-%2 path=%3 %4")
            .arg(startUiFrame)
            .arg(endUiFrame)
            .arg(videoPath, playbackDiagnosticTaskState()));
    setStatusText(tr("连续帧导出期间已暂停播放，以减少性能占用。"));
    setFrameSequenceExportStatus(
        tr("正在导出第%1帧……").arg(startUiFrame));
}

void MainWindow::handleSequenceExportProgress(qint64 exportedCount,
                                              qint64 totalCount,
                                              qint64 currentUiFrame)
{
    if (!m_isSequenceExporting
        || m_isCancelingSequenceExport
        || !m_frameSequenceExportService->isRunning()
        || totalCount <= 0
        || totalCount != m_sequenceExportTotalCount) {
        return;
    }

    const qint64 safeExportedCount = qBound<qint64>(
        0, exportedCount, totalCount);
    const qint64 safeCurrentUiFrame = qBound<qint64>(
        m_activeSequenceStartUiFrame,
        currentUiFrame,
        m_activeSequenceEndUiFrame);
    const int percentage = static_cast<int>(
        static_cast<long double>(safeExportedCount) * 100.0L
        / static_cast<long double>(totalCount));

    m_sequenceExportedCount = safeExportedCount;
    m_sequenceExportProgressBar->setValue(qBound(0, percentage, 100));
    m_sequenceExportCountLabel->setText(
        tr("已导出：%1 / %2").arg(safeExportedCount).arg(totalCount));
    m_sequenceExportCurrentFrameLabel->setText(
        tr("当前帧：%1").arg(safeCurrentUiFrame));
    setFrameSequenceExportStatus(
        tr("正在导出第%1帧……").arg(safeCurrentUiFrame));
}

void MainWindow::handleSequenceExportSucceeded(
    const QString &videoPath,
    qint64 startUiFrame,
    qint64 endUiFrame,
    const QString &outputDirectory)
{
    if (!isCurrentFrameSequenceExportTask(videoPath,
                                          startUiFrame,
                                          endUiFrame,
                                          outputDirectory)) {
        updatePlaybackControls();
        return;
    }

    logPlaybackDiagnostic(
        QStringLiteral("SEQUENCE_EXPORT_END result=success range=%1-%2 path=%3 %4")
            .arg(startUiFrame)
            .arg(endUiFrame)
            .arg(videoPath, playbackDiagnosticTaskState()));
    m_sequenceExportedCount = m_sequenceExportTotalCount;
    m_sequenceExportProgressBar->setValue(100);
    m_sequenceExportCountLabel->setText(
        tr("已导出：%1 / %1").arg(m_sequenceExportTotalCount));
    m_sequenceExportCurrentFrameLabel->setText(
        tr("当前帧：%1").arg(endUiFrame));
    setFrameSequenceExportStatus(
        tr("已成功导出%1张PNG图片。").arg(m_sequenceExportTotalCount));
    setStatusText(tr("连续帧导出完成，播放保持暂停。"));
    const QString nativeOutputDirectory = QDir::toNativeSeparators(
        outputDirectory);
    m_sequenceExportPathEdit->setText(nativeOutputDirectory);
    m_sequenceExportPathEdit->setToolTip(nativeOutputDirectory);
    finishFrameSequenceExportTask();
}

void MainWindow::handleSequenceExportFailed(const QString &videoPath,
                                            qint64 startUiFrame,
                                            qint64 endUiFrame,
                                            const QString &message)
{
    if (!isCurrentFrameSequenceExportTask(videoPath,
                                          startUiFrame,
                                          endUiFrame)) {
        updatePlaybackControls();
        return;
    }

    logPlaybackDiagnostic(
        QStringLiteral("SEQUENCE_EXPORT_END result=failed range=%1-%2 path=%3 message=%4 %5")
            .arg(startUiFrame)
            .arg(endUiFrame)
            .arg(videoPath)
            .arg(message)
            .arg(playbackDiagnosticTaskState()));
    setFrameSequenceExportStatus(
        tr("连续帧导出失败：%1").arg(message));
    setStatusText(tr("连续帧导出已结束，播放保持暂停。"));
    m_sequenceExportPathEdit->clear();
    m_sequenceExportPathEdit->setToolTip(QString());
    finishFrameSequenceExportTask();
}

void MainWindow::handleSequenceExportCanceled(const QString &videoPath,
                                              qint64 startUiFrame,
                                              qint64 endUiFrame)
{
    if (!m_isCancelingSequenceExport
        || !isCurrentFrameSequenceExportTask(videoPath,
                                              startUiFrame,
                                              endUiFrame)) {
        updatePlaybackControls();
        return;
    }

    logPlaybackDiagnostic(
        QStringLiteral("SEQUENCE_EXPORT_END result=canceled range=%1-%2 path=%3 %4")
            .arg(startUiFrame)
            .arg(endUiFrame)
            .arg(videoPath, playbackDiagnosticTaskState()));
    setFrameSequenceExportStatus(tr("连续帧导出已取消。"));
    setStatusText(tr("连续帧导出已取消，播放保持暂停。"));
    m_sequenceExportPathEdit->clear();
    m_sequenceExportPathEdit->setToolTip(QString());
    finishFrameSequenceExportTask();
}

void MainWindow::handleFrameSeekTimeout()
{
    if (!m_isFrameSeekPending) {
        return;
    }

    logPlaybackDiagnostic(
        QStringLiteral(
            "FRAME_SEEK_TIMEOUT active_ui=%1 queued_ui=%2 actual_ms=%3 mapped_ui=%4 %5")
            .arg(m_activeSeekUiFrameNumber)
            .arg(m_queuedSeekUiFrameNumber)
            .arg(m_position)
            .arg(m_currentUiFrameNumber)
            .arg(playbackDiagnosticTaskState()));
    finishFrameSeekRequest();
}

QString MainWindow::formatTime(qint64 milliseconds)
{
    const qint64 totalSeconds = qMax<qint64>(0, milliseconds) / 1000;
    const qint64 hours = totalSeconds / 3600;
    const qint64 minutes = (totalSeconds % 3600) / 60;
    const qint64 seconds = totalSeconds % 60;

    if (hours > 0) {
        return QStringLiteral("%1:%2:%3")
            .arg(hours, 2, 10, QLatin1Char('0'))
            .arg(minutes, 2, 10, QLatin1Char('0'))
            .arg(seconds, 2, 10, QLatin1Char('0'));
    }

    return QStringLiteral("%1:%2")
        .arg(minutes, 2, 10, QLatin1Char('0'))
        .arg(seconds, 2, 10, QLatin1Char('0'));
}

QString MainWindow::formatFps(double fps)
{
    return fps > 0.0
        ? tr("%1 FPS").arg(fps, 0, 'f', 2)
        : tr("未知");
}

QString MainWindow::formatBitRate(qint64 bitRate)
{
    if (bitRate <= 0) {
        return tr("未知");
    }

    if (bitRate >= 1000000) {
        return tr("%1 Mbps").arg(static_cast<double>(bitRate) / 1000000.0,
                                  0, 'f', 2);
    }

    if (bitRate >= 1000) {
        return tr("%1 kbps").arg(static_cast<double>(bitRate) / 1000.0,
                                  0, 'f', 2);
    }

    return tr("%1 bit/s").arg(bitRate);
}

QString MainWindow::formatFrameCount(qint64 frameCount, FrameCountSource source)
{
    if (frameCount <= 0 || source == FrameCountSource::Unknown) {
        return tr("未知");
    }

    switch (source) {
    case FrameCountSource::Reported:
        return tr("%1（媒体报告）").arg(frameCount);
    case FrameCountSource::Estimated:
        return tr("约%1（估算）").arg(frameCount);
    case FrameCountSource::Scanned:
        return tr("%1（已扫描）").arg(frameCount);
    case FrameCountSource::Unknown:
        break;
    }

    return tr("未知");
}

QString MainWindow::valueOrUnknown(const QString &value)
{
    return value.isEmpty() ? tr("未知") : value;
}

QString MainWindow::exportPathWithSuffix(const QString &outputPath,
                                         bool isJpegSelected)
{
    if (!QFileInfo(outputPath).suffix().isEmpty()) {
        return outputPath;
    }

    return outputPath
        + (isJpegSelected ? QStringLiteral(".jpg")
                          : QStringLiteral(".png"));
}

void MainWindow::setupUi()
{
    setWindowTitle(tr("视频播放与转码工具 - VideoMagic"));
    setMinimumSize(920, 600);
    resize(1320, 820);

    auto *centralWidget = new QWidget(this);
    centralWidget->setObjectName(QStringLiteral("centralWidget"));
    auto *rootLayout = new QVBoxLayout(centralWidget);
    rootLayout->setContentsMargins(12, 12, 12, 12);
    rootLayout->setSpacing(12);

    auto *contentSplitter = new QSplitter(Qt::Horizontal, centralWidget);
    contentSplitter->setObjectName(QStringLiteral("contentSplitter"));
    contentSplitter->setChildrenCollapsible(false);
    contentSplitter->addWidget(createVideoPanel(contentSplitter));
    contentSplitter->addWidget(createSidePanel(contentSplitter));
    contentSplitter->setStretchFactor(0, 3);
    contentSplitter->setStretchFactor(1, 1);
    contentSplitter->setSizes({880, 360});

    rootLayout->addWidget(createHeader(centralWidget));
    rootLayout->addWidget(contentSplitter, 1);

    setCentralWidget(centralWidget);
}

QFrame *MainWindow::createHeader(QWidget *parentWidget)
{
    auto *headerFrame = new QFrame(parentWidget);
    headerFrame->setObjectName(QStringLiteral("headerFrame"));
    auto *headerLayout = new QHBoxLayout(headerFrame);
    auto *titleLayout = new QVBoxLayout;
    headerLayout->setContentsMargins(16, 10, 16, 10);

    auto *titleLabel = new QLabel(tr("视频播放与转码工具"), headerFrame);
    titleLabel->setObjectName(QStringLiteral("titleLabel"));
    auto *subtitleLabel = new QLabel(
        tr("本地视频播放 · 逐帧时间索引与定位"), headerFrame);
    subtitleLabel->setObjectName(QStringLiteral("subtitleLabel"));
    auto *stageLabel = new QLabel(tr("阶段 4D"), headerFrame);
    stageLabel->setObjectName(QStringLiteral("headerBadge"));

    titleLayout->addWidget(titleLabel);
    titleLayout->addWidget(subtitleLabel);
    headerLayout->addLayout(titleLayout);
    headerLayout->addStretch();
    headerLayout->addWidget(stageLabel, 0, Qt::AlignVCenter);

    return headerFrame;
}

QFrame *MainWindow::createVideoPanel(QWidget *parentWidget)
{
    auto *videoPanel = new QFrame(parentWidget);
    videoPanel->setProperty("panel", true);
    videoPanel->setMinimumWidth(540);
    auto *panelLayout = new QVBoxLayout(videoPanel);
    panelLayout->setContentsMargins(14, 14, 14, 14);
    panelLayout->setSpacing(10);

    auto *titleLabel = new QLabel(tr("播放预览"), videoPanel);
    titleLabel->setProperty("role", QStringLiteral("sectionTitle"));
    panelLayout->addWidget(titleLabel);

    setupVideoArea(videoPanel, panelLayout);
    setupControlArea(videoPanel, panelLayout);
    setupFrameControlArea(videoPanel, panelLayout);
    setupPathArea(videoPanel, panelLayout);

    return videoPanel;
}

QScrollArea *MainWindow::createSidePanel(QWidget *parentWidget)
{
    auto *scrollArea = new QScrollArea(parentWidget);
    scrollArea->setObjectName(QStringLiteral("sideScrollArea"));
    scrollArea->setWidgetResizable(true);
    scrollArea->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scrollArea->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    scrollArea->setMinimumWidth(300);

    auto *sideContent = new QWidget(scrollArea);
    sideContent->setObjectName(QStringLiteral("sidePanelContent"));
    auto *sideLayout = new QVBoxLayout(sideContent);
    sideLayout->setContentsMargins(4, 0, 4, 0);
    sideLayout->setSpacing(10);
    sideLayout->addWidget(createInfoCard(sideContent));
    sideLayout->addWidget(createTranscodeCard(sideContent));
    sideLayout->addWidget(createExportCard(sideContent));
    sideLayout->addStretch();

    scrollArea->setWidget(sideContent);
    return scrollArea;
}

QFrame *MainWindow::createInfoCard(QWidget *parentWidget)
{
    auto *card = new QFrame(parentWidget);
    card->setProperty("card", true);
    auto *cardLayout = new QVBoxLayout(card);
    auto *infoLayout = new QGridLayout;
    cardLayout->setContentsMargins(12, 12, 12, 12);
    cardLayout->setSpacing(10);
    cardLayout->addWidget(
        createCardHeader(tr("视频信息"),
                         QStringLiteral(":/icons/info.svg"),
                         tr("已启用"),
                         card));

    m_containerFormatLabel = addInfoRow(infoLayout, 0, tr("文件格式"), card);
    m_videoCodecLabel = addInfoRow(infoLayout, 1, tr("视频编码"), card);
    m_audioCodecLabel = addInfoRow(infoLayout, 2, tr("音频编码"), card);
    m_resolutionLabel = addInfoRow(infoLayout, 3, tr("分辨率"), card);
    m_averageFpsLabel = addInfoRow(infoLayout, 4, tr("平均 FPS"), card);
    m_referenceFpsLabel = addInfoRow(infoLayout, 5, tr("参考帧率"), card);
    m_mediaDurationLabel = addInfoRow(infoLayout, 6, tr("时长"), card);
    m_overallBitRateLabel = addInfoRow(infoLayout, 7, tr("总体码率"), card);
    m_videoBitRateLabel = addInfoRow(infoLayout, 8, tr("视频码率"), card);
    m_audioBitRateLabel = addInfoRow(infoLayout, 9, tr("音频码率"), card);
    m_frameCountLabel = addInfoRow(infoLayout, 10, tr("总帧数"), card);
    infoLayout->setColumnStretch(1, 1);

    m_mediaInfoStatusLabel = new QLabel(tr("尚未读取媒体信息"), card);
    m_mediaInfoStatusLabel->setProperty("role", QStringLiteral("muted"));
    m_mediaInfoStatusLabel->setWordWrap(true);
    cardLayout->addLayout(infoLayout);
    cardLayout->addWidget(m_mediaInfoStatusLabel);
    return card;
}

QFrame *MainWindow::createTranscodeCard(QWidget *parentWidget)
{
    auto *card = new QFrame(parentWidget);
    card->setProperty("card", true);
    auto *cardLayout = new QVBoxLayout(card);
    auto *formLayout = new QFormLayout;
    cardLayout->setContentsMargins(12, 12, 12, 12);
    cardLayout->setSpacing(10);
    cardLayout->addWidget(
        createCardHeader(tr("转码设置"),
                         QStringLiteral(":/icons/convert.svg"),
                         tr("后续阶段"),
                         card));

    auto *formatCombo = new QComboBox(card);
    formatCombo->addItem(QStringLiteral("MP4 (H.264)"));
    formatCombo->setEnabled(false);
    auto *fpsCombo = new QComboBox(card);
    fpsCombo->addItems({tr("原始 FPS"), QStringLiteral("30"), QStringLiteral("60")});
    fpsCombo->setEnabled(false);
    auto *resolutionCombo = new QComboBox(card);
    resolutionCombo->addItems({tr("原始分辨率"), QStringLiteral("1920×1080"), QStringLiteral("3840×2160")});
    resolutionCombo->setEnabled(false);
    formLayout->addRow(tr("输出格式"), formatCombo);
    formLayout->addRow(tr("输出 FPS"), fpsCombo);
    formLayout->addRow(tr("输出分辨率"), resolutionCombo);

    auto *startButton = new QPushButton(tr("开始转码（后续阶段）"), card);
    startButton->setProperty("primary", true);
    startButton->setEnabled(false);
    cardLayout->addLayout(formLayout);
    cardLayout->addWidget(startButton);
    return card;
}

QFrame *MainWindow::createExportCard(QWidget *parentWidget)
{
    auto *card = new QFrame(parentWidget);
    card->setProperty("card", true);
    auto *cardLayout = new QVBoxLayout(card);
    cardLayout->setContentsMargins(12, 12, 12, 12);
    cardLayout->setSpacing(10);
    cardLayout->addWidget(
        createCardHeader(tr("帧导出"),
                         QStringLiteral(":/icons/export.svg"),
                         tr("单帧与连续帧"),
                         card));

    setupSingleFrameExportArea(card, cardLayout);

    auto *separator = new QFrame(card);
    separator->setObjectName(QStringLiteral("exportSeparator"));
    separator->setFrameShape(QFrame::HLine);
    cardLayout->addWidget(separator);

    setupFrameSequenceExportArea(card, cardLayout);
    return card;
}

void MainWindow::setupSingleFrameExportArea(QWidget *parentWidget,
                                            QVBoxLayout *cardLayout)
{
    auto *singleFrameTitle = new QLabel(tr("单帧导出"), parentWidget);
    singleFrameTitle->setProperty("role", QStringLiteral("subsectionTitle"));
    auto *singleFrameForm = new QFormLayout;
    m_exportFrameLabel = new QLabel(QStringLiteral("—"), parentWidget);
    m_exportFrameLabel->setProperty("role", QStringLiteral("value"));
    m_exportFrameLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    singleFrameForm->addRow(tr("当前待导出帧号"), m_exportFrameLabel);

    auto *singleFrameButtonLayout = new QHBoxLayout;
    m_exportFrameButton = new QPushButton(tr("导出当前帧"), parentWidget);
    m_exportFrameButton->setObjectName(QStringLiteral("exportFrameButton"));
    m_exportFrameButton->setProperty("primary", true);
    m_cancelExportButton = new QPushButton(tr("取消导出"), parentWidget);
    m_cancelExportButton->setObjectName(QStringLiteral("cancelExportButton"));
    singleFrameButtonLayout->addWidget(m_exportFrameButton, 1);
    singleFrameButtonLayout->addWidget(m_cancelExportButton);

    m_exportStatusLabel = new QLabel(tr("等待导出。"), parentWidget);
    m_exportStatusLabel->setProperty("role", QStringLiteral("muted"));
    m_exportStatusLabel->setTextFormat(Qt::PlainText);
    m_exportStatusLabel->setWordWrap(true);
    m_exportPathLabel = new QLabel(QStringLiteral("—"), parentWidget);
    m_exportPathLabel->setProperty("role", QStringLiteral("value"));
    m_exportPathLabel->setTextFormat(Qt::PlainText);
    m_exportPathLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_exportPathLabel->setWordWrap(true);

    cardLayout->addWidget(singleFrameTitle);
    cardLayout->addLayout(singleFrameForm);
    cardLayout->addLayout(singleFrameButtonLayout);
    cardLayout->addWidget(m_exportStatusLabel);
    cardLayout->addWidget(m_exportPathLabel);
}

void MainWindow::setupFrameSequenceExportArea(QWidget *parentWidget,
                                              QVBoxLayout *cardLayout)
{
    auto *sequenceTitle = new QLabel(tr("连续帧导出"), parentWidget);
    sequenceTitle->setProperty("role", QStringLiteral("subsectionTitle"));
    cardLayout->addWidget(sequenceTitle);

    const QRegularExpression positiveIntegerExpression(
        QStringLiteral("^[1-9][0-9]{0,18}$"));
    auto *rangeLayout = new QGridLayout;
    auto *startLabel = new QLabel(tr("起始帧"), parentWidget);
    startLabel->setProperty("role", QStringLiteral("muted"));
    m_sequenceStartEdit = new QLineEdit(parentWidget);
    m_sequenceStartEdit->setObjectName(QStringLiteral("sequenceStartEdit"));
    m_sequenceStartEdit->setAlignment(Qt::AlignCenter);
    m_sequenceStartEdit->setMaxLength(19);
    m_sequenceStartEdit->setValidator(
        new QRegularExpressionValidator(positiveIntegerExpression,
                                        m_sequenceStartEdit));
    m_setSequenceStartButton = new QPushButton(tr("当前帧"), parentWidget);

    auto *endLabel = new QLabel(tr("结束帧"), parentWidget);
    endLabel->setProperty("role", QStringLiteral("muted"));
    m_sequenceEndEdit = new QLineEdit(parentWidget);
    m_sequenceEndEdit->setObjectName(QStringLiteral("sequenceEndEdit"));
    m_sequenceEndEdit->setAlignment(Qt::AlignCenter);
    m_sequenceEndEdit->setMaxLength(19);
    m_sequenceEndEdit->setValidator(
        new QRegularExpressionValidator(positiveIntegerExpression,
                                        m_sequenceEndEdit));
    m_setSequenceEndButton = new QPushButton(tr("当前帧"), parentWidget);

    rangeLayout->addWidget(startLabel, 0, 0);
    rangeLayout->addWidget(m_sequenceStartEdit, 0, 1);
    rangeLayout->addWidget(m_setSequenceStartButton, 0, 2);
    rangeLayout->addWidget(endLabel, 1, 0);
    rangeLayout->addWidget(m_sequenceEndEdit, 1, 1);
    rangeLayout->addWidget(m_setSequenceEndButton, 1, 2);
    rangeLayout->setColumnStretch(1, 1);

    auto *sequenceButtonLayout = new QGridLayout;
    m_exportRangeButton = new QPushButton(tr("导出区间"), parentWidget);
    m_exportRangeButton->setProperty("primary", true);
    m_exportAllButton = new QPushButton(tr("导出全部"), parentWidget);
    m_cancelSequenceExportButton = new QPushButton(
        tr("取消连续导出"), parentWidget);
    sequenceButtonLayout->addWidget(m_exportRangeButton, 0, 0);
    sequenceButtonLayout->addWidget(m_exportAllButton, 0, 1);
    sequenceButtonLayout->addWidget(m_cancelSequenceExportButton, 1, 0, 1, 2);
    sequenceButtonLayout->setColumnStretch(0, 1);
    sequenceButtonLayout->setColumnStretch(1, 1);

    m_sequenceExportProgressBar = new QProgressBar(parentWidget);
    m_sequenceExportProgressBar->setObjectName(
        QStringLiteral("sequenceExportProgressBar"));
    m_sequenceExportProgressBar->setRange(0, 100);
    m_sequenceExportProgressBar->setValue(0);
    m_sequenceExportProgressBar->setFormat(QStringLiteral("%p%"));
    m_sequenceExportCountLabel = new QLabel(
        tr("已导出：0 / 0"), parentWidget);
    m_sequenceExportCountLabel->setProperty("role", QStringLiteral("muted"));
    m_sequenceExportCurrentFrameLabel = new QLabel(
        tr("当前帧：—"), parentWidget);
    m_sequenceExportCurrentFrameLabel->setProperty(
        "role", QStringLiteral("muted"));
    auto *sequenceProgressLayout = new QHBoxLayout;
    sequenceProgressLayout->addWidget(m_sequenceExportCountLabel);
    sequenceProgressLayout->addStretch();
    sequenceProgressLayout->addWidget(m_sequenceExportCurrentFrameLabel);

    m_sequenceExportStatusLabel = new QLabel(
        tr("等待连续帧导出。"), parentWidget);
    m_sequenceExportStatusLabel->setProperty("role", QStringLiteral("muted"));
    m_sequenceExportStatusLabel->setTextFormat(Qt::PlainText);
    m_sequenceExportStatusLabel->setWordWrap(true);
    m_sequenceExportPathEdit = new QLineEdit(parentWidget);
    m_sequenceExportPathEdit->setObjectName(
        QStringLiteral("sequenceExportPathEdit"));
    m_sequenceExportPathEdit->setReadOnly(true);
    m_sequenceExportPathEdit->setPlaceholderText(QStringLiteral("—"));

    cardLayout->addLayout(rangeLayout);
    cardLayout->addLayout(sequenceButtonLayout);
    cardLayout->addWidget(m_sequenceExportProgressBar);
    cardLayout->addLayout(sequenceProgressLayout);
    cardLayout->addWidget(m_sequenceExportStatusLabel);
    cardLayout->addWidget(m_sequenceExportPathEdit);
}

QWidget *MainWindow::createCardHeader(const QString &title,
                                      const QString &iconPath,
                                      const QString &badgeText,
                                      QWidget *parentWidget)
{
    auto *headerWidget = new QWidget(parentWidget);
    auto *headerLayout = new QHBoxLayout(headerWidget);
    headerLayout->setContentsMargins(0, 0, 0, 0);
    headerLayout->setSpacing(8);

    auto *iconLabel = new QLabel(headerWidget);
    iconLabel->setPixmap(loadIcon(iconPath).pixmap(20, 20));
    auto *titleLabel = new QLabel(title, headerWidget);
    titleLabel->setProperty("role", QStringLiteral("sectionTitle"));
    auto *badgeLabel = new QLabel(badgeText, headerWidget);
    badgeLabel->setProperty("role", QStringLiteral("futureBadge"));

    headerLayout->addWidget(iconLabel);
    headerLayout->addWidget(titleLabel);
    headerLayout->addStretch();
    headerLayout->addWidget(badgeLabel);
    return headerWidget;
}

QLabel *MainWindow::addInfoRow(QGridLayout *layout,
                               int row,
                               const QString &fieldName,
                               QWidget *parentWidget)
{
    auto *nameLabel = new QLabel(fieldName, parentWidget);
    nameLabel->setProperty("role", QStringLiteral("muted"));

    auto *valueLabel = new QLabel(QStringLiteral("—"), parentWidget);
    valueLabel->setProperty("role", QStringLiteral("value"));
    valueLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    valueLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    valueLabel->setWordWrap(true);

    layout->addWidget(nameLabel, row, 0, Qt::AlignTop);
    layout->addWidget(valueLabel, row, 1);
    return valueLabel;
}

void MainWindow::setupVideoArea(QWidget *parentWidget, QVBoxLayout *mainLayout)
{
    auto *videoFrame = new QFrame(parentWidget);
    videoFrame->setObjectName(QStringLiteral("videoFrame"));
    auto *videoLayout = new QVBoxLayout(videoFrame);
    videoLayout->setContentsMargins(1, 1, 1, 1);

    m_videoWidget = new QVideoWidget(videoFrame);
    m_videoWidget->setObjectName(QStringLiteral("videoWidget"));
    m_videoWidget->setMinimumSize(480, 270);
    m_videoWidget->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    videoLayout->addWidget(m_videoWidget);

    m_progressSlider = new QSlider(Qt::Horizontal, parentWidget);
    m_progressSlider->setObjectName(QStringLiteral("progressSlider"));
    m_progressSlider->setRange(0, kProgressMaximum);

    m_timeLabel = new QLabel(QStringLiteral("00:00 / 00:00"), parentWidget);
    m_timeLabel->setObjectName(QStringLiteral("timeLabel"));
    auto *frameTitleLabel = new QLabel(tr("当前帧 / 总帧数"), parentWidget);
    frameTitleLabel->setProperty("role", QStringLiteral("muted"));
    m_framePositionLabel = new QLabel(QStringLiteral("— / —"), parentWidget);
    m_framePositionLabel->setObjectName(QStringLiteral("framePositionLabel"));

    auto *playbackInfoLayout = new QHBoxLayout;
    playbackInfoLayout->addWidget(frameTitleLabel);
    playbackInfoLayout->addWidget(m_framePositionLabel);
    playbackInfoLayout->addStretch();
    playbackInfoLayout->addWidget(m_timeLabel);

    mainLayout->addWidget(videoFrame, 1);
    mainLayout->addLayout(playbackInfoLayout);
    mainLayout->addWidget(m_progressSlider);
}

void MainWindow::setupControlArea(QWidget *parentWidget, QVBoxLayout *mainLayout)
{
    auto *controlLayout = new QHBoxLayout;

    m_playButton = new QPushButton(tr("播放"), parentWidget);
    m_playButton->setObjectName(QStringLiteral("playButton"));
    m_playButton->setProperty("primary", true);
    m_pauseButton = new QPushButton(tr("暂停"), parentWidget);
    m_pauseButton->setObjectName(QStringLiteral("pauseButton"));
    m_stopButton = new QPushButton(tr("停止"), parentWidget);
    m_stopButton->setObjectName(QStringLiteral("stopButton"));
    m_muteButton = new QPushButton(tr("静音"), parentWidget);
    m_muteButton->setObjectName(QStringLiteral("muteButton"));
    m_muteButton->setCheckable(true);

    auto *volumeLabel = new QLabel(tr("音量"), parentWidget);
    m_volumeSlider = new QSlider(Qt::Horizontal, parentWidget);
    m_volumeSlider->setObjectName(QStringLiteral("volumeSlider"));
    m_volumeSlider->setRange(0, 100);
    m_volumeSlider->setValue(kDefaultVolume);
    m_volumeSlider->setMaximumWidth(180);

    controlLayout->addWidget(m_playButton);
    controlLayout->addWidget(m_pauseButton);
    controlLayout->addWidget(m_stopButton);
    controlLayout->addSpacing(16);
    controlLayout->addWidget(m_muteButton);
    controlLayout->addWidget(volumeLabel);
    controlLayout->addWidget(m_volumeSlider);
    controlLayout->addStretch();

    mainLayout->addLayout(controlLayout);
}

void MainWindow::setupFrameControlArea(QWidget *parentWidget,
                                       QVBoxLayout *mainLayout)
{
    auto *frameControlLayout = new QHBoxLayout;

    m_previousFrameButton = new QPushButton(tr("上一帧"), parentWidget);
    m_previousFrameButton->setObjectName(QStringLiteral("previousFrameButton"));
    m_nextFrameButton = new QPushButton(tr("下一帧"), parentWidget);
    m_nextFrameButton->setObjectName(QStringLiteral("nextFrameButton"));
    auto *frameNumberLabel = new QLabel(tr("帧号"), parentWidget);
    m_frameNumberEdit = new QLineEdit(parentWidget);
    m_frameNumberEdit->setObjectName(QStringLiteral("frameNumberEdit"));
    m_frameNumberEdit->setPlaceholderText(QStringLiteral("—"));
    m_frameNumberEdit->setAlignment(Qt::AlignCenter);
    m_frameNumberEdit->setMinimumWidth(100);
    m_frameNumberValidator = new QIntValidator(1, 1, m_frameNumberEdit);
    m_frameNumberEdit->setValidator(m_frameNumberValidator);
    m_seekFrameButton = new QPushButton(tr("跳转"), parentWidget);
    m_seekFrameButton->setObjectName(QStringLiteral("seekFrameButton"));
    m_seekFrameButton->setProperty("primary", true);

    frameControlLayout->addWidget(m_previousFrameButton);
    frameControlLayout->addWidget(m_nextFrameButton);
    frameControlLayout->addSpacing(16);
    frameControlLayout->addWidget(frameNumberLabel);
    frameControlLayout->addWidget(m_frameNumberEdit);
    frameControlLayout->addWidget(m_seekFrameButton);
    frameControlLayout->addStretch();

    mainLayout->addLayout(frameControlLayout);
}

void MainWindow::setupPathArea(QWidget *parentWidget, QVBoxLayout *mainLayout)
{
    auto *pathLayout = new QHBoxLayout;

    auto *pathLabel = new QLabel(tr("视频路径"), parentWidget);
    m_pathEdit = new QLineEdit(parentWidget);
    m_pathEdit->setObjectName(QStringLiteral("pathEdit"));
    m_pathEdit->setReadOnly(true);
    m_pathEdit->setPlaceholderText(tr("尚未选择视频"));
    m_openButton = new QPushButton(tr("浏览…"), parentWidget);
    m_openButton->setObjectName(QStringLiteral("openButton"));
    m_openButton->setProperty("primary", true);

    pathLayout->addWidget(pathLabel);
    pathLayout->addWidget(m_pathEdit, 1);
    pathLayout->addWidget(m_openButton);

    m_statusLabel = new QLabel(tr("未加载视频"), parentWidget);
    m_statusLabel->setObjectName(QStringLiteral("statusLabel"));
    m_frameIndexStatusLabel = new QLabel(tr("尚未建立帧索引"), parentWidget);
    m_frameIndexStatusLabel->setProperty("role", QStringLiteral("muted"));
    m_frameIndexStatusLabel->setWordWrap(true);

    mainLayout->addLayout(pathLayout);
    mainLayout->addWidget(m_statusLabel);
    mainLayout->addWidget(m_frameIndexStatusLabel);
}

void MainWindow::setupIcons()
{
    const QSize iconSize(18, 18);
    m_openButton->setIcon(loadIcon(QStringLiteral(":/icons/browse.svg")));
    m_playButton->setIcon(loadIcon(QStringLiteral(":/icons/play.svg")));
    m_pauseButton->setIcon(loadIcon(QStringLiteral(":/icons/pause.svg")));
    m_stopButton->setIcon(loadIcon(QStringLiteral(":/icons/stop.svg")));
    m_muteButton->setIcon(loadIcon(QStringLiteral(":/icons/volume.svg")));
    m_exportFrameButton->setIcon(
        loadIcon(QStringLiteral(":/icons/export.svg")));
    m_exportRangeButton->setIcon(
        loadIcon(QStringLiteral(":/icons/export.svg")));
    m_exportAllButton->setIcon(
        loadIcon(QStringLiteral(":/icons/export.svg")));
    m_openButton->setIconSize(iconSize);
    m_playButton->setIconSize(iconSize);
    m_pauseButton->setIconSize(iconSize);
    m_stopButton->setIconSize(iconSize);
    m_muteButton->setIconSize(iconSize);
    m_exportFrameButton->setIconSize(iconSize);
    m_exportRangeButton->setIconSize(iconSize);
    m_exportAllButton->setIconSize(iconSize);
}

bool MainWindow::loadStyleSheet()
{
    QFile styleFile(QStringLiteral(":/styles/black_gold.qss"));
    if (!styleFile.open(QIODevice::ReadOnly | QIODevice::Text)) {
        qWarning().noquote()
            << tr("无法加载黑金样式：%1").arg(styleFile.errorString());
        return false;
    }

    const QByteArray styleData = styleFile.readAll();
    if (styleData.isEmpty()) {
        qWarning().noquote() << tr("黑金样式资源内容为空。");
        return false;
    }

    setStyleSheet(QString::fromUtf8(styleData));
    return true;
}

QIcon MainWindow::loadIcon(const QString &resourcePath) const
{
    const QIcon icon(resourcePath);
    if (icon.isNull()) {
        qWarning().noquote() << tr("无法加载 SVG 图标：%1").arg(resourcePath);
    }

    return icon;
}

bool MainWindow::verifyResources() const
{
    if (!m_isStyleLoaded) {
        return false;
    }

    const QStringList iconPaths{
        QStringLiteral(":/icons/browse.svg"),
        QStringLiteral(":/icons/play.svg"),
        QStringLiteral(":/icons/pause.svg"),
        QStringLiteral(":/icons/stop.svg"),
        QStringLiteral(":/icons/volume.svg"),
        QStringLiteral(":/icons/mute.svg"),
        QStringLiteral(":/icons/info.svg"),
        QStringLiteral(":/icons/convert.svg"),
        QStringLiteral(":/icons/export.svg")
    };

    for (const QString &iconPath : iconPaths) {
        if (!QFile::exists(iconPath) || loadIcon(iconPath).pixmap(20, 20).isNull()) {
            qWarning().noquote() << tr("图标资源验证失败：%1").arg(iconPath);
            return false;
        }
    }

    return true;
}

void MainWindow::setupPlaybackDiagnostics()
{
#ifdef VIDEOMAGIC_PLAYBACK_DIAGNOSTICS
    const QStringList arguments = QCoreApplication::arguments();
    const int diagnosticIndex = arguments.indexOf(
        QStringLiteral("--diagnose-playback"));
    m_isPlaybackDiagnosticEnabled = diagnosticIndex >= 0;
    if (m_isPlaybackDiagnosticEnabled) {
        m_playbackDiagnosticClock.start();
        if (QVideoSink *videoSink = m_videoWidget->videoSink()) {
            connect(videoSink,
                    &QVideoSink::videoFrameChanged,
                    this,
                    [this]() { recordVideoFrameTiming(); });
        }
        logPlaybackDiagnostic(QStringLiteral(
            "DIAGNOSTIC_ENABLED thresholds=position:250ms,video_frame:150ms"));
        if (diagnosticIndex + 1 < arguments.size()
            && !arguments.at(diagnosticIndex + 1).startsWith(
                QStringLiteral("--"))) {
            const QString videoPath = arguments.at(diagnosticIndex + 1);
            QTimer::singleShot(0, this, [this, videoPath]() {
                loadVideoFile(videoPath);
            });
        }
    }
#endif
}

void MainWindow::setupStartupVerification()
{
#ifndef NDEBUG
    if (!QCoreApplication::arguments().contains(QStringLiteral("--verify-startup"))) {
        return;
    }

    QTimer::singleShot(1000, this, [this]() {
        if (!isVisible() || winId() == 0 || !verifyResources()) {
            QCoreApplication::exit(1);
            return;
        }

        close();
    });
#endif
}

void MainWindow::setupMediaUiVerification()
{
#ifndef NDEBUG
    const QStringList arguments = QCoreApplication::arguments();
    const int verifyIndex = arguments.indexOf(
        QStringLiteral("--verify-media-ui"));
    if (verifyIndex < 0) {
        return;
    }

    if (verifyIndex + 1 >= arguments.size()) {
        QTimer::singleShot(0, this, []() {
            QTextStream errorOutput(stderr);
            errorOutput << "Missing video path for --verify-media-ui.\n";
            errorOutput.flush();
            QCoreApplication::exit(2);
        });
        return;
    }

    m_isMediaUiVerificationPending = true;
    const QString videoPath = arguments.at(verifyIndex + 1);
    QTimer::singleShot(0, this, [this, videoPath]() {
        if (!loadVideoFile(videoPath)) {
            m_isMediaUiVerificationPending = false;
            QCoreApplication::exit(2);
        }
    });

    QTimer::singleShot(20000, this, [this]() {
        if (!m_isMediaUiVerificationPending) {
            return;
        }

        m_isMediaUiVerificationPending = false;
        m_mediaProbeService->cancel();
        m_frameIndexService->cancel();
        QTextStream errorOutput(stderr);
        errorOutput << "MEDIA_UI_RESULT=failure\n"
                    << "ERROR=Media and frame-index UI verification timed out.\n";
        errorOutput.flush();
        QCoreApplication::exit(1);
    });
#endif
}

void MainWindow::connectUi()
{
    connect(m_openButton, &QPushButton::clicked, this, &MainWindow::openVideo);
    connect(m_playButton, &QPushButton::clicked, this, &MainWindow::playVideo);
    connect(m_pauseButton, &QPushButton::clicked, this, &MainWindow::pauseVideo);
    connect(m_stopButton, &QPushButton::clicked, this, &MainWindow::stopVideo);
    connect(m_previousFrameButton, &QPushButton::clicked,
            this, &MainWindow::seekToPreviousFrame);
    connect(m_nextFrameButton, &QPushButton::clicked,
            this, &MainWindow::seekToNextFrame);
    connect(m_seekFrameButton, &QPushButton::clicked,
            this, &MainWindow::seekToEnteredFrame);
    connect(m_exportFrameButton, &QPushButton::clicked,
            this, &MainWindow::exportCurrentFrame);
    connect(m_cancelExportButton, &QPushButton::clicked,
            this, &MainWindow::cancelFrameExport);
    connect(m_setSequenceStartButton, &QPushButton::clicked,
            this, &MainWindow::setSequenceStartToCurrentFrame);
    connect(m_setSequenceEndButton, &QPushButton::clicked,
            this, &MainWindow::setSequenceEndToCurrentFrame);
    connect(m_exportRangeButton, &QPushButton::clicked,
            this, &MainWindow::exportFrameRange);
    connect(m_exportAllButton, &QPushButton::clicked,
            this, &MainWindow::exportAllFrames);
    connect(m_cancelSequenceExportButton, &QPushButton::clicked,
            this, &MainWindow::cancelFrameSequenceExport);
    connect(m_sequenceStartEdit, &QLineEdit::textChanged,
            this, [this]() { updateFrameSequenceExportControls(); });
    connect(m_sequenceEndEdit, &QLineEdit::textChanged,
            this, [this]() { updateFrameSequenceExportControls(); });
    connect(m_muteButton, &QPushButton::toggled,
            this, &MainWindow::handleMuteToggled);
    connect(m_volumeSlider, &QSlider::valueChanged,
            this, &MainWindow::handleVolumeChanged);
    connect(m_progressSlider, &QSlider::sliderPressed,
            this, &MainWindow::handleProgressPressed);
    connect(m_progressSlider, &QSlider::sliderMoved,
            this, &MainWindow::handleProgressMoved);
    connect(m_progressSlider, &QSlider::sliderReleased,
            this, &MainWindow::handleProgressReleased);
}

void MainWindow::connectPlayerController()
{
    connect(m_playerController, &VideoPlayerController::positionChanged,
            this, &MainWindow::handlePositionChanged);
    connect(m_playerController, &VideoPlayerController::durationChanged,
            this, &MainWindow::handleDurationChanged);
    connect(m_playerController, &VideoPlayerController::playbackStateChanged,
            this, &MainWindow::handlePlaybackStateChanged);
    connect(m_playerController, &VideoPlayerController::mediaStatusChanged,
            this, &MainWindow::handleMediaStatusChanged);
#ifdef VIDEOMAGIC_PLAYBACK_DIAGNOSTICS
    connect(m_playerController, &VideoPlayerController::bufferProgressChanged,
            this, &MainWindow::handleBufferProgressChanged);
#endif
    connect(m_playerController, &VideoPlayerController::errorOccurred,
            this, &MainWindow::handleMediaError);
}

void MainWindow::connectMediaProbeService()
{
    connect(m_mediaProbeService, &MediaProbeService::probeStarted,
            this, &MainWindow::handleProbeStarted);
    connect(m_mediaProbeService, &MediaProbeService::probeSucceeded,
            this, &MainWindow::handleProbeSucceeded);
    connect(m_mediaProbeService, &MediaProbeService::probeFailed,
            this, &MainWindow::handleProbeFailed);
    connect(m_mediaProbeService, &MediaProbeService::probeCanceled,
            this, &MainWindow::handleProbeCanceled);
}

void MainWindow::connectFrameIndexService()
{
    connect(m_frameIndexService, &FrameIndexService::indexStarted,
            this, &MainWindow::handleIndexStarted);
    connect(m_frameIndexService, &FrameIndexService::indexProgress,
            this, &MainWindow::handleIndexProgress);
    connect(m_frameIndexService, &FrameIndexService::indexSucceeded,
            this, &MainWindow::handleIndexSucceeded);
    connect(m_frameIndexService, &FrameIndexService::indexFailed,
            this, &MainWindow::handleIndexFailed);
    connect(m_frameIndexService, &FrameIndexService::indexCanceled,
            this, &MainWindow::handleIndexCanceled);
}

void MainWindow::connectFrameExportService()
{
    connect(m_frameExportService, &FrameExportService::exportStarted,
            this, &MainWindow::handleExportStarted);
    connect(m_frameExportService, &FrameExportService::exportSucceeded,
            this, &MainWindow::handleExportSucceeded);
    connect(m_frameExportService, &FrameExportService::exportFailed,
            this, &MainWindow::handleExportFailed);
    connect(m_frameExportService, &FrameExportService::exportCanceled,
            this, &MainWindow::handleExportCanceled);
}

void MainWindow::connectFrameSequenceExportService()
{
    connect(m_frameSequenceExportService,
            &FrameSequenceExportService::exportStarted,
            this,
            &MainWindow::handleSequenceExportStarted);
    connect(m_frameSequenceExportService,
            &FrameSequenceExportService::exportProgress,
            this,
            &MainWindow::handleSequenceExportProgress);
    connect(m_frameSequenceExportService,
            &FrameSequenceExportService::exportSucceeded,
            this,
            &MainWindow::handleSequenceExportSucceeded);
    connect(m_frameSequenceExportService,
            &FrameSequenceExportService::exportFailed,
            this,
            &MainWindow::handleSequenceExportFailed);
    connect(m_frameSequenceExportService,
            &FrameSequenceExportService::exportCanceled,
            this,
            &MainWindow::handleSequenceExportCanceled);
}

void MainWindow::resetPlaybackInfo()
{
    resetFrameSeekRequest();
    m_position = 0;
    m_duration = 0;
    m_isSeeking = false;
    m_progressSlider->setValue(0);
    updateTimeLabel(0);
    updateCurrentFrame(0);
}

void MainWindow::resetMediaInfo()
{
    m_mediaInfo = MediaInfo{};
    m_hasMediaInfo = false;
    const QString placeholder = QStringLiteral("—");
    m_containerFormatLabel->setText(placeholder);
    m_videoCodecLabel->setText(placeholder);
    m_audioCodecLabel->setText(placeholder);
    m_resolutionLabel->setText(placeholder);
    m_averageFpsLabel->setText(placeholder);
    m_referenceFpsLabel->setText(placeholder);
    m_mediaDurationLabel->setText(placeholder);
    m_overallBitRateLabel->setText(placeholder);
    m_videoBitRateLabel->setText(placeholder);
    m_audioBitRateLabel->setText(placeholder);
    setMediaInfoStatus(tr("尚未读取媒体信息"));
    updateFrameDisplays();
}

void MainWindow::resetFrameIndex()
{
    resetFrameSeekRequest();
    m_frameIndex = FrameIndex{};
    clearIndexedFileInfo();
    m_lastIndexProgress = 0;
    m_isBuildingFrameIndex = false;
    m_frameNumberValidator->setRange(1, 1);
    m_frameNumberEdit->clear();
    m_frameNumberEdit->setPlaceholderText(QStringLiteral("—"));
    resetFrameSequenceRange();
    setFrameIndexStatus(tr("尚未建立帧索引"));
    updateFrameDisplays();
}

void MainWindow::resetFrameExport()
{
    clearActiveExportTask();
    setExportStatus(tr("等待导出。"));
    m_exportPathLabel->setText(QStringLiteral("—"));
    m_exportPathLabel->setToolTip(QString());
    updateExportControls();
}

void MainWindow::resetFrameSequenceExport()
{
    clearActiveFrameSequenceExportTask();
    m_sequenceExportProgressBar->setValue(0);
    m_sequenceExportCountLabel->setText(tr("已导出：0 / 0"));
    m_sequenceExportCurrentFrameLabel->setText(tr("当前帧：—"));
    setFrameSequenceExportStatus(tr("等待连续帧导出。"));
    m_sequenceExportPathEdit->clear();
    m_sequenceExportPathEdit->setToolTip(QString());
    updatePlaybackControls();
}

void MainWindow::resetFrameSequenceRange()
{
    m_sequenceStartEdit->clear();
    m_sequenceEndEdit->clear();
    m_sequenceStartEdit->setPlaceholderText(QStringLiteral("—"));
    m_sequenceEndEdit->setPlaceholderText(QStringLiteral("—"));
}

void MainWindow::clearActiveExportTask()
{
    m_activeExportVideoPath.clear();
    m_activeExportOutputPath.clear();
    m_activeExportUiFrameNumber = 0;
    m_isExporting = false;
    m_isCancelingExport = false;
}

void MainWindow::clearActiveFrameSequenceExportTask()
{
    m_activeSequenceExportVideoPath.clear();
    m_activeSequenceExportOutputDirectory.clear();
    m_activeSequenceStartUiFrame = 0;
    m_activeSequenceEndUiFrame = 0;
    m_sequenceExportedCount = 0;
    m_sequenceExportTotalCount = 0;
    m_isSequenceExporting = false;
    m_isCancelingSequenceExport = false;
}

void MainWindow::recordIndexedFileInfo()
{
    clearIndexedFileInfo();
    const QFileInfo videoFile(m_frameIndex.filePath);
    const QDateTime lastModified = videoFile.lastModified();
    if (!videoFile.exists()
        || !videoFile.isFile()
        || !videoFile.isReadable()
        || !lastModified.isValid()) {
        return;
    }

    m_indexedFileSize = videoFile.size();
    m_indexedFileLastModifiedMs = lastModified.toMSecsSinceEpoch();
    m_hasIndexedFileInfo = true;
}

void MainWindow::clearIndexedFileInfo()
{
    m_indexedFileSize = -1;
    m_indexedFileLastModifiedMs = -1;
    m_hasIndexedFileInfo = false;
}

bool MainWindow::hasIndexedFileChanged() const
{
    if (!m_hasIndexedFileInfo || !hasUsableFrameIndex()) {
        return true;
    }

    const QFileInfo videoFile(m_currentVideoPath);
    const QDateTime lastModified = videoFile.lastModified();
    return !videoFile.exists()
        || !videoFile.isFile()
        || !videoFile.isReadable()
        || !lastModified.isValid()
        || videoFile.size() != m_indexedFileSize
        || lastModified.toMSecsSinceEpoch()
            != m_indexedFileLastModifiedMs;
}

void MainWindow::invalidateChangedFrameIndex()
{
    resetFrameIndex();
    const QString message =
        tr("视频文件已发生变化，请重新加载并建立帧索引");
    setFrameIndexStatus(message);
    setExportStatus(message);
    setFrameSequenceExportStatus(message);
    updateExportControls();
}

void MainWindow::updateMediaInfo(const MediaInfo &mediaInfo)
{
    const bool hasAudio = !mediaInfo.audioCodec.isEmpty();
    const QString resolution = mediaInfo.width > 0 && mediaInfo.height > 0
        ? tr("%1×%2").arg(mediaInfo.width).arg(mediaInfo.height)
        : tr("未知");
    const QString duration = mediaInfo.durationMs > 0
        ? formatTime(mediaInfo.durationMs)
        : tr("未知");

    m_containerFormatLabel->setText(valueOrUnknown(mediaInfo.containerFormat));
    m_videoCodecLabel->setText(valueOrUnknown(mediaInfo.videoCodec));
    m_audioCodecLabel->setText(
        hasAudio ? mediaInfo.audioCodec : tr("无音频"));
    m_resolutionLabel->setText(resolution);
    m_averageFpsLabel->setText(formatFps(mediaInfo.averageFps));
    m_referenceFpsLabel->setText(formatFps(mediaInfo.referenceFps));
    m_mediaDurationLabel->setText(duration);
    m_overallBitRateLabel->setText(formatBitRate(mediaInfo.overallBitRate));
    m_videoBitRateLabel->setText(formatBitRate(mediaInfo.videoBitRate));
    m_audioBitRateLabel->setText(
        hasAudio ? formatBitRate(mediaInfo.audioBitRate) : tr("无音频"));
    updateFrameDisplays();
}

void MainWindow::setMediaInfoStatus(const QString &statusText)
{
    m_mediaInfoStatusLabel->setText(statusText);
}

void MainWindow::setFrameIndexStatus(const QString &statusText)
{
    m_frameIndexStatusLabel->setText(statusText);
}

bool MainWindow::hasUsableFrameIndex() const
{
    return m_frameIndex.isComplete
        && m_frameIndex.filePath == m_currentVideoPath
        && !m_frameIndex.frameTimesUs.isEmpty();
}

QString MainWindow::totalFrameText() const
{
    if (hasUsableFrameIndex()) {
        return formatFrameCount(m_frameIndex.frameTimesUs.size(),
                                FrameCountSource::Scanned);
    }

    if (m_hasMediaInfo) {
        return formatFrameCount(m_mediaInfo.frameCount,
                                m_mediaInfo.frameCountSource);
    }

    if (m_isBuildingFrameIndex) {
        return tr("扫描中");
    }

    return m_currentVideoPath.isEmpty() ? QStringLiteral("—") : tr("未知");
}

qint64 MainWindow::currentInternalFrameIndex() const
{
    if (!hasUsableFrameIndex()) {
        return -1;
    }

    const qint64 safePosition = qBound<qint64>(
        0,
        m_position,
        std::numeric_limits<qint64>::max() / 1000);
    return findInternalFrameAtTime(m_frameIndex, safePosition * 1000);
}

qint64 MainWindow::frameSeekReferenceInternalIndex() const
{
    if (!hasUsableFrameIndex()) {
        return -1;
    }

    if (isValidUiFrameNumber(m_queuedSeekUiFrameNumber, m_frameIndex)) {
        return toInternalFrameIndex(m_queuedSeekUiFrameNumber);
    }

    if (m_isFrameSeekPending
        && isValidUiFrameNumber(m_activeSeekUiFrameNumber, m_frameIndex)) {
        return toInternalFrameIndex(m_activeSeekUiFrameNumber);
    }

    return currentInternalFrameIndex();
}

void MainWindow::seekToUiFrame(qint64 uiFrameNumber)
{
    if (!m_hasMedia
        || !hasUsableFrameIndex()
        || !isValidUiFrameNumber(uiFrameNumber, m_frameIndex)
        || m_isSequenceExporting
        || m_frameSequenceExportService->isRunning()) {
        return;
    }

    if (m_isFrameSeekPending) {
        m_queuedSeekUiFrameNumber = uiFrameNumber;
        logPlaybackDiagnostic(
            QStringLiteral("FRAME_SEEK_COALESCED active_ui=%1 queued_ui=%2 %3")
                .arg(m_activeSeekUiFrameNumber)
                .arg(uiFrameNumber)
                .arg(playbackDiagnosticTaskState()));
        m_frameNumberEdit->setText(QString::number(uiFrameNumber));
        setStatusText(tr("定位请求已合并，等待定位到第%1帧")
                          .arg(uiFrameNumber));
        updateFrameControls();
        return;
    }

    performFrameSeek(uiFrameNumber);
}

void MainWindow::performFrameSeek(qint64 uiFrameNumber)
{
    if (!m_hasMedia
        || !hasUsableFrameIndex()
        || !isValidUiFrameNumber(uiFrameNumber, m_frameIndex)
        || m_isSequenceExporting
        || m_frameSequenceExportService->isRunning()) {
        return;
    }

    const qint64 frameTimeUs = frameTimeUsAtUiFrame(m_frameIndex,
                                                    uiFrameNumber);
    const qint64 frameTimeMs = frameTimeMsAtUiFrame(m_frameIndex,
                                                    uiFrameNumber);
    if (frameTimeUs < 0 || frameTimeMs < 0) {
        return;
    }

    m_isFrameSeekPending = true;
    m_isSeeking = false;
    m_activeSeekUiFrameNumber = uiFrameNumber;
    m_queuedSeekUiFrameNumber = 0;
    m_frameSeekTimeoutTimer->start(kFrameSeekTimeoutMs);
    logPlaybackDiagnostic(
        QStringLiteral(
            "FRAME_SEEK_START target_ui=%1 target_us=%2 target_ms=%3 playback_state=%4 %5")
            .arg(uiFrameNumber)
            .arg(frameTimeUs)
            .arg(frameTimeMs)
            .arg(playbackStateText(m_playbackState))
            .arg(playbackDiagnosticTaskState()));
    if (m_playbackState == QMediaPlayer::PlayingState) {
        m_playerController->pause();
    }

    m_frameNumberEdit->setText(QString::number(uiFrameNumber));
    setStatusText(
        tr("定位目标：第%1帧 · %2 us → %3 ms（向上取整）")
            .arg(uiFrameNumber)
            .arg(frameTimeUs)
            .arg(frameTimeMs));
    updatePlaybackControls();
    m_playerController->setPosition(frameTimeMs);
}

void MainWindow::finishFrameSeekRequest()
{
    m_frameSeekTimeoutTimer->stop();
    const qint64 queuedUiFrameNumber = m_queuedSeekUiFrameNumber;
    m_isFrameSeekPending = false;
    m_activeSeekUiFrameNumber = 0;
    m_queuedSeekUiFrameNumber = 0;

    if (isValidUiFrameNumber(queuedUiFrameNumber, m_frameIndex)
        && queuedUiFrameNumber != m_currentUiFrameNumber
        && !m_isSequenceExporting
        && !m_frameSequenceExportService->isRunning()) {
        performFrameSeek(queuedUiFrameNumber);
        return;
    }

    updatePlaybackControls();
}

void MainWindow::resetFrameSeekRequest()
{
    m_frameSeekTimeoutTimer->stop();
    m_isFrameSeekPending = false;
    m_activeSeekUiFrameNumber = 0;
    m_queuedSeekUiFrameNumber = 0;
}

void MainWindow::updateFrameDisplays()
{
    m_frameCountLabel->setText(totalFrameText());
    updateCurrentFrame(m_position);
}

void MainWindow::updateCurrentFrame(qint64 position)
{
    QString currentFrameText = QStringLiteral("—");
    m_currentUiFrameNumber = 0;
    if (hasUsableFrameIndex()) {
        const qint64 safePosition = qBound<qint64>(
            0,
            position,
            std::numeric_limits<qint64>::max() / 1000);
        const qint64 internalFrameIndex = findInternalFrameAtTime(
            m_frameIndex, safePosition * 1000);
        const qint64 uiFrameNumber = toUiFrameNumber(internalFrameIndex);
        if (uiFrameNumber > 0) {
            m_currentUiFrameNumber = uiFrameNumber;
            currentFrameText = QString::number(uiFrameNumber);
        }
    }

    m_framePositionLabel->setText(
        tr("%1 / %2").arg(currentFrameText, totalFrameText()));
    updateFrameControls();
}

void MainWindow::updateFrameControls()
{
    const bool canSeekByFrame = m_hasMedia
        && hasUsableFrameIndex()
        && !m_isSequenceExporting
        && !m_frameSequenceExportService->isRunning();
    const qint64 internalFrameIndex = canSeekByFrame
        ? frameSeekReferenceInternalIndex()
        : -1;
    const qint64 lastInternalFrameIndex = canSeekByFrame
        ? static_cast<qint64>(m_frameIndex.frameTimesUs.size()) - 1
        : -1;

    m_frameNumberEdit->setEnabled(canSeekByFrame);
    m_seekFrameButton->setEnabled(canSeekByFrame);
    m_previousFrameButton->setEnabled(
        canSeekByFrame && internalFrameIndex > 0);
    m_nextFrameButton->setEnabled(
        canSeekByFrame
        && internalFrameIndex >= 0
        && internalFrameIndex < lastInternalFrameIndex);

    if (canSeekByFrame
        && internalFrameIndex >= 0
        && !m_frameNumberEdit->hasFocus()) {
        const qint64 uiFrameNumber = toUiFrameNumber(internalFrameIndex);
        m_frameNumberEdit->setText(QString::number(uiFrameNumber));
    }

    updateExportControls();
}

void MainWindow::updateExportControls()
{
    const bool hasValidCurrentFrame = hasUsableFrameIndex()
        && isValidUiFrameNumber(m_currentUiFrameNumber, m_frameIndex);
    m_exportFrameLabel->setText(
        hasValidCurrentFrame
            ? QString::number(m_currentUiFrameNumber)
            : QStringLiteral("—"));

    const bool canExport = m_hasMedia
        && hasValidCurrentFrame
        && m_hasIndexedFileInfo
        && !m_isFrameSeekPending
        && !m_isExporting
        && !m_frameExportService->isRunning()
        && !m_isSequenceExporting
        && !m_frameSequenceExportService->isRunning();
    m_exportFrameButton->setEnabled(canExport);
    m_cancelExportButton->setEnabled(
        m_isExporting
        && !m_isCancelingExport
        && m_frameExportService->isRunning());
    updateFrameSequenceExportControls();
}

void MainWindow::updateFrameSequenceExportControls()
{
    const bool hasIndex = m_hasMedia
        && hasUsableFrameIndex()
        && m_hasIndexedFileInfo;
    const bool hasValidCurrentFrame = hasIndex
        && isValidUiFrameNumber(m_currentUiFrameNumber, m_frameIndex);
    const bool noExportTask = !m_isExporting
        && !m_frameExportService->isRunning()
        && !m_isFrameSeekPending
        && !m_isSequenceExporting
        && !m_frameSequenceExportService->isRunning();
    const bool canPrepare = hasIndex && noExportTask;

    qint64 startUiFrame = 0;
    qint64 endUiFrame = 0;
    QString rangeError;
    const bool hasValidRange = readFrameSequenceRange(&startUiFrame,
                                                      &endUiFrame,
                                                      &rangeError);
    Q_UNUSED(startUiFrame);
    Q_UNUSED(endUiFrame);

    m_sequenceStartEdit->setEnabled(canPrepare);
    m_sequenceEndEdit->setEnabled(canPrepare);
    m_setSequenceStartButton->setEnabled(
        canPrepare && hasValidCurrentFrame);
    m_setSequenceEndButton->setEnabled(
        canPrepare && hasValidCurrentFrame);
    m_exportRangeButton->setEnabled(canPrepare && hasValidRange);
    m_exportAllButton->setEnabled(canPrepare);
    m_cancelSequenceExportButton->setEnabled(
        m_isSequenceExporting
        && !m_isCancelingSequenceExport
        && m_frameSequenceExportService->isRunning());
}

QString MainWindow::frameSequenceDirectoryName(qint64 startUiFrame,
                                               qint64 endUiFrame) const
{
    const QString baseName = QFileInfo(m_currentVideoPath)
                                 .completeBaseName();
    const QString videoName = baseName.isEmpty() ? tr("视频") : baseName;
    const QString startText = QStringLiteral("%1")
                                  .arg(startUiFrame,
                                       6,
                                       10,
                                       QLatin1Char('0'));
    const QString endText = QStringLiteral("%1")
                                .arg(endUiFrame,
                                     6,
                                     10,
                                     QLatin1Char('0'));
    return QStringLiteral("%1_frames_%2_%3")
        .arg(videoName, startText, endText);
}

bool MainWindow::readFrameSequenceRange(qint64 *startUiFrame,
                                        qint64 *endUiFrame,
                                        QString *errorMessage) const
{
    if (!hasUsableFrameIndex()) {
        *errorMessage = tr("请等待完整帧索引建立完成。");
        return false;
    }

    bool isStartValid = false;
    bool isEndValid = false;
    const qint64 requestedStart = m_sequenceStartEdit->text().toLongLong(
        &isStartValid);
    const qint64 requestedEnd = m_sequenceEndEdit->text().toLongLong(
        &isEndValid);
    if (!isStartValid
        || !isEndValid
        || requestedStart <= 0
        || requestedEnd <= 0) {
        *errorMessage = tr("起始帧和结束帧必须是正整数。");
        return false;
    }

    if (!isValidUiFrameNumber(requestedStart, m_frameIndex)
        || !isValidUiFrameNumber(requestedEnd, m_frameIndex)) {
        *errorMessage = tr("帧范围必须位于已扫描总帧数以内。");
        return false;
    }

    const qint64 startInternalFrame = toInternalFrameIndex(requestedStart);
    const qint64 endInternalFrame = toInternalFrameIndex(requestedEnd);
    if (startInternalFrame < 0
        || endInternalFrame < 0
        || startInternalFrame > endInternalFrame) {
        *errorMessage = tr("起始帧不得大于结束帧。");
        return false;
    }

    *startUiFrame = requestedStart;
    *endUiFrame = requestedEnd;
    errorMessage->clear();
    return true;
}

void MainWindow::startFrameSequenceExport(qint64 startUiFrame,
                                          qint64 endUiFrame)
{
    if (!m_hasMedia
        || !hasUsableFrameIndex()
        || m_isFrameSeekPending
        || m_isExporting
        || m_frameExportService->isRunning()
        || m_isSequenceExporting
        || m_frameSequenceExportService->isRunning()
        || !isValidUiFrameNumber(startUiFrame, m_frameIndex)
        || !isValidUiFrameNumber(endUiFrame, m_frameIndex)
        || toInternalFrameIndex(startUiFrame)
            > toInternalFrameIndex(endUiFrame)) {
        return;
    }

    if (hasIndexedFileChanged()) {
        invalidateChangedFrameIndex();
        return;
    }

    const qint64 totalCount = endUiFrame - startUiFrame + 1;
    if (totalCount > kLargeSequenceExportThreshold) {
        const QMessageBox::StandardButton answer = QMessageBox::question(
            this,
            tr("确认连续帧导出"),
            tr("将导出%1张PNG图片，可能占用较大磁盘空间，是否继续？")
                .arg(totalCount),
            QMessageBox::Yes | QMessageBox::No,
            QMessageBox::No);
        if (answer != QMessageBox::Yes) {
            return;
        }
    }

    const QString capturedVideoPath = m_currentVideoPath;
    const FrameIndex capturedFrameIndex = m_frameIndex;
    const QString parentDirectory = QFileDialog::getExistingDirectory(
        this,
        tr("选择连续帧导出位置"),
        QFileInfo(capturedVideoPath).absolutePath(),
        QFileDialog::ShowDirsOnly);
    if (parentDirectory.isEmpty()) {
        return;
    }

    if (capturedVideoPath != m_currentVideoPath
        || !hasUsableFrameIndex()) {
        return;
    }

    if (hasIndexedFileChanged()) {
        invalidateChangedFrameIndex();
        return;
    }

    launchFrameSequenceExport(capturedFrameIndex,
                              capturedVideoPath,
                              startUiFrame,
                              endUiFrame,
                              parentDirectory);
}

void MainWindow::launchFrameSequenceExport(
    const FrameIndex &frameIndex,
    const QString &videoPath,
    qint64 startUiFrame,
    qint64 endUiFrame,
    const QString &parentDirectory)
{
    const QFileInfo parentInfo(parentDirectory);
    if (!parentInfo.exists()
        || !parentInfo.isDir()
        || !parentInfo.isWritable()) {
        setFrameSequenceExportStatus(tr("所选输出父目录不可用或不可写。"));
        return;
    }

    const QString outputDirectory = QDir(parentDirectory).absoluteFilePath(
        frameSequenceDirectoryName(startUiFrame, endUiFrame));
    const QFileInfo outputInfo(outputDirectory);
    if (outputInfo.exists()) {
        if (!outputInfo.isDir() || !outputInfo.isWritable()) {
            setFrameSequenceExportStatus(
                tr("最终输出路径不是可写目录，请选择其他位置。"));
            return;
        }
        if (!isDirectoryEmpty(outputDirectory)) {
            setFrameSequenceExportStatus(
                tr("最终输出目录已存在且非空，请选择其他位置或先清理目录。"));
            return;
        }
    }

    const qint64 totalCount = endUiFrame - startUiFrame + 1;
    resetFrameSeekRequest();
    m_isSeeking = false;
    m_activeSequenceExportVideoPath = videoPath;
    m_activeSequenceExportOutputDirectory = outputDirectory;
    m_activeSequenceStartUiFrame = startUiFrame;
    m_activeSequenceEndUiFrame = endUiFrame;
    m_sequenceExportedCount = 0;
    m_sequenceExportTotalCount = totalCount;
    m_isSequenceExporting = true;
    m_isCancelingSequenceExport = false;
    if (m_playbackState == QMediaPlayer::PlayingState) {
        m_playerController->pause();
    }
    m_sequenceExportProgressBar->setValue(0);
    m_sequenceExportCountLabel->setText(
        tr("已导出：0 / %1").arg(totalCount));
    m_sequenceExportCurrentFrameLabel->setText(tr("当前帧：—"));
    setFrameSequenceExportStatus(tr("正在启动连续帧导出……"));
    setStatusText(tr("连续帧导出期间已暂停播放，以减少性能占用。"));
    m_sequenceExportPathEdit->clear();
    m_sequenceExportPathEdit->setToolTip(QString());
    updatePlaybackControls();
    m_frameSequenceExportService->exportRange(frameIndex,
                                              startUiFrame,
                                              endUiFrame,
                                              outputDirectory);
}

QString MainWindow::defaultExportPath(qint64 uiFrameNumber) const
{
    const QFileInfo videoFile(m_currentVideoPath);
    const QString videoName = videoFile.completeBaseName().isEmpty()
        ? tr("视频")
        : videoFile.completeBaseName();
    const QString paddedFrameNumber = QStringLiteral("%1")
                                          .arg(uiFrameNumber,
                                               6,
                                               10,
                                               QLatin1Char('0'));
    return videoFile.dir().filePath(
        QStringLiteral("%1_frame_%2.png")
            .arg(videoName, paddedFrameNumber));
}

bool MainWindow::isCurrentExportTask(const QString &videoPath,
                                     qint64 uiFrameNumber,
                                     const QString &outputPath) const
{
    const bool videoMatches = QString::compare(
        QDir::cleanPath(videoPath),
        QDir::cleanPath(m_activeExportVideoPath),
        Qt::CaseInsensitive) == 0;
    const bool outputMatches = QString::compare(
        QDir::cleanPath(outputPath),
        QDir::cleanPath(m_activeExportOutputPath),
        Qt::CaseInsensitive) == 0;
    return m_isExporting
        && m_activeExportVideoPath == m_currentVideoPath
        && videoMatches
        && uiFrameNumber == m_activeExportUiFrameNumber
        && outputMatches;
}

void MainWindow::finishFrameExportTask()
{
    clearActiveExportTask();
    updateExportControls();
}

void MainWindow::setExportStatus(const QString &statusText)
{
    m_exportStatusLabel->setText(statusText);
}

bool MainWindow::isCurrentFrameSequenceExportTask(
    const QString &videoPath,
    qint64 startUiFrame,
    qint64 endUiFrame,
    const QString &outputDirectory) const
{
    const bool videoMatches = QString::compare(
        QDir::cleanPath(videoPath),
        QDir::cleanPath(m_activeSequenceExportVideoPath),
        Qt::CaseInsensitive) == 0;
    const bool outputMatches = outputDirectory.isEmpty()
        || QString::compare(
               QDir::cleanPath(outputDirectory),
               QDir::cleanPath(m_activeSequenceExportOutputDirectory),
               Qt::CaseInsensitive) == 0;
    return m_isSequenceExporting
        && m_activeSequenceExportVideoPath == m_currentVideoPath
        && !m_activeSequenceExportOutputDirectory.isEmpty()
        && videoMatches
        && startUiFrame == m_activeSequenceStartUiFrame
        && endUiFrame == m_activeSequenceEndUiFrame
        && outputMatches;
}

void MainWindow::finishFrameSequenceExportTask()
{
    clearActiveFrameSequenceExportTask();
    updatePlaybackControls();
}

void MainWindow::setFrameSequenceExportStatus(const QString &statusText)
{
    m_sequenceExportStatusLabel->setText(statusText);
}

void MainWindow::completeMediaUiVerification()
{
#ifndef NDEBUG
    if (!m_isMediaUiVerificationPending
        || !m_hasMediaInfo
        || !m_hasMedia
        || !hasUsableFrameIndex()) {
        return;
    }

    resize(minimumSize());
    QApplication::processEvents();

    const bool hasAudio = !m_mediaInfo.audioCodec.isEmpty();
    const QString expectedAudioCodec = hasAudio
        ? m_mediaInfo.audioCodec
        : tr("无音频");
    const QString expectedAudioBitRate = hasAudio
        ? formatBitRate(m_mediaInfo.audioBitRate)
        : tr("无音频");
    const QString expectedFrameCount = formatFrameCount(
        m_frameIndex.frameTimesUs.size(), FrameCountSource::Scanned);
    const qint64 safePosition = qBound<qint64>(
        0,
        m_position,
        std::numeric_limits<qint64>::max() / 1000);
    const qint64 expectedInternalFrame = findInternalFrameAtTime(
        m_frameIndex, safePosition * 1000);
    const QString expectedFramePosition = tr("%1 / %2")
        .arg(toUiFrameNumber(expectedInternalFrame))
        .arg(expectedFrameCount);
    const bool labelsValid =
        m_containerFormatLabel->text()
            == valueOrUnknown(m_mediaInfo.containerFormat)
        && m_videoCodecLabel->text()
            == valueOrUnknown(m_mediaInfo.videoCodec)
        && m_audioCodecLabel->text() == expectedAudioCodec
        && m_averageFpsLabel->text() == formatFps(m_mediaInfo.averageFps)
        && m_referenceFpsLabel->text()
            == formatFps(m_mediaInfo.referenceFps)
        && m_audioBitRateLabel->text() == expectedAudioBitRate
        && m_frameCountLabel->text() == expectedFrameCount
        && m_framePositionLabel->text() == expectedFramePosition;
    const bool playerPathMatches =
        m_playerController->videoPath() == m_mediaInfo.filePath;
    const bool frameControlsValid =
        m_frameNumberEdit->isEnabled()
        && m_seekFrameButton->isEnabled()
        && !m_previousFrameButton->isEnabled()
        && m_nextFrameButton->isEnabled()
        && m_frameNumberValidator->bottom() == 1
        && m_frameNumberValidator->top()
            == static_cast<int>(m_frameIndex.frameTimesUs.size())
        && m_frameNumberEdit->text() == QStringLiteral("1");
    const bool exportControlsValid = m_hasIndexedFileInfo
        && !hasIndexedFileChanged()
        && m_exportFrameLabel->text() == QStringLiteral("1")
        && m_exportFrameButton->isEnabled()
        && !m_cancelExportButton->isEnabled()
        && m_exportStatusLabel->text() == tr("等待导出。");
    const qint64 scannedFrameCount = static_cast<qint64>(
        m_frameIndex.frameTimesUs.size());
    const bool sequenceExportControlsValid =
        m_sequenceStartEdit->isEnabled()
        && m_sequenceEndEdit->isEnabled()
        && m_sequenceStartEdit->text() == QStringLiteral("1")
        && m_sequenceEndEdit->text() == QString::number(scannedFrameCount)
        && m_setSequenceStartButton->isEnabled()
        && m_setSequenceEndButton->isEnabled()
        && m_exportRangeButton->isEnabled()
        && m_exportAllButton->isEnabled()
        && !m_cancelSequenceExportButton->isEnabled()
        && m_sequenceExportProgressBar->value() == 0
        && m_sequenceExportCountLabel->text() == tr("已导出：0 / 0")
        && m_sequenceExportCurrentFrameLabel->text() == tr("当前帧：—")
        && m_sequenceExportStatusLabel->text()
            == tr("等待连续帧导出。")
        && m_sequenceExportPathEdit->text().isEmpty()
        && !m_frameSequenceExportService->isRunning();
    qint64 verifiedStartUiFrame = 0;
    qint64 verifiedEndUiFrame = 0;
    QString rangeError;
    const bool defaultRangeValid = readFrameSequenceRange(
        &verifiedStartUiFrame,
        &verifiedEndUiFrame,
        &rangeError)
        && verifiedStartUiFrame == 1
        && verifiedEndUiFrame == scannedFrameCount;
    m_sequenceStartEdit->setText(QStringLiteral("0"));
    const bool zeroRangeRejected = !readFrameSequenceRange(
        &verifiedStartUiFrame,
        &verifiedEndUiFrame,
        &rangeError);
    m_sequenceStartEdit->setText(QStringLiteral("2"));
    m_sequenceEndEdit->setText(QStringLiteral("1"));
    const bool reversedRangeRejected = !readFrameSequenceRange(
        &verifiedStartUiFrame,
        &verifiedEndUiFrame,
        &rangeError);
    m_sequenceStartEdit->setText(
        QStringLiteral("9223372036854775807"));
    m_sequenceEndEdit->setText(QString::number(scannedFrameCount));
    const bool outOfRangeQint64Rejected = !readFrameSequenceRange(
        &verifiedStartUiFrame,
        &verifiedEndUiFrame,
        &rangeError);
    m_sequenceStartEdit->setText(QStringLiteral("1"));
    m_sequenceEndEdit->setText(QString::number(scannedFrameCount));
    const bool sequenceRangeValidationValid = defaultRangeValid
        && zeroRangeRejected
        && reversedRangeRejected
        && outOfRangeQint64Rejected;

    const int volumeBeforeTaskLock = m_volumeSlider->value();
    const bool mutedBeforeTaskLock = m_muteButton->isChecked();
    m_isSequenceExporting = true;
    updatePlaybackControls();
    const bool sequenceTaskDisablesOtherExports =
        !m_exportFrameButton->isEnabled()
        && !m_exportRangeButton->isEnabled()
        && !m_exportAllButton->isEnabled();
    const bool sequencePlaybackLockValid =
        !m_playButton->isEnabled()
        && !m_progressSlider->isEnabled()
        && !m_previousFrameButton->isEnabled()
        && !m_nextFrameButton->isEnabled()
        && !m_seekFrameButton->isEnabled()
        && !m_frameNumberEdit->isEnabled()
        && m_volumeSlider->value() == volumeBeforeTaskLock
        && m_muteButton->isChecked() == mutedBeforeTaskLock;
    m_isSequenceExporting = false;
    m_isExporting = true;
    updatePlaybackControls();
    const bool singleTaskDisablesSequenceExports =
        !m_exportRangeButton->isEnabled()
        && !m_exportAllButton->isEnabled();
    m_isExporting = false;
    updatePlaybackControls();
    const bool exportMutualExclusionValid =
        sequenceTaskDisablesOtherExports
        && singleTaskDisablesSequenceExports
        && m_exportFrameButton->isEnabled()
        && m_exportRangeButton->isEnabled()
        && m_exportAllButton->isEnabled();
    m_isFrameSeekPending = true;
    m_activeSeekUiFrameNumber = 2;
    m_queuedSeekUiFrameNumber = 3;
    updatePlaybackControls();
    const bool frameSeekProtectionValid =
        frameSeekReferenceInternalIndex() == toInternalFrameIndex(3)
        && !m_playButton->isEnabled()
        && !m_progressSlider->isEnabled()
        && m_seekFrameButton->isEnabled()
        && m_nextFrameButton->isEnabled();
    resetFrameSeekRequest();
    updatePlaybackControls();
    const QString defaultFileName = QFileInfo(
        defaultExportPath(1)).fileName();
    const QString expectedDefaultFileName = QStringLiteral("%1_frame_000001.png")
        .arg(QFileInfo(m_currentVideoPath).completeBaseName());
    const bool exportPathRulesValid =
        defaultFileName == expectedDefaultFileName
        && exportPathWithSuffix(QStringLiteral("frame"), false)
            == QStringLiteral("frame.png")
        && exportPathWithSuffix(QStringLiteral("frame"), true)
            == QStringLiteral("frame.jpg")
        && exportPathWithSuffix(QStringLiteral("frame.png"), true)
            == QStringLiteral("frame.png")
        && exportPathWithSuffix(QStringLiteral("frame.jpeg"), false)
            == QStringLiteral("frame.jpeg");
    const QString expectedSequenceDirectory = QStringLiteral(
        "%1_frames_000001_%2")
        .arg(QFileInfo(m_currentVideoPath).completeBaseName())
        .arg(scannedFrameCount, 6, 10, QLatin1Char('0'));
    const bool sequenceDirectoryRuleValid =
        frameSequenceDirectoryName(1, scannedFrameCount)
        == expectedSequenceDirectory;
    auto *sideScrollArea = findChild<QScrollArea *>(
        QStringLiteral("sideScrollArea"));
    const bool smallWindowScrollValid = sideScrollArea
        && sideScrollArea->verticalScrollBarPolicy()
            == Qt::ScrollBarAsNeeded
        && sideScrollArea->verticalScrollBar()->maximum() > 0;
    const bool verificationPassed = labelsValid
        && playerPathMatches
        && frameControlsValid
        && exportControlsValid
        && sequenceExportControlsValid
        && sequenceRangeValidationValid
        && exportMutualExclusionValid
        && sequencePlaybackLockValid
        && frameSeekProtectionValid
        && exportPathRulesValid
        && sequenceDirectoryRuleValid
        && smallWindowScrollValid
        && isVisible()
        && winId() != 0
        && verifyResources();

    m_isMediaUiVerificationPending = false;
    QTextStream output(stdout);
    output << "MEDIA_UI_RESULT="
           << (verificationPassed ? "success" : "failure") << '\n'
           << "CONTAINER_FORMAT=" << m_containerFormatLabel->text() << '\n'
           << "VIDEO_CODEC=" << m_videoCodecLabel->text() << '\n'
           << "AUDIO_CODEC=" << m_audioCodecLabel->text() << '\n'
           << "RESOLUTION=" << m_resolutionLabel->text() << '\n'
           << "AVERAGE_FPS=" << m_averageFpsLabel->text() << '\n'
           << "REFERENCE_FPS=" << m_referenceFpsLabel->text() << '\n'
           << "DURATION=" << m_mediaDurationLabel->text() << '\n'
           << "OVERALL_BIT_RATE=" << m_overallBitRateLabel->text() << '\n'
           << "VIDEO_BIT_RATE=" << m_videoBitRateLabel->text() << '\n'
           << "AUDIO_BIT_RATE=" << m_audioBitRateLabel->text() << '\n'
           << "FRAME_COUNT=" << m_frameCountLabel->text() << '\n'
           << "FRAME_POSITION=" << m_framePositionLabel->text() << '\n'
           << "FRAME_INDEX_STATUS=" << m_frameIndexStatusLabel->text() << '\n'
           << "FRAME_INDEX_SOURCE_FIRST_TIME_US="
           << m_frameIndex.sourceFirstFrameTimeUs << '\n'
           << "FRAME_CONTROLS_VALID="
           << (frameControlsValid ? "true" : "false") << '\n'
           << "EXPORT_CONTROLS_VALID="
           << (exportControlsValid ? "true" : "false") << '\n'
           << "EXPORT_PATH_RULES_VALID="
           << (exportPathRulesValid ? "true" : "false") << '\n'
           << "DEFAULT_EXPORT_FILE=" << defaultFileName << '\n'
           << "SEQUENCE_EXPORT_CONTROLS_VALID="
           << (sequenceExportControlsValid ? "true" : "false") << '\n'
           << "SEQUENCE_RANGE_VALIDATION_VALID="
           << (sequenceRangeValidationValid ? "true" : "false") << '\n'
           << "EXPORT_MUTUAL_EXCLUSION_VALID="
           << (exportMutualExclusionValid ? "true" : "false") << '\n'
           << "SEQUENCE_PLAYBACK_LOCK_VALID="
           << (sequencePlaybackLockValid ? "true" : "false") << '\n'
           << "FRAME_SEEK_PROTECTION_VALID="
           << (frameSeekProtectionValid ? "true" : "false") << '\n'
           << "SEQUENCE_DIRECTORY_RULE_VALID="
           << (sequenceDirectoryRuleValid ? "true" : "false") << '\n'
           << "DEFAULT_SEQUENCE_DIRECTORY="
           << expectedSequenceDirectory << '\n'
           << "SMALL_WINDOW_SCROLL_VALID="
           << (smallWindowScrollValid ? "true" : "false") << '\n'
           << "PLAYER_PATH_MATCH="
           << (playerPathMatches ? "true" : "false") << '\n';
    output.flush();
    QCoreApplication::exit(verificationPassed ? 0 : 1);
#endif
}

void MainWindow::updatePlaybackControls()
{
    const bool isSequenceExportActive = m_isSequenceExporting
        || m_frameSequenceExportService->isRunning();
    m_playButton->setEnabled(
        m_hasMedia
        && m_playbackState != QMediaPlayer::PlayingState
        && !m_isFrameSeekPending
        && !isSequenceExportActive);
    m_pauseButton->setEnabled(
        m_hasMedia && m_playbackState == QMediaPlayer::PlayingState);
    m_stopButton->setEnabled(
        m_hasMedia && m_playbackState != QMediaPlayer::StoppedState);
    m_progressSlider->setEnabled(
        m_hasMedia
        && m_duration > 0
        && !m_isFrameSeekPending
        && !isSequenceExportActive);
    updateFrameControls();
}

void MainWindow::updateTimeLabel(qint64 position)
{
    m_timeLabel->setText(
        tr("%1 / %2").arg(formatTime(position), formatTime(m_duration)));
}

void MainWindow::setStatusText(const QString &statusText)
{
    m_statusLabel->setText(statusText);
}

void MainWindow::logPlaybackDiagnostic(const QString &eventText) const
{
#ifdef VIDEOMAGIC_PLAYBACK_DIAGNOSTICS
    if (!m_isPlaybackDiagnosticEnabled) {
        return;
    }

    const double elapsedMs = static_cast<double>(
        m_playbackDiagnosticClock.nsecsElapsed()) / 1000000.0;
    QTextStream output(stderr);
    output << QStringLiteral("[PlaybackDiagnostic +%1ms] %2")
                  .arg(elapsedMs, 0, 'f', 3)
                  .arg(eventText)
           << '\n';
    output.flush();
#else
    Q_UNUSED(eventText);
#endif
}

QString MainWindow::playbackDiagnosticTaskState() const
{
    return QStringLiteral(
               "tasks=ffprobe(media:%1,index:%2),ffmpeg(single:%3,sequence:%4)")
        .arg(m_mediaProbeService->isRunning() ? 1 : 0)
        .arg(m_frameIndexService->isRunning() ? 1 : 0)
        .arg(m_frameExportService->isRunning() ? 1 : 0)
        .arg(m_frameSequenceExportService->isRunning() ? 1 : 0);
}

qint64 MainWindow::playbackDiagnosticElapsedMs() const
{
#ifdef VIDEOMAGIC_PLAYBACK_DIAGNOSTICS
    if (m_isPlaybackDiagnosticEnabled
        && m_playbackDiagnosticClock.isValid()) {
        return m_playbackDiagnosticClock.elapsed();
    }
#endif
    return -1;
}

void MainWindow::recordPlaybackPositionTiming(qint64 position)
{
#ifdef VIDEOMAGIC_PLAYBACK_DIAGNOSTICS
    if (!m_isPlaybackDiagnosticEnabled) {
        return;
    }

    const qint64 nowNs = m_playbackDiagnosticClock.nsecsElapsed();
    if (m_lastDiagnosticPositionNs >= 0
        && m_playbackState == QMediaPlayer::PlayingState) {
        const double intervalMs = static_cast<double>(
            nowNs - m_lastDiagnosticPositionNs) / 1000000.0;
        if (intervalMs > 250.0) {
            logPlaybackDiagnostic(
                QStringLiteral("POSITION_GAP interval_ms=%1 position_ms=%2 %3")
                    .arg(intervalMs, 0, 'f', 3)
                    .arg(position)
                    .arg(playbackDiagnosticTaskState()));
        }
    }
    m_lastDiagnosticPositionNs = nowNs;
#else
    Q_UNUSED(position);
#endif
}

void MainWindow::recordVideoFrameTiming()
{
#ifdef VIDEOMAGIC_PLAYBACK_DIAGNOSTICS
    if (!m_isPlaybackDiagnosticEnabled) {
        return;
    }

    const qint64 nowNs = m_playbackDiagnosticClock.nsecsElapsed();
    if (m_lastDiagnosticVideoFrameNs >= 0
        && m_playbackState == QMediaPlayer::PlayingState) {
        const double intervalMs = static_cast<double>(
            nowNs - m_lastDiagnosticVideoFrameNs) / 1000000.0;
        if (intervalMs > 150.0) {
            logPlaybackDiagnostic(
                QStringLiteral("VIDEO_FRAME_GAP interval_ms=%1 position_ms=%2 %3")
                    .arg(intervalMs, 0, 'f', 3)
                    .arg(m_position)
                    .arg(playbackDiagnosticTaskState()));
        }
    }
    m_lastDiagnosticVideoFrameNs = nowNs;
#endif
}

qint64 MainWindow::positionFromSlider(int sliderValue) const
{
    if (m_duration <= 0) {
        return 0;
    }

    const double progress = static_cast<double>(sliderValue) / kProgressMaximum;
    return static_cast<qint64>(progress * m_duration);
}

int MainWindow::sliderFromPosition(qint64 position) const
{
    if (m_duration <= 0) {
        return 0;
    }

    const double progress = static_cast<double>(position) / m_duration;
    return qBound(0, static_cast<int>(progress * kProgressMaximum), kProgressMaximum);
}
