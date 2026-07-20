#include "ui/MainWindow.h"

#include "export/FrameExportService.h"
#include "frame/FrameIndexService.h"
#include "media/MediaProbeService.h"
#include "player/VideoPlayerController.h"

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
#include <QPushButton>
#include <QScrollArea>
#include <QSizePolicy>
#include <QSlider>
#include <QSplitter>
#include <QStringList>
#include <QTextStream>
#include <QTimer>
#include <QVBoxLayout>
#include <QVideoWidget>
#include <QWidget>
#include <QDebug>
#include <QtGlobal>

#include <cstdio>
#include <limits>

namespace
{
constexpr int kProgressMaximum = 10000;
constexpr int kDefaultVolume = 100;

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
}

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent)
    , m_playerController(new VideoPlayerController(this))
    , m_mediaProbeService(new MediaProbeService(runtimeFfprobePath(), this))
    , m_frameIndexService(new FrameIndexService(runtimeFfprobePath(), this))
    , m_frameExportService(new FrameExportService(runtimeFfmpegPath(), this))
{
    setupUi();
    m_isStyleLoaded = loadStyleSheet();
    setupIcons();
    connectUi();
    connectPlayerController();
    connectMediaProbeService();
    connectFrameIndexService();
    connectFrameExportService();

    m_playerController->setVideoOutput(m_videoWidget);
    m_playerController->setVolume(m_volumeSlider->value());
    resetMediaInfo();
    resetFrameIndex();
    resetFrameExport();
    updatePlaybackControls();
    setupStartupVerification();
    setupMediaUiVerification();
}

MainWindow::~MainWindow()
{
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
    m_frameExportService->cancel();
    resetFrameExport();
    m_frameIndexService->cancel();
    m_currentVideoPath = absolutePath;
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
    if (!m_hasMedia) {
        return;
    }

    m_playerController->play();
}

void MainWindow::pauseVideo()
{
    if (!m_hasMedia || m_playbackState != QMediaPlayer::PlayingState) {
        return;
    }

    m_playerController->pause();
}

void MainWindow::stopVideo()
{
    if (!m_hasMedia) {
        return;
    }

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
    const qint64 internalFrameIndex = currentInternalFrameIndex();
    if (internalFrameIndex <= 0) {
        return;
    }

    seekToUiFrame(toUiFrameNumber(internalFrameIndex - 1));
}

void MainWindow::seekToNextFrame()
{
    const qint64 internalFrameIndex = currentInternalFrameIndex();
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
        || m_isExporting
        || m_frameExportService->isRunning()) {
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
    if (m_hasMedia && m_duration > 0) {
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
    if (!m_hasMedia || m_duration <= 0) {
        return;
    }

    m_position = positionFromSlider(m_progressSlider->value());
    updateTimeLabel(m_position);
    updateCurrentFrame(m_position);
    m_playerController->setPosition(m_position);
}

void MainWindow::handlePositionChanged(qint64 position)
{
    m_position = qMax<qint64>(0, position);
    if (m_isSeeking) {
        return;
    }

    m_progressSlider->setValue(sliderFromPosition(m_position));
    updateTimeLabel(m_position);
    updateCurrentFrame(m_position);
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
    updatePlaybackControls();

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
        setStatusText(tr("无法加载所选视频"));
        break;
    }

    updatePlaybackControls();
    completeMediaUiVerification();
}

void MainWindow::handleMediaError(QMediaPlayer::Error error, const QString &errorMessage)
{
    m_hasMedia = false;
    m_isSeeking = false;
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

    setMediaInfoStatus(tr("正在读取媒体信息…"));
}

void MainWindow::handleProbeSucceeded(const MediaInfo &mediaInfo)
{
    if (mediaInfo.filePath != m_currentVideoPath) {
        return;
    }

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

    setMediaInfoStatus(tr("媒体信息读取已取消"));
}

void MainWindow::handleIndexStarted(const QString &videoPath)
{
    if (videoPath != m_currentVideoPath) {
        return;
    }

    m_isBuildingFrameIndex = true;
    m_lastIndexProgress = 0;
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

    m_isBuildingFrameIndex = false;
    m_frameIndex = FrameIndex{};
    clearIndexedFileInfo();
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

    m_isBuildingFrameIndex = false;
    m_frameIndex = FrameIndex{};
    clearIndexedFileInfo();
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

    setExportStatus(tr("已取消导出。"));
    m_exportPathLabel->setText(QStringLiteral("—"));
    m_exportPathLabel->setToolTip(QString());
    finishFrameExportTask();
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
    auto *stageLabel = new QLabel(tr("阶段 3D"), headerFrame);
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
    auto *formLayout = new QFormLayout;
    cardLayout->setContentsMargins(12, 12, 12, 12);
    cardLayout->setSpacing(10);
    cardLayout->addWidget(
        createCardHeader(tr("帧导出"),
                         QStringLiteral(":/icons/export.svg"),
                         tr("单帧导出"),
                         card));

    m_exportFrameLabel = new QLabel(QStringLiteral("—"), card);
    m_exportFrameLabel->setProperty("role", QStringLiteral("value"));
    m_exportFrameLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    formLayout->addRow(tr("当前待导出帧号"), m_exportFrameLabel);

    auto *buttonLayout = new QHBoxLayout;
    m_exportFrameButton = new QPushButton(tr("导出当前帧"), card);
    m_exportFrameButton->setObjectName(QStringLiteral("exportFrameButton"));
    m_exportFrameButton->setProperty("primary", true);
    m_cancelExportButton = new QPushButton(tr("取消导出"), card);
    m_cancelExportButton->setObjectName(QStringLiteral("cancelExportButton"));
    buttonLayout->addWidget(m_exportFrameButton, 1);
    buttonLayout->addWidget(m_cancelExportButton);

    m_exportStatusLabel = new QLabel(tr("等待导出。"), card);
    m_exportStatusLabel->setProperty("role", QStringLiteral("muted"));
    m_exportStatusLabel->setTextFormat(Qt::PlainText);
    m_exportStatusLabel->setWordWrap(true);
    m_exportPathLabel = new QLabel(QStringLiteral("—"), card);
    m_exportPathLabel->setProperty("role", QStringLiteral("value"));
    m_exportPathLabel->setTextFormat(Qt::PlainText);
    m_exportPathLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_exportPathLabel->setWordWrap(true);

    cardLayout->addLayout(formLayout);
    cardLayout->addLayout(buttonLayout);
    cardLayout->addWidget(m_exportStatusLabel);
    cardLayout->addWidget(m_exportPathLabel);
    return card;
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
    m_openButton->setIconSize(iconSize);
    m_playButton->setIconSize(iconSize);
    m_pauseButton->setIconSize(iconSize);
    m_stopButton->setIconSize(iconSize);
    m_muteButton->setIconSize(iconSize);
    m_exportFrameButton->setIconSize(iconSize);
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

void MainWindow::resetPlaybackInfo()
{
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
    m_frameIndex = FrameIndex{};
    clearIndexedFileInfo();
    m_lastIndexProgress = 0;
    m_isBuildingFrameIndex = false;
    m_frameNumberValidator->setRange(1, 1);
    m_frameNumberEdit->clear();
    m_frameNumberEdit->setPlaceholderText(QStringLiteral("—"));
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

void MainWindow::clearActiveExportTask()
{
    m_activeExportVideoPath.clear();
    m_activeExportOutputPath.clear();
    m_activeExportUiFrameNumber = 0;
    m_isExporting = false;
    m_isCancelingExport = false;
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

void MainWindow::seekToUiFrame(qint64 uiFrameNumber)
{
    if (!m_hasMedia
        || !hasUsableFrameIndex()
        || !isValidUiFrameNumber(uiFrameNumber, m_frameIndex)) {
        return;
    }

    const qint64 frameTimeUs = frameTimeUsAtUiFrame(m_frameIndex,
                                                    uiFrameNumber);
    const qint64 frameTimeMs = frameTimeMsAtUiFrame(m_frameIndex,
                                                    uiFrameNumber);
    if (frameTimeUs < 0 || frameTimeMs < 0) {
        return;
    }

    if (m_playbackState == QMediaPlayer::PlayingState) {
        m_playerController->pause();
    }

    m_frameNumberEdit->setText(QString::number(uiFrameNumber));
    setStatusText(
        tr("定位目标：第%1帧 · %2 us → %3 ms（向上取整）")
            .arg(uiFrameNumber)
            .arg(frameTimeUs)
            .arg(frameTimeMs));
    m_playerController->setPosition(frameTimeMs);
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
    const bool canSeekByFrame = m_hasMedia && hasUsableFrameIndex();
    const qint64 internalFrameIndex = canSeekByFrame
        ? currentInternalFrameIndex()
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
        && !m_isExporting
        && !m_frameExportService->isRunning();
    m_exportFrameButton->setEnabled(canExport);
    m_cancelExportButton->setEnabled(
        m_isExporting
        && !m_isCancelingExport
        && m_frameExportService->isRunning());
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

void MainWindow::completeMediaUiVerification()
{
#ifndef NDEBUG
    if (!m_isMediaUiVerificationPending
        || !m_hasMediaInfo
        || !m_hasMedia
        || !hasUsableFrameIndex()) {
        return;
    }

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
    const bool verificationPassed = labelsValid
        && playerPathMatches
        && frameControlsValid
        && exportControlsValid
        && exportPathRulesValid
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
           << "PLAYER_PATH_MATCH="
           << (playerPathMatches ? "true" : "false") << '\n';
    output.flush();
    QCoreApplication::exit(verificationPassed ? 0 : 1);
#endif
}

void MainWindow::updatePlaybackControls()
{
    m_playButton->setEnabled(
        m_hasMedia && m_playbackState != QMediaPlayer::PlayingState);
    m_pauseButton->setEnabled(
        m_hasMedia && m_playbackState == QMediaPlayer::PlayingState);
    m_stopButton->setEnabled(
        m_hasMedia && m_playbackState != QMediaPlayer::StoppedState);
    m_progressSlider->setEnabled(m_hasMedia && m_duration > 0);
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
