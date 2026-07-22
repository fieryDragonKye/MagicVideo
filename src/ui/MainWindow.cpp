#include "ui/MainWindow.h"

#include "export/FrameExportService.h"
#include "export/FrameSequenceExportService.h"
#include "export/FrameSequenceVideoService.h"
#include "frame/FrameIndexService.h"
#include "media/MediaProbeService.h"
#include "player/VideoPlayerController.h"

#include <QAbstractItemView>
#include <QAbstractSpinBox>
#include <QApplication>
#include <QColor>
#include <QComboBox>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QDoubleSpinBox>
#include <QEvent>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QIcon>
#include <QIntValidator>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPalette>
#include <QProgressBar>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QRegularExpressionValidator>
#include <QScrollArea>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QSize>
#include <QSizePolicy>
#include <QSlider>
#include <QSplitter>
#include <QStringList>
#include <QTextEdit>
#include <QTextStream>
#include <QTimer>
#include <QVBoxLayout>
#include <QVideoFrame>
#include <QVideoFrameFormat>
#include <QVideoWidget>
#include <QVideoSink>
#include <QWidget>
#include <QDebug>
#include <QtGlobal>

#include <algorithm>
#include <cstdio>
#include <cmath>
#include <limits>
#include <utility>

namespace
{
constexpr int kProgressMaximum = 10000;
constexpr int kDefaultVolume = 100;
constexpr int kFrameSeekTimeoutMs = 1000;
constexpr int kFrameStepHoldThresholdMs = 300;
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
    , m_frameSequenceVideoService(
          new FrameSequenceVideoService(runtimeFfmpegPath(),
                                        runtimeFfprobePath(),
                                        this))
    , m_videoTranscodeService(
          new VideoTranscodeService(runtimeFfmpegPath(),
                                    runtimeFfprobePath(),
                                    this))
    , m_frameSeekTimeoutTimer(new QTimer(this))
    , m_frameStepHoldTimer(new QTimer(this))
{
    m_frameSeekTimeoutTimer->setSingleShot(true);
    connect(m_frameSeekTimeoutTimer,
            &QTimer::timeout,
            this,
            &MainWindow::handleFrameSeekTimeout);
    m_frameStepHoldTimer->setSingleShot(true);
    connect(m_frameStepHoldTimer,
            &QTimer::timeout,
            this,
            &MainWindow::handleFrameStepHoldTimeout);
    setupUi();
    installFrameStepEventFilters();
    m_isStyleLoaded = loadStyleSheet();
    setupIcons();
    connectUi();
    connectPlayerController();
    connectMediaProbeService();
    connectFrameIndexService();
    connectFrameExportService();
    connectFrameSequenceExportService();
    connectFrameSequenceVideoService();
    connectVideoTranscodeService();

    m_playerController->setVideoOutput(m_videoWidget);
    QTimer::singleShot(0, this, [this]() { connectVideoFrameSink(); });
    m_playerController->setVolume(m_volumeSlider->value());
    resetMediaInfo();
    resetFrameIndex();
    resetFrameExport();
    resetFrameSequenceExport();
    resetFrameSequenceVideoTask(true);
    resetVideoTranscodeTask(true);
    updatePlaybackControls();
    setupPlaybackDiagnostics();
    setupStartupVerification();
    setupMediaUiVerification();
    setupFrameSequenceVideoUiVerification();
    setupVideoTranscodeUiVerification();
    setupFrameStepKeyVerification();
    setupFrameDeliveryVerification();
}

MainWindow::~MainWindow()
{
    resetFrameSeekRequest();
    m_videoTranscodeService->cancel();
    m_frameSequenceVideoService->cancel();
    m_frameSequenceExportService->cancel();
    m_frameExportService->cancel();
    m_frameIndexService->cancel();
}

bool MainWindow::event(QEvent *event)
{
    if (event->type() == QEvent::WindowDeactivate
        || event->type() == QEvent::Hide
        || event->type() == QEvent::Close) {
        resetFrameSeekRequest();
    }
    if ((event->type() == QEvent::KeyPress
         || event->type() == QEvent::KeyRelease)
        && eventFilter(this, event)) {
        return true;
    }
    return QMainWindow::event(event);
}

bool MainWindow::eventFilter(QObject *watched, QEvent *event)
{
    if (event->type() != QEvent::KeyPress
        && event->type() != QEvent::KeyRelease) {
        return QMainWindow::eventFilter(watched, event);
    }

    auto *keyEvent = static_cast<QKeyEvent *>(event);
    FrameStepDirection direction = FrameStepDirection::None;
    if (keyEvent->key() == Qt::Key_D) {
        direction = FrameStepDirection::Backward;
    } else if (keyEvent->key() == Qt::Key_F) {
        direction = FrameStepDirection::Forward;
    } else {
        return QMainWindow::eventFilter(watched, event);
    }

    auto *watchedWidget = qobject_cast<QWidget *>(watched);
    if (!watchedWidget
        || (watchedWidget != this && !isAncestorOf(watchedWidget))) {
        return QMainWindow::eventFilter(watched, event);
    }

    const bool isKeyRelease = event->type() == QEvent::KeyRelease;
    if (isKeyRelease && !keyEvent->isAutoRepeat()) {
        handleFrameStepKeyReleased(direction);
    }

    if (QApplication::activeWindow() != this
        || QApplication::activeModalWidget()) {
        resetFrameSeekRequest();
        return QMainWindow::eventFilter(watched, event);
    }

    bool hasEditableFocus = false;
    for (QWidget *focusWidget = QApplication::focusWidget();
         focusWidget && focusWidget != this;
         focusWidget = focusWidget->parentWidget()) {
        if (qobject_cast<QLineEdit *>(focusWidget)
            || qobject_cast<QTextEdit *>(focusWidget)
            || qobject_cast<QPlainTextEdit *>(focusWidget)
            || qobject_cast<QAbstractSpinBox *>(focusWidget)) {
            hasEditableFocus = true;
            break;
        }
        auto *comboBox = qobject_cast<QComboBox *>(focusWidget);
        if (comboBox && comboBox->isEditable()) {
            hasEditableFocus = true;
            break;
        }
    }
    if (hasEditableFocus || keyEvent->modifiers() != Qt::NoModifier) {
        return QMainWindow::eventFilter(watched, event);
    }

    if (keyEvent->isAutoRepeat()) {
        return true;
    }
    if (!isKeyRelease) {
        handleFrameStepKeyPressed(direction);
    }
    return true;
}

void MainWindow::installFrameStepEventFilters()
{
    const QList<QWidget *> childWidgets = findChildren<QWidget *>();
    for (QWidget *childWidget : childWidgets) {
        childWidget->installEventFilter(this);
    }
}

void MainWindow::openVideo()
{
    resetFrameSeekRequest();
    if (m_isCreatingSequenceVideo
        || m_frameSequenceVideoService->isRunning()
        || m_isTranscoding
        || m_videoTranscodeService->isRunning()) {
        return;
    }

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
    if (m_isCreatingSequenceVideo
        || m_frameSequenceVideoService->isRunning()
        || m_isTranscoding
        || m_videoTranscodeService->isRunning()) {
        return false;
    }

    const QFileInfo videoFile(videoPath);
    if (!videoFile.exists() || !videoFile.isFile() || !videoFile.isReadable()) {
        QMessageBox::warning(this, tr("无法打开视频"),
                             tr("所选文件不存在、不是普通文件或不可读。"));
        return false;
    }

    const QString absolutePath = videoFile.absoluteFilePath();
    ++m_mediaGeneration;
    if (m_mediaGeneration == 0) {
        ++m_mediaGeneration;
    }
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
    resetVideoTranscodeTask(true);
    recordIndexedFileInfo();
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
    resetFrameSeekRequest();
    if (!m_hasMedia
        || m_isFrameSeekPending
        || m_isSequenceExporting
        || m_frameSequenceExportService->isRunning()
        || m_isCreatingSequenceVideo
        || m_frameSequenceVideoService->isRunning()
        || m_isTranscoding
        || m_videoTranscodeService->isRunning()) {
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
    if (!m_hasMedia
        || m_playbackState != QMediaPlayer::PlayingState
        || m_isTranscoding
        || m_videoTranscodeService->isRunning()) {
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
    if (!m_hasMedia
        || m_isTranscoding
        || m_videoTranscodeService->isRunning()) {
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
    stepFrameByDirection(FrameStepDirection::Backward);
}

void MainWindow::seekToNextFrame()
{
    stepFrameByDirection(FrameStepDirection::Forward);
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
        || m_frameSequenceExportService->isRunning()
        || m_isCreatingSequenceVideo
        || m_frameSequenceVideoService->isRunning()
        || m_isTranscoding
        || m_videoTranscodeService->isRunning()) {
        return;
    }

    if (hasIndexedFileChanged()) {
        invalidateChangedFrameIndex();
        return;
    }

    resetFrameSeekRequest();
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

void MainWindow::selectFrameSequenceVideoDirectory()
{
    if (m_isCreatingSequenceVideo
        || m_frameSequenceVideoService->isRunning()
        || m_isTranscoding
        || m_videoTranscodeService->isRunning()) {
        return;
    }

    resetFrameSeekRequest();
    QString initialDirectory = m_selectedSequenceVideoDirectory;
    if (initialDirectory.isEmpty() && !m_currentVideoPath.isEmpty()) {
        initialDirectory = QFileInfo(m_currentVideoPath).absolutePath();
    }
    const QString sequenceDirectory = QFileDialog::getExistingDirectory(
        this,
        tr("选择PNG图片序列目录"),
        initialDirectory,
        QFileDialog::ShowDirsOnly);
    if (sequenceDirectory.isEmpty()) {
        return;
    }

    resetFrameSequenceVideoTask(true);
    QString errorMessage;
    if (!setFrameSequenceVideoDirectory(sequenceDirectory, &errorMessage)) {
        setFrameSequenceVideoStatus(errorMessage);
    }
}

void MainWindow::selectFrameSequenceVideoOutput()
{
    if (m_selectedSequenceVideoDirectory.isEmpty()
        || m_isCreatingSequenceVideo
        || m_frameSequenceVideoService->isRunning()
        || m_isTranscoding
        || m_videoTranscodeService->isRunning()) {
        return;
    }

    resetFrameSeekRequest();
    QString outputPath = QFileDialog::getSaveFileName(
        this,
        tr("选择无声MP4输出路径"),
        m_selectedSequenceVideoOutputPath,
        tr("MP4 视频 (*.mp4)"),
        nullptr,
        QFileDialog::DontConfirmOverwrite);
    if (outputPath.isEmpty()) {
        return;
    }

    outputPath = mp4PathWithSuffix(outputPath);
    if (QFileInfo(outputPath).suffix().compare(
            QStringLiteral("mp4"), Qt::CaseInsensitive) != 0) {
        setFrameSequenceVideoStatus(tr("输出文件扩展名必须为.mp4。"));
        return;
    }

    const QFileInfo outputInfo(outputPath);
    if (outputInfo.exists()) {
        setFrameSequenceVideoStatus(
            tr("输出MP4已存在，请重新选择文件名。"));
        return;
    }
    const QFileInfo outputParentInfo(outputInfo.absolutePath());
    if (!outputParentInfo.exists() || !outputParentInfo.isDir()) {
        setFrameSequenceVideoStatus(tr("输出父目录不存在或不是目录。"));
        return;
    }

    m_selectedSequenceVideoOutputPath = QFileInfo(outputPath)
                                            .absoluteFilePath();
    const QString nativePath = QDir::toNativeSeparators(
        m_selectedSequenceVideoOutputPath);
    m_sequenceVideoOutputEdit->setText(nativePath);
    m_sequenceVideoOutputEdit->setToolTip(nativePath);
    setFrameSequenceVideoStatus(tr("已选择输出MP4。"));
    updateFrameSequenceVideoControls();
}

void MainWindow::createFrameSequenceVideo()
{
    if (m_isExporting
        || m_frameExportService->isRunning()
        || m_isSequenceExporting
        || m_frameSequenceExportService->isRunning()
        || m_isCreatingSequenceVideo
        || m_frameSequenceVideoService->isRunning()
        || m_isTranscoding
        || m_videoTranscodeService->isRunning()) {
        return;
    }

    QString sequenceDirectory;
    QString outputFilePath;
    QString errorMessage;
    if (!validateFrameSequenceVideoSelection(&sequenceDirectory,
                                             &outputFilePath,
                                             &errorMessage)) {
        setFrameSequenceVideoStatus(errorMessage);
        return;
    }

    resetFrameSeekRequest();
    m_isSeeking = false;
    if (m_playbackState == QMediaPlayer::PlayingState) {
        m_playerController->pause();
    }

    m_activeSequenceVideoDirectory = sequenceDirectory;
    m_activeSequenceVideoOutputPath = outputFilePath;
    m_isCreatingSequenceVideo = true;
    m_isCancelingSequenceVideo = false;
    m_sequenceVideoEncodedFrames = 0;
    m_sequenceVideoTotalFrames = 0;
    m_sequenceVideoOutputTimeUs = 0;
    m_sequenceVideoTotalDurationUs = 0;
    m_sequenceVideoProgressBar->setValue(0);
    m_sequenceVideoCountLabel->setText(tr("已处理：0 / 0帧"));
    m_sequenceVideoTimeLabel->setText(
        tr("输出时间：00:00:00.000 / 00:00:00.000"));
    m_sequenceVideoResultEdit->clear();
    m_sequenceVideoResultEdit->setToolTip(QString());
    setFrameSequenceVideoStatus(tr("正在检查图片序列……"));
    setStatusText(tr("图片序列生成视频期间已暂停播放，以减少性能占用。"));
    updatePlaybackControls();
    m_frameSequenceVideoService->createVideo(sequenceDirectory,
                                             outputFilePath);
}

void MainWindow::cancelFrameSequenceVideo()
{
    if (!m_isCreatingSequenceVideo
        || m_isCancelingSequenceVideo
        || !m_frameSequenceVideoService->isRunning()) {
        return;
    }

    m_isCancelingSequenceVideo = true;
    setFrameSequenceVideoStatus(tr("正在取消视频生成……"));
    updatePlaybackControls();
    m_frameSequenceVideoService->cancel();
}

void MainWindow::selectTranscodeOutput()
{
    if (!m_hasMediaInfo
        || m_mediaInfo.filePath != m_currentVideoPath
        || m_isExporting
        || m_frameExportService->isRunning()
        || m_isSequenceExporting
        || m_frameSequenceExportService->isRunning()
        || m_isCreatingSequenceVideo
        || m_frameSequenceVideoService->isRunning()
        || m_isTranscoding
        || m_videoTranscodeService->isRunning()) {
        return;
    }

    resetFrameSeekRequest();
    const QString suffix = transcodeOutputSuffix();
    const QString filter = suffix == QStringLiteral("mp4")
        ? tr("MP4 视频 (*.mp4)")
        : suffix == QStringLiteral("mkv")
            ? tr("MKV 视频 (*.mkv)")
            : tr("MOV 视频 (*.mov)");
    QString outputPath = QFileDialog::getSaveFileName(
        this,
        tr("选择转码输出文件"),
        m_selectedTranscodeOutputPath.isEmpty()
            ? defaultTranscodeOutputPath()
            : m_selectedTranscodeOutputPath,
        filter,
        nullptr,
        QFileDialog::DontConfirmOverwrite);
    if (outputPath.isEmpty()) {
        return;
    }

    outputPath = transcodePathWithSuffix(outputPath, suffix);
    const QFileInfo outputInfo(outputPath);
    if (outputInfo.exists()) {
        setVideoTranscodeStatus(tr("输出文件已经存在，请重新选择。"));
        return;
    }
    const QFileInfo outputParentInfo(outputInfo.absolutePath());
    if (!outputParentInfo.exists()
        || !outputParentInfo.isDir()
        || !outputParentInfo.isWritable()) {
        setVideoTranscodeStatus(tr("输出父目录不存在或不可写。"));
        return;
    }
    if (QString::compare(QDir::cleanPath(outputInfo.absoluteFilePath()),
                         QDir::cleanPath(m_currentVideoPath),
                         Qt::CaseInsensitive) == 0) {
        setVideoTranscodeStatus(tr("输入视频和输出文件不能相同。"));
        return;
    }

    m_selectedTranscodeOutputPath = outputInfo.absoluteFilePath();
    const QString nativePath = QDir::toNativeSeparators(
        m_selectedTranscodeOutputPath);
    m_transcodeOutputEdit->setText(nativePath);
    m_transcodeOutputEdit->setToolTip(nativePath);
    m_transcodeResultEdit->clear();
    m_transcodeResultEdit->setToolTip(QString());
    setVideoTranscodeStatus(tr("已准备转码。"));
    updateVideoTranscodeControls();
}

void MainWindow::startVideoTranscode()
{
    if (m_isExporting
        || m_frameExportService->isRunning()
        || m_isSequenceExporting
        || m_frameSequenceExportService->isRunning()
        || m_isCreatingSequenceVideo
        || m_frameSequenceVideoService->isRunning()
        || m_isTranscoding
        || m_videoTranscodeService->isRunning()) {
        return;
    }

    resetFrameSeekRequest();
    setVideoTranscodeStatus(tr("正在检查输入视频和输出设置……"));
    VideoTranscodeRequest request;
    QString errorMessage;
    if (!validateTranscodeRequest(&request, &errorMessage)) {
        setVideoTranscodeStatus(errorMessage);
        updateVideoTranscodeControls();
        return;
    }
    if (hasTranscodeSourceFileChanged()) {
        clearIndexedFileInfo();
        setVideoTranscodeStatus(
            tr("视频文件已发生变化，请重新打开后再转码"));
        updateVideoTranscodeControls();
        return;
    }

    if (isTranscodeUpscaling()) {
        const QMessageBox::StandardButton answer = QMessageBox::question(
            this,
            tr("确认放大视频"),
            tr("当前设置会放大视频分辨率。放大不会增加真实画面细节，"
               "并可能降低清晰度，同时显著增加编码时间和文件大小。是否继续？"),
            QMessageBox::Yes | QMessageBox::No,
            QMessageBox::No);
        if (answer != QMessageBox::Yes) {
            setVideoTranscodeStatus(tr("已准备转码。"));
            return;
        }
    }

    resetFrameSeekRequest();
    m_isSeeking = false;
    if (m_playbackState == QMediaPlayer::PlayingState) {
        m_playerController->pause();
    }

    m_activeTranscodeRequest = request;
    m_isTranscoding = true;
    m_isCancelingTranscode = false;
    m_transcodeProcessedFrames = 0;
    m_transcodeOutputTimeUs = 0;
    m_transcodeTotalDurationUs = 0;
    m_transcodeProgressBar->setValue(0);
    m_transcodeFrameCountLabel->setText(tr("已处理：0帧"));
    m_transcodeTimeLabel->setText(
        tr("输出时间：00:00:00.000 / 00:00:00.000"));
    m_transcodeResultEdit->clear();
    m_transcodeResultEdit->setToolTip(QString());
    setVideoTranscodeStatus(tr("正在检查输入视频和输出设置……"));
    setStatusText(tr("视频转码期间已暂停播放，以减少性能占用。"));
    updatePlaybackControls();
    m_videoTranscodeService->transcode(request);
}

void MainWindow::cancelVideoTranscode()
{
    if (!m_isTranscoding
        || m_isCancelingTranscode
        || !m_videoTranscodeService->isRunning()) {
        return;
    }

    m_isCancelingTranscode = true;
    setVideoTranscodeStatus(tr("正在取消视频转码……"));
    updatePlaybackControls();
    m_videoTranscodeService->cancel();
}

void MainWindow::handleTranscodeFormatChanged()
{
    const QString suffix = transcodeOutputSuffix();
    if (!m_selectedTranscodeOutputPath.isEmpty()) {
        m_selectedTranscodeOutputPath = QFileInfo(
            transcodePathWithSuffix(m_selectedTranscodeOutputPath, suffix))
                                            .absoluteFilePath();
    } else if (!m_currentVideoPath.isEmpty()) {
        m_selectedTranscodeOutputPath = defaultTranscodeOutputPath();
    }

    const QString nativePath = QDir::toNativeSeparators(
        m_selectedTranscodeOutputPath);
    m_transcodeOutputEdit->setText(nativePath);
    m_transcodeOutputEdit->setToolTip(nativePath);
    m_transcodeResultEdit->clear();
    m_transcodeResultEdit->setToolTip(QString());
    updateVideoTranscodeControls();
}

void MainWindow::handleTranscodeResolutionChanged()
{
    updateEstimatedTranscodeSize();
    updateVideoTranscodeControls();
}

void MainWindow::handleTranscodeFrameRateChanged()
{
    const bool keepsFrameRate = m_transcodeFrameRateCombo
        && m_transcodeFrameRateCombo->currentData().toDouble() == 0.0;
    m_transcodeFrameRateHintLabel->setText(
        keepsFrameRate
            ? tr("保持原始时间戳/VFR。")
            : tr("将输出固定帧率视频，可能发生补帧或丢帧。"));
    updateVideoTranscodeControls();
}

void MainWindow::handleMuteToggled(bool muted)
{
    m_playerController->setMuted(
        m_isFrameSeekAudioSuppressed ? true : muted);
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
        && !m_frameSequenceExportService->isRunning()
        && !m_isCreatingSequenceVideo
        && !m_frameSequenceVideoService->isRunning()
        && !m_isTranscoding
        && !m_videoTranscodeService->isRunning()) {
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
        || m_frameSequenceExportService->isRunning()
        || m_isCreatingSequenceVideo
        || m_frameSequenceVideoService->isRunning()
        || m_isTranscoding
        || m_videoTranscodeService->isRunning()) {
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
    if (!m_isFrameSeekPending) {
        updateCurrentFrame(m_position);
        return;
    }

    const qint64 safePosition = qBound<qint64>(
        0,
        m_position,
        std::numeric_limits<qint64>::max() / 1000);
    const qint64 mappedInternalFrame = findInternalFrameAtTime(
        m_frameIndex, safePosition * 1000);
    if (toUiFrameNumber(mappedInternalFrame)
        == m_activeSeekUiFrameNumber) {
        m_hasFrameSeekPositionReached = true;
    }
    tryFinishFrameSeekRequest();
}

void MainWindow::handleVideoFrameChanged(const QVideoFrame &frame)
{
    recordVideoFrameTiming();
    if (!frame.isValid()) {
        return;
    }

    ++m_videoFrameSerial;
    if (!m_isFrameSeekPending
        || m_activeFrameSeekRequestId == 0
        || m_activeSeekVideoPath != m_currentVideoPath
        || m_activeSeekMediaGeneration != m_mediaGeneration
        || m_videoFrameSerial <= m_activeSeekFirstVideoFrameSerial) {
        return;
    }

    const quint64 requestId = m_activeFrameSeekRequestId;
    const QString requestVideoPath = m_activeSeekVideoPath;
    const qint64 targetUiFrameNumber = m_activeSeekUiFrameNumber;
    const qint64 startTimeUs = frame.startTime();
    qint64 actualInternalFrameIndex = -1;
    qint64 normalizedTimeUs = -1;
    if (startTimeUs < 0
        || !mapVideoFrameTimestamp(startTimeUs,
                                   targetUiFrameNumber,
                                   &actualInternalFrameIndex,
                                   &normalizedTimeUs)
        || requestId != m_activeFrameSeekRequestId
        || requestVideoPath != m_currentVideoPath) {
        return;
    }

    const qint64 actualUiFrameNumber = toUiFrameNumber(
        actualInternalFrameIndex);
    updateCurrentFrameFromInternalIndex(actualInternalFrameIndex);
    m_activeSeekDeliveredStartTimeUs = startTimeUs;
    m_activeSeekDeliveredNormalizedTimeUs = normalizedTimeUs;
    m_activeSeekDeliveredUiFrameNumber = actualUiFrameNumber;
    m_hasFrameSeekTargetFrameDelivered =
        actualUiFrameNumber == targetUiFrameNumber;
    if (m_hasFrameSeekTargetFrameDelivered
        && m_isFrameSeekDecodePulse) {
        stopFrameSeekDecodePulse();
    }
    logPlaybackDiagnostic(
        QStringLiteral(
            "FRAME_SEEK_VIDEO_DELIVERED request=%1 target_ui=%2 "
            "actual_ui=%3 start_us=%4 normalized_us=%5 position_ms=%6")
            .arg(requestId)
            .arg(targetUiFrameNumber)
            .arg(actualUiFrameNumber)
            .arg(startTimeUs)
            .arg(normalizedTimeUs)
            .arg(m_position));
    tryFinishFrameSeekRequest();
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
    const bool isInternalDecodePulseTransition = m_isFrameSeekPending
        && m_isFrameSeekDecodePulse
        && (state == QMediaPlayer::PlayingState
            || state == QMediaPlayer::PausedState);
    if (isInternalDecodePulseTransition) {
        logPlaybackDiagnostic(
            QStringLiteral(
                "FRAME_SEEK_INTERNAL_PLAYBACK_STATE state=%1 "
                "position_ms=%2 request=%3")
                .arg(playbackStateText(state))
                .arg(m_position)
                .arg(m_activeFrameSeekRequestId));
        return;
    }

    m_playbackState = state;
    if (state == QMediaPlayer::PlayingState
        || state == QMediaPlayer::StoppedState) {
        resetFrameSeekRequest();
    }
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
    if (m_isCreatingSequenceVideo
        || m_frameSequenceVideoService->isRunning()) {
        setStatusText(tr("图片序列生成视频期间已暂停播放，以减少性能占用。"));
        return;
    }
    if (m_isTranscoding || m_videoTranscodeService->isRunning()) {
        setStatusText(tr("视频转码期间已暂停播放，以减少性能占用。"));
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

    if (m_isFrameSeekPending
        && m_isFrameSeekDecodePulse
        && (status == QMediaPlayer::StalledMedia
            || status == QMediaPlayer::BufferingMedia
            || status == QMediaPlayer::BufferedMedia)) {
        return;
    }

    switch (status) {
    case QMediaPlayer::NoMedia:
        resetFrameSeekRequest();
        m_hasMedia = false;
        setStatusText(tr("未加载视频"));
        break;
    case QMediaPlayer::LoadingMedia:
        resetFrameSeekRequest();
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
        if (!m_isFrameSeekPending) {
            updateCurrentFrame(std::numeric_limits<qint64>::max() / 1000);
        }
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
    } else if (m_isCreatingSequenceVideo
               || m_frameSequenceVideoService->isRunning()) {
        setStatusText(tr("图片序列生成视频期间已暂停播放，以减少性能占用。"));
    } else if (m_isTranscoding
               || m_videoTranscodeService->isRunning()) {
        setStatusText(tr("视频转码期间已暂停播放，以减少性能占用。"));
    }
    completeMediaUiVerification();
    completeVideoTranscodeUiVerification();
    completeFrameStepKeyVerification();
    startFrameDeliveryVerification();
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

    logTaskError(tr("视频播放"), errorMessage);
    const QString message = conciseUiError(
        errorMessage, tr("无法播放所选视频，请检查文件是否有效。"));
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
    updateTranscodeInputDisplay();
    updateEstimatedTranscodeSize();
    setVideoTranscodeStatus(tr("已准备转码。"));
    updateVideoTranscodeControls();
    completeVideoTranscodeUiVerification();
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
    logTaskError(tr("媒体信息探测"), message);
    setMediaInfoStatus(
        tr("媒体信息读取失败：%1")
            .arg(conciseUiError(message, tr("无法读取媒体信息。"))));
    setVideoTranscodeStatus(tr("媒体信息读取失败，暂不能转码。"));
    updateTranscodeInputDisplay();
    updateVideoTranscodeControls();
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
    if (!m_currentVideoPath.isEmpty()) {
        setVideoTranscodeStatus(tr("媒体信息读取已取消，暂不能转码。"));
        updateVideoTranscodeControls();
    }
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
    completeFrameStepKeyVerification();
    startFrameDeliveryVerification();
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
    resetFrameSequenceRange();
    logTaskError(tr("帧索引"), message);
    setFrameIndexStatus(
        tr("帧索引建立失败：%1")
            .arg(conciseUiError(message, tr("无法建立精确帧索引。"))));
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
    logTaskError(tr("单帧导出"), message);
    setExportStatus(tr("第%1帧导出失败：%2")
                        .arg(uiFrameNumber)
                        .arg(conciseUiError(message,
                                           tr("无法导出所选帧。"))));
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
    logTaskError(tr("连续帧导出"), message);
    setFrameSequenceExportStatus(
        tr("连续帧导出失败：%1")
            .arg(conciseUiError(message, tr("无法导出连续帧。"))));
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

void MainWindow::handleVideoCreationStarted(
    const QString &sequenceDirectory,
    const QString &outputFilePath,
    qint64 totalFrames,
    qint64 totalDurationUs)
{
    if (m_isCancelingSequenceVideo
        || !isCurrentFrameSequenceVideoTask(sequenceDirectory,
                                         outputFilePath)) {
        updatePlaybackControls();
        return;
    }

    m_sequenceVideoTotalFrames = qMax<qint64>(0, totalFrames);
    m_sequenceVideoTotalDurationUs = qMax<qint64>(0, totalDurationUs);
    m_sequenceVideoCountLabel->setText(
        tr("已处理：0 / %1帧").arg(m_sequenceVideoTotalFrames));
    m_sequenceVideoTimeLabel->setText(
        tr("输出时间：%1 / %2")
            .arg(formatDurationUs(0),
                 formatDurationUs(m_sequenceVideoTotalDurationUs)));
    setFrameSequenceVideoStatus(tr("正在生成无声视频……"));
}

void MainWindow::handleVideoCreationProgress(qint64 encodedFrames,
                                             qint64 totalFrames,
                                             qint64 outputTimeUs,
                                             qint64 totalDurationUs)
{
    if (!m_isCreatingSequenceVideo
        || m_isCancelingSequenceVideo
        || !m_frameSequenceVideoService->isRunning()
        || totalFrames <= 0
        || totalFrames != m_sequenceVideoTotalFrames
        || totalDurationUs != m_sequenceVideoTotalDurationUs) {
        return;
    }

    const qint64 safeEncodedFrames = qBound<qint64>(
        0, encodedFrames, totalFrames);
    const qint64 safeOutputTimeUs = qBound<qint64>(
        0, outputTimeUs, qMax<qint64>(0, totalDurationUs));
    const int percentage = static_cast<int>(
        static_cast<long double>(safeEncodedFrames) * 100.0L
        / static_cast<long double>(totalFrames));

    m_sequenceVideoEncodedFrames = safeEncodedFrames;
    m_sequenceVideoOutputTimeUs = safeOutputTimeUs;
    m_sequenceVideoProgressBar->setValue(qBound(0, percentage, 100));
    m_sequenceVideoCountLabel->setText(
        tr("已处理：%1 / %2帧").arg(safeEncodedFrames).arg(totalFrames));
    m_sequenceVideoTimeLabel->setText(
        tr("输出时间：%1 / %2")
            .arg(formatDurationUs(safeOutputTimeUs),
                 formatDurationUs(totalDurationUs)));
}

void MainWindow::handleVideoCreationSucceeded(
    const QString &sequenceDirectory,
    const QString &outputFilePath,
    qint64 totalFrames,
    qint64 expectedDurationUs,
    qint64 actualDurationUs)
{
    if (m_isCancelingSequenceVideo
        || !isCurrentFrameSequenceVideoTask(sequenceDirectory,
                                         outputFilePath)) {
        updatePlaybackControls();
        return;
    }

    m_sequenceVideoEncodedFrames = qMax<qint64>(0, totalFrames);
    m_sequenceVideoTotalFrames = qMax<qint64>(0, totalFrames);
    m_sequenceVideoOutputTimeUs = qMax<qint64>(0, actualDurationUs);
    m_sequenceVideoTotalDurationUs = qMax<qint64>(0, expectedDurationUs);
    m_sequenceVideoProgressBar->setValue(100);
    m_sequenceVideoCountLabel->setText(
        tr("已处理：%1 / %1帧").arg(m_sequenceVideoTotalFrames));
    m_sequenceVideoTimeLabel->setText(
        tr("输出时间：%1 / %2")
            .arg(formatDurationUs(m_sequenceVideoOutputTimeUs),
                 formatDurationUs(m_sequenceVideoTotalDurationUs)));
    setFrameSequenceVideoStatus(
        tr("已成功生成无声MP4，共%1帧。")
            .arg(m_sequenceVideoTotalFrames));
    const QString nativeOutputPath = QDir::toNativeSeparators(
        outputFilePath);
    m_sequenceVideoResultEdit->setText(nativeOutputPath);
    m_sequenceVideoResultEdit->setToolTip(nativeOutputPath);
    setStatusText(tr("无声视频生成完成，播放保持暂停。"));
    finishFrameSequenceVideoTask();
}

void MainWindow::handleVideoCreationFailed(
    const QString &sequenceDirectory,
    const QString &outputFilePath,
    const QString &message)
{
    if (!isCurrentFrameSequenceVideoTask(sequenceDirectory,
                                         outputFilePath)) {
        updatePlaybackControls();
        return;
    }

    logTaskError(tr("图片序列生成视频"), message);
    setFrameSequenceVideoStatus(
        tr("视频生成失败：%1")
            .arg(conciseUiError(message, tr("无法生成无声视频。"))));
    m_sequenceVideoResultEdit->clear();
    m_sequenceVideoResultEdit->setToolTip(QString());
    setStatusText(tr("无声视频生成已结束，播放保持暂停。"));
    finishFrameSequenceVideoTask();
}

void MainWindow::handleVideoCreationCanceled(
    const QString &sequenceDirectory,
    const QString &outputFilePath)
{
    if (!m_isCancelingSequenceVideo
        || !isCurrentFrameSequenceVideoTask(sequenceDirectory,
                                             outputFilePath)) {
        updatePlaybackControls();
        return;
    }

    setFrameSequenceVideoStatus(tr("视频生成已取消。"));
    m_sequenceVideoResultEdit->clear();
    m_sequenceVideoResultEdit->setToolTip(QString());
    setStatusText(tr("无声视频生成已取消，播放保持暂停。"));
    finishFrameSequenceVideoTask();
}

void MainWindow::handleTranscodeStarted(
    const VideoTranscodeRequest &request,
    qint64 totalDurationUs,
    bool isUpscaling)
{
    if (m_isCancelingTranscode || !isCurrentTranscodeTask(request)) {
        updatePlaybackControls();
        return;
    }

    m_transcodeTotalDurationUs = qMax<qint64>(0, totalDurationUs);
    m_transcodeTimeLabel->setText(
        tr("输出时间：%1 / %2")
            .arg(formatDurationUs(0),
                 formatDurationUs(m_transcodeTotalDurationUs)));
    setVideoTranscodeStatus(
        isUpscaling
            ? tr("正在进行视频转码……当前任务包含分辨率放大。")
            : tr("正在进行视频转码……"));
}

void MainWindow::handleTranscodeProgress(qint64 processedFrames,
                                         qint64 outputTimeUs,
                                         qint64 totalDurationUs)
{
    if (!m_isTranscoding
        || m_isCancelingTranscode
        || !m_videoTranscodeService->isRunning()
        || totalDurationUs <= 0
        || (m_transcodeTotalDurationUs > 0
            && totalDurationUs != m_transcodeTotalDurationUs)) {
        return;
    }

    const qint64 safeOutputTimeUs = qBound<qint64>(
        0, outputTimeUs, totalDurationUs);
    const qint64 safeProcessedFrames = qMax<qint64>(0, processedFrames);
    const int percentage = static_cast<int>(qBound<long double>(
        0.0L,
        static_cast<long double>(safeOutputTimeUs) * 100.0L
            / static_cast<long double>(totalDurationUs),
        100.0L));

    m_transcodeProcessedFrames = safeProcessedFrames;
    m_transcodeOutputTimeUs = safeOutputTimeUs;
    m_transcodeTotalDurationUs = totalDurationUs;
    m_transcodeProgressBar->setValue(percentage);
    m_transcodeFrameCountLabel->setText(
        tr("已处理：%1帧").arg(safeProcessedFrames));
    m_transcodeTimeLabel->setText(
        tr("输出时间：%1 / %2")
            .arg(formatDurationUs(safeOutputTimeUs),
                 formatDurationUs(totalDurationUs)));
}

void MainWindow::handleTranscodeSucceeded(
    const VideoTranscodeRequest &request,
    const VideoTranscodeResult &result)
{
    if (m_isCancelingTranscode || !isCurrentTranscodeTask(request)) {
        updatePlaybackControls();
        return;
    }

    const qint64 finalDurationUs = m_transcodeTotalDurationUs > 0
        ? m_transcodeTotalDurationUs
        : qMax<qint64>(0, result.inputDurationUs);
    m_transcodeProcessedFrames = qMax<qint64>(0,
                                               result.outputFrameCount);
    m_transcodeOutputTimeUs = finalDurationUs;
    m_transcodeTotalDurationUs = finalDurationUs;
    m_transcodeProgressBar->setValue(100);
    m_transcodeFrameCountLabel->setText(
        tr("已处理：%1帧").arg(m_transcodeProcessedFrames));
    m_transcodeTimeLabel->setText(
        tr("输出时间：%1 / %1").arg(formatDurationUs(finalDurationUs)));
    setVideoTranscodeStatus(tr("视频转码完成。"));
    const QString nativeOutputPath = QDir::toNativeSeparators(
        result.outputFilePath);
    m_transcodeResultEdit->setText(nativeOutputPath);
    m_transcodeResultEdit->setToolTip(nativeOutputPath);
    setStatusText(tr("视频转码完成，播放保持暂停。"));
    finishVideoTranscodeTask();
}

void MainWindow::handleTranscodeFailed(
    const VideoTranscodeRequest &request,
    const QString &message)
{
    if (!isCurrentTranscodeTask(request)) {
        updatePlaybackControls();
        return;
    }

    logTaskError(tr("视频转码"), message);
    setVideoTranscodeStatus(
        tr("视频转码失败：%1")
            .arg(conciseUiError(message, tr("视频编码失败。"))));
    m_transcodeResultEdit->clear();
    m_transcodeResultEdit->setToolTip(QString());
    setStatusText(tr("视频转码已结束，播放保持暂停。"));
    finishVideoTranscodeTask();
}

void MainWindow::handleTranscodeCanceled(
    const VideoTranscodeRequest &request)
{
    if (!m_isCancelingTranscode || !isCurrentTranscodeTask(request)) {
        updatePlaybackControls();
        return;
    }

    setVideoTranscodeStatus(tr("视频转码已取消。"));
    m_transcodeResultEdit->clear();
    m_transcodeResultEdit->setToolTip(QString());
    setStatusText(tr("视频转码已取消，播放保持暂停。"));
    finishVideoTranscodeTask();
}

void MainWindow::handleFrameSeekTimeout()
{
    if (!m_isFrameSeekPending) {
        return;
    }

    qint64 sinkStartTimeUs = -1;
    if (QVideoSink *videoSink = m_videoWidget->videoSink()) {
        const QVideoFrame currentFrame = videoSink->videoFrame();
        if (currentFrame.isValid()) {
            sinkStartTimeUs = currentFrame.startTime();
        }
    }
    logPlaybackDiagnostic(
        QStringLiteral(
            "FRAME_SEEK_TIMEOUT request=%1 active_ui=%2 queued_ui=%3 "
            "position_reached=%4 frame_delivered=%5 actual_ms=%6 "
            "delivered_start_us=%7 delivered_ui=%8 video_serial=%9 "
            "sink_start_us=%10 %11")
            .arg(m_activeFrameSeekRequestId)
            .arg(m_activeSeekUiFrameNumber)
            .arg(m_queuedSeekUiFrameNumber)
            .arg(m_hasFrameSeekPositionReached)
            .arg(m_hasFrameSeekTargetFrameDelivered)
            .arg(m_position)
            .arg(m_activeSeekDeliveredStartTimeUs)
            .arg(m_activeSeekDeliveredUiFrameNumber)
            .arg(m_videoFrameSerial)
            .arg(sinkStartTimeUs)
            .arg(playbackDiagnosticTaskState()));
    setStatusText(tr("未能确认目标画面，已停止连续逐帧。"));
    resetFrameSeekRequest();
    updatePlaybackControls();
#ifndef NDEBUG
    if (m_isFrameDeliveryVerificationPending) {
        m_isFrameDeliveryVerificationPending = false;
        QTextStream errorOutput(stderr);
        errorOutput << "FRAME_DELIVERY_RESULT=failure\n"
                    << "ERROR=Frame delivery was not confirmed before "
                       "the seek timeout.\n";
        errorOutput.flush();
        QCoreApplication::exit(1);
    }
#endif
}

void MainWindow::handleFrameStepHoldTimeout()
{
    m_frameStepHoldTimer->stop();
    if (!isFrameStepDirectionHeld(m_frameStepDirection)
        || !canUseFrameStepKeys()) {
        clearFrameStepKeyState();
        return;
    }

    m_isFrameStepContinuous = true;
    logPlaybackDiagnostic(
        QStringLiteral("FRAME_STEP_HOLD_STARTED direction=%1 current_ui=%2")
            .arg(m_frameStepDirection == FrameStepDirection::Backward
                     ? QStringLiteral("backward")
                     : QStringLiteral("forward"))
            .arg(m_currentUiFrameNumber));
    if (!m_isFrameSeekPending) {
        requestHeldFrameStep();
    }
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

QString MainWindow::mp4PathWithSuffix(const QString &outputPath)
{
    if (!QFileInfo(outputPath).suffix().isEmpty()) {
        return outputPath;
    }

    return outputPath + QStringLiteral(".mp4");
}

QString MainWindow::formatDurationUs(qint64 durationUs)
{
    const qint64 totalMilliseconds = qMax<qint64>(0, durationUs) / 1000;
    const qint64 hours = totalMilliseconds / 3600000;
    const qint64 minutes = (totalMilliseconds % 3600000) / 60000;
    const qint64 seconds = (totalMilliseconds % 60000) / 1000;
    const qint64 milliseconds = totalMilliseconds % 1000;

    return QStringLiteral("%1:%2:%3.%4")
        .arg(hours, 2, 10, QLatin1Char('0'))
        .arg(minutes, 2, 10, QLatin1Char('0'))
        .arg(seconds, 2, 10, QLatin1Char('0'))
        .arg(milliseconds, 3, 10, QLatin1Char('0'));
}

QString MainWindow::transcodePathWithSuffix(const QString &outputPath,
                                            const QString &suffix)
{
    const QFileInfo outputInfo(outputPath);
    QString baseName = outputInfo.completeBaseName();
    if (baseName.isEmpty()) {
        baseName = QStringLiteral("output");
    }
    return QDir(outputInfo.absolutePath()).filePath(
        QStringLiteral("%1.%2").arg(baseName, suffix.toLower()));
}

QString MainWindow::conciseUiError(const QString &message,
                                   const QString &fallbackMessage)
{
    if (message.contains(QStringLiteral("HDR"), Qt::CaseInsensitive)) {
        return tr("暂不支持HDR视频。");
    }
    if (message.contains(QStringLiteral("旋转"))) {
        return tr("暂不支持该旋转信息。");
    }
    if (message.contains(QStringLiteral("没有有效视频流"))) {
        return tr("输入视频没有有效视频流。");
    }
    if (message.contains(QStringLiteral("无法启动"))
        || message.contains(QStringLiteral("FailedToStart"),
                            Qt::CaseInsensitive)) {
        return tr("媒体处理工具启动失败。");
    }
    if (message.contains(QStringLiteral("连续60秒"))
        || message.contains(QStringLiteral("超时"))) {
        return tr("媒体处理超时，请重试。");
    }
    if (message.contains(QStringLiteral("输出"))
        && message.contains(QStringLiteral("验证"))) {
        return tr("输出验证失败。");
    }

    QString firstLine = message;
    firstLine.replace(QLatin1Char('\r'), QLatin1Char('\n'));
    firstLine = firstLine.section(QLatin1Char('\n'), 0, 0).trimmed();
    if (firstLine.isEmpty()) {
        return fallbackMessage;
    }

    const QString lowerMessage = message.toLower();
    const bool containsTechnicalDiagnostic = message.contains(QLatin1Char('\n'))
        || lowerMessage.contains(QStringLiteral("ffmpeg"))
        || lowerMessage.contains(QStringLiteral("ffprobe"))
        || lowerMessage.contains(QStringLiteral("libx264"))
        || lowerMessage.contains(QStringLiteral("avcodec"))
        || lowerMessage.contains(QStringLiteral("avformat"))
        || lowerMessage.contains(QStringLiteral("invalid argument"))
        || lowerMessage.contains(QStringLiteral("conversion failed"))
        || lowerMessage.contains(QStringLiteral("error while"))
        || lowerMessage.contains(QStringLiteral("process crashed"));
    if (containsTechnicalDiagnostic) {
        return fallbackMessage;
    }

    bool containsChineseCharacter = false;
    for (const QChar character : firstLine) {
        const ushort unicode = character.unicode();
        if (unicode >= 0x3400 && unicode <= 0x9fff) {
            containsChineseCharacter = true;
            break;
        }
    }
    if (!containsChineseCharacter) {
        return fallbackMessage;
    }

    constexpr qsizetype kMaximumUiErrorLength = 120;
    if (firstLine.size() > kMaximumUiErrorLength) {
        firstLine = firstLine.first(kMaximumUiErrorLength)
            + QStringLiteral("…");
    }
    return firstLine;
}

void MainWindow::logTaskError(const QString &taskName,
                              const QString &message)
{
#ifndef NDEBUG
    QTextStream errorOutput(stderr);
    errorOutput << "[VideoMagic][" << taskName << "] " << message << '\n';
    errorOutput.flush();
#else
    Q_UNUSED(taskName);
    Q_UNUSED(message);
#endif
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
    auto *stageLabel = new QLabel(tr("阶段 6B"), headerFrame);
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
    sideLayout->addWidget(createFrameSequenceVideoCard(sideContent));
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
    card->setObjectName(QStringLiteral("videoTranscodeCard"));
    card->setProperty("card", true);
    auto *cardLayout = new QVBoxLayout(card);
    auto *formLayout = new QFormLayout;
    cardLayout->setContentsMargins(12, 12, 12, 12);
    cardLayout->setSpacing(10);
    cardLayout->addWidget(
        createCardHeader(tr("转码设置"),
                         QStringLiteral(":/icons/convert.svg"),
                         tr("H.264 / AAC"),
                         card));

    m_transcodeInputEdit = new QLineEdit(card);
    m_transcodeInputEdit->setObjectName(
        QStringLiteral("transcodeInputEdit"));
    m_transcodeInputEdit->setReadOnly(true);
    m_transcodeInputEdit->setPlaceholderText(tr("请先打开一个视频"));
    formLayout->addRow(tr("输入视频"), m_transcodeInputEdit);

    m_transcodeSourceInfoLabel = new QLabel(tr("尚无输入视频"), card);
    m_transcodeSourceInfoLabel->setObjectName(
        QStringLiteral("transcodeSourceInfoLabel"));
    m_transcodeSourceInfoLabel->setProperty("role", QStringLiteral("muted"));
    m_transcodeSourceInfoLabel->setWordWrap(true);

    m_transcodeFormatCombo = new QComboBox(card);
    m_transcodeFormatCombo->setObjectName(
        QStringLiteral("transcodeFormatCombo"));
    m_transcodeFormatCombo->addItem(QStringLiteral("MP4"),
                                    QStringLiteral("mp4"));
    m_transcodeFormatCombo->addItem(QStringLiteral("MKV"),
                                    QStringLiteral("mkv"));
    m_transcodeFormatCombo->addItem(QStringLiteral("MOV"),
                                    QStringLiteral("mov"));
    formLayout->addRow(tr("输出格式"), m_transcodeFormatCombo);

    m_transcodeResolutionCombo = new QComboBox(card);
    m_transcodeResolutionCombo->setObjectName(
        QStringLiteral("transcodeResolutionCombo"));
    m_transcodeResolutionCombo->addItem(tr("保持原分辨率"), QSize());
    m_transcodeResolutionCombo->addItem(QStringLiteral("720P · 1280×720"),
                                        QSize(1280, 720));
    m_transcodeResolutionCombo->addItem(QStringLiteral("1080P · 1920×1080"),
                                        QSize(1920, 1080));
    m_transcodeResolutionCombo->addItem(QStringLiteral("2K · 2560×1440"),
                                        QSize(2560, 1440));
    m_transcodeResolutionCombo->addItem(QStringLiteral("4K · 3840×2160"),
                                        QSize(3840, 2160));
    formLayout->addRow(tr("目标分辨率"), m_transcodeResolutionCombo);

    m_transcodeEstimatedSizeLabel = new QLabel(QStringLiteral("—"), card);
    m_transcodeEstimatedSizeLabel->setObjectName(
        QStringLiteral("transcodeEstimatedSizeLabel"));
    formLayout->addRow(tr("预计输出尺寸"),
                       m_transcodeEstimatedSizeLabel);

    m_transcodeFrameRateCombo = new QComboBox(card);
    m_transcodeFrameRateCombo->setObjectName(
        QStringLiteral("transcodeFrameRateCombo"));
    m_transcodeFrameRateCombo->addItem(tr("保持原帧率"), 0.0);
    for (const double frameRate : {24.0, 25.0, 30.0, 50.0, 60.0}) {
        m_transcodeFrameRateCombo->addItem(
            tr("%1 FPS").arg(frameRate, 0, 'f', 0), frameRate);
    }
    m_transcodeFrameRateCombo->addItem(tr("自定义"), -1.0);
    formLayout->addRow(tr("目标帧率"), m_transcodeFrameRateCombo);

    m_transcodeCustomFpsSpin = new QDoubleSpinBox(card);
    m_transcodeCustomFpsSpin->setObjectName(
        QStringLiteral("transcodeCustomFpsSpin"));
    m_transcodeCustomFpsSpin->setRange(1.0, 240.0);
    m_transcodeCustomFpsSpin->setDecimals(3);
    m_transcodeCustomFpsSpin->setSingleStep(0.001);
    m_transcodeCustomFpsSpin->setValue(30.0);
    m_transcodeCustomFpsSpin->setSuffix(tr(" FPS"));
    formLayout->addRow(tr("自定义帧率"), m_transcodeCustomFpsSpin);

    m_transcodeFrameRateHintLabel = new QLabel(
        tr("保持原始时间戳/VFR。"), card);
    m_transcodeFrameRateHintLabel->setObjectName(
        QStringLiteral("transcodeFrameRateHintLabel"));
    m_transcodeFrameRateHintLabel->setProperty(
        "role", QStringLiteral("muted"));
    m_transcodeFrameRateHintLabel->setWordWrap(true);

    auto *outputLayout = new QHBoxLayout;
    m_transcodeOutputEdit = new QLineEdit(card);
    m_transcodeOutputEdit->setObjectName(
        QStringLiteral("transcodeOutputEdit"));
    m_transcodeOutputEdit->setReadOnly(true);
    m_transcodeOutputEdit->setPlaceholderText(tr("请选择输出文件"));
    m_selectTranscodeOutputButton = new QPushButton(tr("选择输出"), card);
    m_selectTranscodeOutputButton->setObjectName(
        QStringLiteral("selectTranscodeOutputButton"));
    outputLayout->addWidget(m_transcodeOutputEdit, 1);
    outputLayout->addWidget(m_selectTranscodeOutputButton);

    auto *encodingLabel = new QLabel(
        tr("H.264 / yuv420p / CRF 18 / preset medium\n"
           "有音频时输出AAC 192 kbit/s；按比例缩放，不裁剪、不拉伸、不加黑边。"),
        card);
    encodingLabel->setObjectName(QStringLiteral("transcodeEncodingLabel"));
    encodingLabel->setProperty("role", QStringLiteral("muted"));
    encodingLabel->setWordWrap(true);

    auto *buttonLayout = new QHBoxLayout;
    m_startTranscodeButton = new QPushButton(tr("开始转码"), card);
    m_startTranscodeButton->setObjectName(
        QStringLiteral("startTranscodeButton"));
    m_startTranscodeButton->setProperty("primary", true);
    m_cancelTranscodeButton = new QPushButton(tr("取消转码"), card);
    m_cancelTranscodeButton->setObjectName(
        QStringLiteral("cancelTranscodeButton"));
    buttonLayout->addWidget(m_startTranscodeButton);
    buttonLayout->addWidget(m_cancelTranscodeButton);

    m_transcodeProgressBar = new QProgressBar(card);
    m_transcodeProgressBar->setObjectName(
        QStringLiteral("transcodeProgressBar"));
    m_transcodeProgressBar->setRange(0, 100);
    m_transcodeProgressBar->setValue(0);
    m_transcodeFrameCountLabel = new QLabel(tr("已处理：0帧"), card);
    m_transcodeFrameCountLabel->setObjectName(
        QStringLiteral("transcodeFrameCountLabel"));
    m_transcodeTimeLabel = new QLabel(
        tr("输出时间：00:00:00.000 / 00:00:00.000"), card);
    m_transcodeTimeLabel->setObjectName(
        QStringLiteral("transcodeTimeLabel"));
    m_transcodeStatusLabel = new QLabel(
        tr("请先打开视频并设置转码参数。"), card);
    m_transcodeStatusLabel->setObjectName(
        QStringLiteral("transcodeStatusLabel"));
    m_transcodeStatusLabel->setProperty("role", QStringLiteral("muted"));
    m_transcodeStatusLabel->setWordWrap(true);
    m_transcodeResultEdit = new QLineEdit(card);
    m_transcodeResultEdit->setObjectName(
        QStringLiteral("transcodeResultEdit"));
    m_transcodeResultEdit->setReadOnly(true);
    m_transcodeResultEdit->setPlaceholderText(tr("成功输出路径"));

    cardLayout->addLayout(formLayout);
    cardLayout->addWidget(m_transcodeSourceInfoLabel);
    cardLayout->addWidget(m_transcodeFrameRateHintLabel);
    cardLayout->addLayout(outputLayout);
    cardLayout->addWidget(encodingLabel);
    cardLayout->addLayout(buttonLayout);
    cardLayout->addWidget(m_transcodeProgressBar);
    cardLayout->addWidget(m_transcodeFrameCountLabel);
    cardLayout->addWidget(m_transcodeTimeLabel);
    cardLayout->addWidget(m_transcodeStatusLabel);
    cardLayout->addWidget(m_transcodeResultEdit);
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

QFrame *MainWindow::createFrameSequenceVideoCard(QWidget *parentWidget)
{
    auto *card = new QFrame(parentWidget);
    card->setObjectName(QStringLiteral("frameSequenceVideoCard"));
    card->setProperty("card", true);
    auto *cardLayout = new QVBoxLayout(card);
    cardLayout->setContentsMargins(12, 12, 12, 12);
    cardLayout->setSpacing(10);
    cardLayout->addWidget(
        createCardHeader(tr("图片序列合成视频"),
                         QStringLiteral(":/icons/convert.svg"),
                         tr("无声 MP4"),
                         card));

    auto *directoryLayout = new QHBoxLayout;
    m_sequenceVideoDirectoryEdit = new QLineEdit(card);
    m_sequenceVideoDirectoryEdit->setObjectName(
        QStringLiteral("sequenceVideoDirectoryEdit"));
    m_sequenceVideoDirectoryEdit->setReadOnly(true);
    m_sequenceVideoDirectoryEdit->setPlaceholderText(
        tr("请选择PNG图片序列目录"));
    m_selectSequenceVideoDirectoryButton = new QPushButton(
        tr("选择目录"), card);
    m_selectSequenceVideoDirectoryButton->setObjectName(
        QStringLiteral("selectSequenceVideoDirectoryButton"));
    directoryLayout->addWidget(m_sequenceVideoDirectoryEdit, 1);
    directoryLayout->addWidget(m_selectSequenceVideoDirectoryButton);

    auto *outputLayout = new QHBoxLayout;
    m_sequenceVideoOutputEdit = new QLineEdit(card);
    m_sequenceVideoOutputEdit->setObjectName(
        QStringLiteral("sequenceVideoOutputEdit"));
    m_sequenceVideoOutputEdit->setReadOnly(true);
    m_sequenceVideoOutputEdit->setPlaceholderText(tr("请选择输出MP4"));
    m_selectSequenceVideoOutputButton = new QPushButton(
        tr("选择输出"), card);
    m_selectSequenceVideoOutputButton->setObjectName(
        QStringLiteral("selectSequenceVideoOutputButton"));
    outputLayout->addWidget(m_sequenceVideoOutputEdit, 1);
    outputLayout->addWidget(m_selectSequenceVideoOutputButton);

    auto *descriptionLabel = new QLabel(
        tr("H.264 / MP4 · 保持原始分辨率 · 按frame_index.csv帧时序生成\n"
           "生成的视频不包含音频。"),
        card);
    descriptionLabel->setProperty("role", QStringLiteral("muted"));
    descriptionLabel->setWordWrap(true);

    auto *buttonLayout = new QHBoxLayout;
    m_createSequenceVideoButton = new QPushButton(
        tr("生成无声MP4"), card);
    m_createSequenceVideoButton->setObjectName(
        QStringLiteral("createSequenceVideoButton"));
    m_createSequenceVideoButton->setProperty("primary", true);
    m_cancelSequenceVideoButton = new QPushButton(
        tr("取消生成"), card);
    m_cancelSequenceVideoButton->setObjectName(
        QStringLiteral("cancelSequenceVideoButton"));
    buttonLayout->addWidget(m_createSequenceVideoButton, 1);
    buttonLayout->addWidget(m_cancelSequenceVideoButton);

    m_sequenceVideoProgressBar = new QProgressBar(card);
    m_sequenceVideoProgressBar->setObjectName(
        QStringLiteral("sequenceVideoProgressBar"));
    m_sequenceVideoProgressBar->setRange(0, 100);
    m_sequenceVideoProgressBar->setValue(0);
    m_sequenceVideoProgressBar->setFormat(QStringLiteral("%p%"));
    m_sequenceVideoCountLabel = new QLabel(tr("已处理：0 / 0帧"), card);
    m_sequenceVideoCountLabel->setProperty("role", QStringLiteral("muted"));
    m_sequenceVideoTimeLabel = new QLabel(
        tr("输出时间：00:00:00.000 / 00:00:00.000"), card);
    m_sequenceVideoTimeLabel->setProperty("role", QStringLiteral("muted"));

    m_sequenceVideoStatusLabel = new QLabel(
        tr("请选择连续帧导出目录。"), card);
    m_sequenceVideoStatusLabel->setObjectName(
        QStringLiteral("sequenceVideoStatusLabel"));
    m_sequenceVideoStatusLabel->setProperty("role", QStringLiteral("muted"));
    m_sequenceVideoStatusLabel->setTextFormat(Qt::PlainText);
    m_sequenceVideoStatusLabel->setWordWrap(true);
    m_sequenceVideoResultEdit = new QLineEdit(card);
    m_sequenceVideoResultEdit->setObjectName(
        QStringLiteral("sequenceVideoResultEdit"));
    m_sequenceVideoResultEdit->setReadOnly(true);
    m_sequenceVideoResultEdit->setPlaceholderText(QStringLiteral("—"));

    cardLayout->addWidget(new QLabel(tr("图片序列目录"), card));
    cardLayout->addLayout(directoryLayout);
    cardLayout->addWidget(new QLabel(tr("输出MP4"), card));
    cardLayout->addLayout(outputLayout);
    cardLayout->addWidget(descriptionLabel);
    cardLayout->addLayout(buttonLayout);
    cardLayout->addWidget(m_sequenceVideoProgressBar);
    cardLayout->addWidget(m_sequenceVideoCountLabel);
    cardLayout->addWidget(m_sequenceVideoTimeLabel);
    cardLayout->addWidget(m_sequenceVideoStatusLabel);
    cardLayout->addWidget(m_sequenceVideoResultEdit);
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
    frameTitleLabel->setProperty("role", QStringLiteral("fieldLabel"));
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
    volumeLabel->setProperty("role", QStringLiteral("fieldLabel"));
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
    m_previousFrameButton->setToolTip(tr("上一帧（快捷键 D）"));
    m_nextFrameButton = new QPushButton(tr("下一帧"), parentWidget);
    m_nextFrameButton->setObjectName(QStringLiteral("nextFrameButton"));
    m_nextFrameButton->setToolTip(tr("下一帧（快捷键 F）"));
    auto *frameNumberLabel = new QLabel(tr("帧号"), parentWidget);
    frameNumberLabel->setProperty("role", QStringLiteral("fieldLabel"));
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
    pathLabel->setProperty("role", QStringLiteral("fieldLabel"));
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
    m_openButton->setIcon(loadPrimaryIcon(
        QStringLiteral(":/icons/browse_dark.svg"),
        QStringLiteral(":/icons/browse.svg")));
    m_playButton->setIcon(loadPrimaryIcon(
        QStringLiteral(":/icons/play_dark.svg"),
        QStringLiteral(":/icons/play.svg")));
    m_pauseButton->setIcon(loadIcon(QStringLiteral(":/icons/pause.svg")));
    m_stopButton->setIcon(loadIcon(QStringLiteral(":/icons/stop.svg")));
    m_muteButton->setIcon(loadIcon(QStringLiteral(":/icons/volume.svg")));
    m_exportFrameButton->setIcon(loadPrimaryIcon(
        QStringLiteral(":/icons/export_dark.svg"),
        QStringLiteral(":/icons/export.svg")));
    m_exportRangeButton->setIcon(loadPrimaryIcon(
        QStringLiteral(":/icons/export_dark.svg"),
        QStringLiteral(":/icons/export.svg")));
    m_exportAllButton->setIcon(
        loadIcon(QStringLiteral(":/icons/export.svg")));
    m_selectSequenceVideoDirectoryButton->setIcon(
        loadIcon(QStringLiteral(":/icons/browse.svg")));
    m_selectSequenceVideoOutputButton->setIcon(
        loadIcon(QStringLiteral(":/icons/browse.svg")));
    m_createSequenceVideoButton->setIcon(loadPrimaryIcon(
        QStringLiteral(":/icons/convert_dark.svg"),
        QStringLiteral(":/icons/convert.svg")));
    m_openButton->setIconSize(iconSize);
    m_playButton->setIconSize(iconSize);
    m_pauseButton->setIconSize(iconSize);
    m_stopButton->setIconSize(iconSize);
    m_muteButton->setIconSize(iconSize);
    m_exportFrameButton->setIconSize(iconSize);
    m_exportRangeButton->setIconSize(iconSize);
    m_exportAllButton->setIconSize(iconSize);
    m_selectSequenceVideoDirectoryButton->setIconSize(iconSize);
    m_selectSequenceVideoOutputButton->setIconSize(iconSize);
    m_createSequenceVideoButton->setIconSize(iconSize);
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

QIcon MainWindow::loadPrimaryIcon(
    const QString &normalResourcePath,
    const QString &disabledResourcePath) const
{
    QIcon icon;
    icon.addFile(normalResourcePath, QSize(), QIcon::Normal);
    icon.addFile(normalResourcePath, QSize(), QIcon::Active);
    icon.addFile(normalResourcePath, QSize(), QIcon::Selected);
    icon.addFile(disabledResourcePath, QSize(), QIcon::Disabled);
    if (icon.isNull()) {
        qWarning().noquote()
            << tr("无法加载主按钮 SVG 图标：%1").arg(normalResourcePath);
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
        QStringLiteral(":/icons/browse_dark.svg"),
        QStringLiteral(":/icons/play.svg"),
        QStringLiteral(":/icons/play_dark.svg"),
        QStringLiteral(":/icons/pause.svg"),
        QStringLiteral(":/icons/stop.svg"),
        QStringLiteral(":/icons/volume.svg"),
        QStringLiteral(":/icons/mute.svg"),
        QStringLiteral(":/icons/info.svg"),
        QStringLiteral(":/icons/convert.svg"),
        QStringLiteral(":/icons/convert_dark.svg"),
        QStringLiteral(":/icons/export.svg"),
        QStringLiteral(":/icons/export_dark.svg")
    };

    for (const QString &iconPath : iconPaths) {
        if (!QFile::exists(iconPath) || loadIcon(iconPath).pixmap(20, 20).isNull()) {
            qWarning().noquote() << tr("图标资源验证失败：%1").arg(iconPath);
            return false;
        }
    }

    const QStringList darkIconPaths{
        QStringLiteral(":/icons/browse_dark.svg"),
        QStringLiteral(":/icons/play_dark.svg"),
        QStringLiteral(":/icons/convert_dark.svg"),
        QStringLiteral(":/icons/export_dark.svg")
    };
    for (const QString &darkIconPath : darkIconPaths) {
        QFile darkIconFile(darkIconPath);
        if (!darkIconFile.open(QIODevice::ReadOnly | QIODevice::Text)
            || !darkIconFile.readAll().contains("stroke=\"#20170A\"")) {
            qWarning().noquote()
                << tr("主按钮深色图标验证失败：%1").arg(darkIconPath);
            return false;
        }
    }

    qsizetype fieldLabelCount = 0;
    for (const QLabel *label : findChildren<QLabel *>()) {
        if (label->property("role").toString()
            == QStringLiteral("fieldLabel")) {
            ++fieldLabelCount;
        }
    }
    if (fieldLabelCount < 4
        || !styleSheet().contains(QStringLiteral(
            "QLabel[role=\"fieldLabel\"]"))) {
        qWarning().noquote() << tr("播放区字段标签对比度样式验证失败。");
        return false;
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

void MainWindow::setupFrameSequenceVideoUiVerification()
{
#ifndef NDEBUG
    const QStringList arguments = QCoreApplication::arguments();
    const int verifyIndex = arguments.indexOf(
        QStringLiteral("--verify-sequence-video-ui"));
    if (verifyIndex < 0) {
        return;
    }

    if (verifyIndex + 1 >= arguments.size()) {
        QTimer::singleShot(0, this, []() {
            QTextStream errorOutput(stderr);
            errorOutput << "Usage: --verify-sequence-video-ui "
                           "<sequence directory>\n";
            errorOutput.flush();
            QCoreApplication::exit(2);
        });
        return;
    }

    const QString sequenceDirectory = arguments.at(verifyIndex + 1);
    QTimer::singleShot(0, this, [this, sequenceDirectory]() {
        completeFrameSequenceVideoUiVerification(sequenceDirectory);
    });
#endif
}

void MainWindow::setupVideoTranscodeUiVerification()
{
#ifndef NDEBUG
    const QStringList arguments = QCoreApplication::arguments();
    const int verifyIndex = arguments.indexOf(
        QStringLiteral("--verify-video-transcode-ui"));
    if (verifyIndex < 0) {
        return;
    }

    m_transcodeUiInitialStateValid = m_currentVideoPath.isEmpty()
        && !m_startTranscodeButton->isEnabled()
        && !m_cancelTranscodeButton->isEnabled();
    if (verifyIndex + 1 >= arguments.size()) {
        QTimer::singleShot(0, this, []() {
            QTextStream errorOutput(stderr);
            errorOutput << "Usage: --verify-video-transcode-ui "
                           "<video path>\n";
            errorOutput.flush();
            QCoreApplication::exit(2);
        });
        return;
    }

    m_isTranscodeUiVerificationPending = true;
    const QString videoPath = arguments.at(verifyIndex + 1);
    QTimer::singleShot(0, this, [this, videoPath]() {
        if (!loadVideoFile(videoPath)) {
            m_isTranscodeUiVerificationPending = false;
            QCoreApplication::exit(2);
        }
    });
    QTimer::singleShot(30000, this, [this]() {
        if (!m_isTranscodeUiVerificationPending) {
            return;
        }
        m_isTranscodeUiVerificationPending = false;
        m_mediaProbeService->cancel();
        m_frameIndexService->cancel();
        QTextStream errorOutput(stderr);
        errorOutput << "VIDEO_TRANSCODE_UI_RESULT=failure\n"
                    << "ERROR=Transcode UI verification timed out.\n";
        errorOutput.flush();
        QCoreApplication::exit(1);
    });
#endif
}

void MainWindow::setupFrameStepKeyVerification()
{
#ifndef NDEBUG
    const QStringList arguments = QCoreApplication::arguments();
    const int verifyIndex = arguments.indexOf(
        QStringLiteral("--verify-frame-step-keys"));
    if (verifyIndex < 0) {
        return;
    }
    if (verifyIndex + 1 >= arguments.size()) {
        QTimer::singleShot(0, this, []() {
            QTextStream errorOutput(stderr);
            errorOutput << "Usage: --verify-frame-step-keys <video path>.\n";
            errorOutput.flush();
            QCoreApplication::exit(2);
        });
        return;
    }

    m_isFrameStepKeyVerificationPending = true;
    const QString videoPath = arguments.at(verifyIndex + 1);
    QTimer::singleShot(0, this, [this, videoPath]() {
        if (!loadVideoFile(videoPath)) {
            m_isFrameStepKeyVerificationPending = false;
            QCoreApplication::exit(2);
        }
    });
    QTimer::singleShot(30000, this, [this]() {
        if (!m_isFrameStepKeyVerificationPending) {
            return;
        }
        m_isFrameStepKeyVerificationPending = false;
        m_mediaProbeService->cancel();
        m_frameIndexService->cancel();
        QTextStream errorOutput(stderr);
        errorOutput << "FRAME_STEP_KEY_RESULT=failure\n"
                    << "ERROR=Frame-step key verification timed out.\n";
        errorOutput.flush();
        QCoreApplication::exit(1);
    });
#endif
}

void MainWindow::setupFrameDeliveryVerification()
{
#ifndef NDEBUG
    const QStringList arguments = QCoreApplication::arguments();
    const int verifyIndex = arguments.indexOf(
        QStringLiteral("--verify-frame-delivery"));
    if (verifyIndex < 0) {
        return;
    }
    if (verifyIndex + 2 >= arguments.size()) {
        QTimer::singleShot(0, this, []() {
            QTextStream errorOutput(stderr);
            errorOutput << "Usage: --verify-frame-delivery "
                           "<video path> <ui-frame,ui-frame,...>.\n";
            errorOutput.flush();
            QCoreApplication::exit(2);
        });
        return;
    }

    const QStringList targetTexts = arguments.at(verifyIndex + 2).split(
        QLatin1Char(','), Qt::SkipEmptyParts);
    for (const QString &targetText : targetTexts) {
        bool isValid = false;
        const qint64 targetUiFrame = targetText.toLongLong(&isValid);
        if (!isValid || targetUiFrame <= 0) {
            m_frameDeliveryVerificationTargets.clear();
            break;
        }
        m_frameDeliveryVerificationTargets.append(targetUiFrame);
    }
    if (m_frameDeliveryVerificationTargets.isEmpty()) {
        QTimer::singleShot(0, this, []() {
            QTextStream errorOutput(stderr);
            errorOutput << "FRAME_DELIVERY_RESULT=failure\n"
                        << "ERROR=Invalid frame target list.\n";
            errorOutput.flush();
            QCoreApplication::exit(2);
        });
        return;
    }

    m_isFrameDeliveryVerificationPending = true;
    const QString videoPath = arguments.at(verifyIndex + 1);
    QTimer::singleShot(0, this, [this, videoPath]() {
        if (!loadVideoFile(videoPath)) {
            m_isFrameDeliveryVerificationPending = false;
            QCoreApplication::exit(2);
        }
    });
    QTimer::singleShot(45000, this, [this]() {
        if (!m_isFrameDeliveryVerificationPending) {
            return;
        }
        m_isFrameDeliveryVerificationPending = false;
        resetFrameSeekRequest();
        m_mediaProbeService->cancel();
        m_frameIndexService->cancel();
        QTextStream errorOutput(stderr);
        errorOutput << "FRAME_DELIVERY_RESULT=failure\n"
                    << "ERROR=Video-frame delivery verification timed out.\n";
        errorOutput.flush();
        QCoreApplication::exit(1);
    });
#endif
}

void MainWindow::startFrameDeliveryVerification()
{
#ifndef NDEBUG
    if (!m_isFrameDeliveryVerificationPending
        || m_hasFrameDeliveryVerificationStarted
        || !m_hasMedia
        || !hasUsableFrameIndex()) {
        return;
    }

    for (const qint64 targetUiFrame
         : std::as_const(m_frameDeliveryVerificationTargets)) {
        if (!isValidUiFrameNumber(targetUiFrame, m_frameIndex)) {
            m_isFrameDeliveryVerificationPending = false;
            QTextStream errorOutput(stderr);
            errorOutput << "FRAME_DELIVERY_RESULT=failure\n"
                        << "ERROR=Frame target is outside the scanned index.\n";
            errorOutput.flush();
            QCoreApplication::exit(2);
            return;
        }
    }

    m_hasFrameDeliveryVerificationStarted = true;
    m_frameDeliveryVerificationIndex = 0;
    m_playerController->play();
    QTimer::singleShot(250, this, [this]() {
        if (!m_isFrameDeliveryVerificationPending) {
            return;
        }
        m_playerController->pause();
        QTimer::singleShot(100, this, [this]() {
            advanceFrameDeliveryVerification();
        });
    });
#endif
}

void MainWindow::advanceFrameDeliveryVerification()
{
#ifndef NDEBUG
    if (!m_isFrameDeliveryVerificationPending) {
        return;
    }
    if (m_frameDeliveryVerificationIndex
        >= m_frameDeliveryVerificationTargets.size()) {
        m_isFrameDeliveryVerificationPending = false;
        resetFrameSeekRequest();
        m_mediaProbeService->cancel();
        m_frameIndexService->cancel();
        QTextStream output(stdout);
        output << "FRAME_DELIVERY_RESULT=success\n";
        output.flush();
        QCoreApplication::exit(0);
        return;
    }

    const qint64 targetUiFrame = m_frameDeliveryVerificationTargets.at(
        m_frameDeliveryVerificationIndex);
    performFrameSeek(targetUiFrame);
    if (!m_isFrameSeekPending) {
        m_isFrameDeliveryVerificationPending = false;
        QTextStream errorOutput(stderr);
        errorOutput << "FRAME_DELIVERY_RESULT=failure\n"
                    << "ERROR=Failed to start frame seek.\n";
        errorOutput.flush();
        QCoreApplication::exit(1);
    }
#endif
}

void MainWindow::recordFrameDeliveryVerificationResult(
    qint64 uiFrameNumber,
    qint64 startTimeUs,
    qint64 normalizedTimeUs)
{
#ifndef NDEBUG
    if (!m_isFrameDeliveryVerificationPending
        || m_frameDeliveryVerificationIndex
            >= m_frameDeliveryVerificationTargets.size()
        || m_frameDeliveryVerificationTargets.at(
               m_frameDeliveryVerificationIndex) != uiFrameNumber) {
        return;
    }

    QTextStream output(stdout);
    output << "FRAME_DELIVERY_SAMPLE target_ui=" << uiFrameNumber
           << " target_us="
           << frameTimeUsAtUiFrame(m_frameIndex, uiFrameNumber)
           << " start_us=" << startTimeUs
           << " normalized_us=" << normalizedTimeUs
           << " position_ms=" << m_position
           << " source_first_us=" << m_frameIndex.sourceFirstFrameTimeUs
           << " playback_offset_us=" << m_frameIndex.playbackOffsetUs
           << " origin="
           << (m_videoFrameTimestampOrigin
                       == VideoFrameTimestampOrigin::PlaybackTimeline
                   ? "playback"
                   : "source")
           << '\n';
    output.flush();
    ++m_frameDeliveryVerificationIndex;
#else
    Q_UNUSED(uiFrameNumber);
    Q_UNUSED(startTimeUs);
    Q_UNUSED(normalizedTimeUs);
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
    connect(m_selectSequenceVideoDirectoryButton, &QPushButton::clicked,
            this, &MainWindow::selectFrameSequenceVideoDirectory);
    connect(m_selectSequenceVideoOutputButton, &QPushButton::clicked,
            this, &MainWindow::selectFrameSequenceVideoOutput);
    connect(m_createSequenceVideoButton, &QPushButton::clicked,
            this, &MainWindow::createFrameSequenceVideo);
    connect(m_cancelSequenceVideoButton, &QPushButton::clicked,
            this, &MainWindow::cancelFrameSequenceVideo);
    connect(m_selectTranscodeOutputButton, &QPushButton::clicked,
            this, &MainWindow::selectTranscodeOutput);
    connect(m_startTranscodeButton, &QPushButton::clicked,
            this, &MainWindow::startVideoTranscode);
    connect(m_cancelTranscodeButton, &QPushButton::clicked,
            this, &MainWindow::cancelVideoTranscode);
    connect(m_transcodeFormatCombo, &QComboBox::currentIndexChanged,
            this, &MainWindow::handleTranscodeFormatChanged);
    connect(m_transcodeResolutionCombo, &QComboBox::currentIndexChanged,
            this, &MainWindow::handleTranscodeResolutionChanged);
    connect(m_transcodeFrameRateCombo, &QComboBox::currentIndexChanged,
            this, &MainWindow::handleTranscodeFrameRateChanged);
    connect(m_transcodeCustomFpsSpin,
            &QDoubleSpinBox::valueChanged,
            this,
            [this]() { updateVideoTranscodeControls(); });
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

void MainWindow::connectVideoFrameSink()
{
    QVideoSink *videoSink = m_videoWidget->videoSink();
    if (!videoSink || videoSink == m_connectedVideoSink) {
        return;
    }

    if (m_videoFrameConnection) {
        disconnect(m_videoFrameConnection);
    }
    m_connectedVideoSink = videoSink;
    m_videoFrameConnection = connect(
        videoSink,
        &QVideoSink::videoFrameChanged,
        this,
        &MainWindow::handleVideoFrameChanged);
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

void MainWindow::connectFrameSequenceVideoService()
{
    connect(m_frameSequenceVideoService,
            &FrameSequenceVideoService::videoCreationStarted,
            this,
            &MainWindow::handleVideoCreationStarted);
    connect(m_frameSequenceVideoService,
            &FrameSequenceVideoService::videoCreationProgress,
            this,
            &MainWindow::handleVideoCreationProgress);
    connect(m_frameSequenceVideoService,
            &FrameSequenceVideoService::videoCreationSucceeded,
            this,
            &MainWindow::handleVideoCreationSucceeded);
    connect(m_frameSequenceVideoService,
            &FrameSequenceVideoService::videoCreationFailed,
            this,
            &MainWindow::handleVideoCreationFailed);
    connect(m_frameSequenceVideoService,
            &FrameSequenceVideoService::videoCreationCanceled,
            this,
            &MainWindow::handleVideoCreationCanceled);
}

void MainWindow::connectVideoTranscodeService()
{
    connect(m_videoTranscodeService,
            &VideoTranscodeService::transcodeStarted,
            this,
            &MainWindow::handleTranscodeStarted);
    connect(m_videoTranscodeService,
            &VideoTranscodeService::transcodeProgress,
            this,
            &MainWindow::handleTranscodeProgress);
    connect(m_videoTranscodeService,
            &VideoTranscodeService::transcodeSucceeded,
            this,
            &MainWindow::handleTranscodeSucceeded);
    connect(m_videoTranscodeService,
            &VideoTranscodeService::transcodeFailed,
            this,
            &MainWindow::handleTranscodeFailed);
    connect(m_videoTranscodeService,
            &VideoTranscodeService::transcodeCanceled,
            this,
            &MainWindow::handleTranscodeCanceled);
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
    m_videoFrameTimestampOrigin = VideoFrameTimestampOrigin::Unknown;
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

void MainWindow::resetFrameSequenceVideoTask(bool clearSelection)
{
    clearActiveFrameSequenceVideoTask();
    m_sequenceVideoProgressBar->setValue(0);
    m_sequenceVideoCountLabel->setText(tr("已处理：0 / 0帧"));
    m_sequenceVideoTimeLabel->setText(
        tr("输出时间：00:00:00.000 / 00:00:00.000"));
    m_sequenceVideoResultEdit->clear();
    m_sequenceVideoResultEdit->setToolTip(QString());

    if (clearSelection) {
        m_selectedSequenceVideoDirectory.clear();
        m_selectedSequenceVideoOutputPath.clear();
        m_sequenceVideoDirectoryEdit->clear();
        m_sequenceVideoDirectoryEdit->setToolTip(QString());
        m_sequenceVideoOutputEdit->clear();
        m_sequenceVideoOutputEdit->setToolTip(QString());
        setFrameSequenceVideoStatus(tr("请选择连续帧导出目录。"));
    }

    updatePlaybackControls();
}

void MainWindow::resetVideoTranscodeTask(bool resetParameters)
{
    clearActiveVideoTranscodeTask();
    m_transcodeProgressBar->setValue(0);
    m_transcodeFrameCountLabel->setText(tr("已处理：0帧"));
    m_transcodeTimeLabel->setText(
        tr("输出时间：00:00:00.000 / 00:00:00.000"));
    m_transcodeResultEdit->clear();
    m_transcodeResultEdit->setToolTip(QString());

    if (resetParameters) {
        const QSignalBlocker formatBlocker(m_transcodeFormatCombo);
        const QSignalBlocker resolutionBlocker(m_transcodeResolutionCombo);
        const QSignalBlocker frameRateBlocker(m_transcodeFrameRateCombo);
        m_transcodeFormatCombo->setCurrentIndex(0);
        m_transcodeResolutionCombo->setCurrentIndex(0);
        m_transcodeFrameRateCombo->setCurrentIndex(0);
        m_transcodeCustomFpsSpin->setValue(30.0);
        m_selectedTranscodeOutputPath = m_currentVideoPath.isEmpty()
            ? QString()
            : defaultTranscodeOutputPath();
    }

    const QString nativeOutputPath = QDir::toNativeSeparators(
        m_selectedTranscodeOutputPath);
    m_transcodeOutputEdit->setText(nativeOutputPath);
    m_transcodeOutputEdit->setToolTip(nativeOutputPath);
    updateTranscodeInputDisplay();
    updateEstimatedTranscodeSize();
    handleTranscodeFrameRateChanged();
    setVideoTranscodeStatus(
        m_currentVideoPath.isEmpty()
            ? tr("请先打开视频并设置转码参数。")
            : tr("正在读取视频信息……"));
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

void MainWindow::clearActiveFrameSequenceVideoTask()
{
    m_activeSequenceVideoDirectory.clear();
    m_activeSequenceVideoOutputPath.clear();
    m_sequenceVideoEncodedFrames = 0;
    m_sequenceVideoTotalFrames = 0;
    m_sequenceVideoOutputTimeUs = 0;
    m_sequenceVideoTotalDurationUs = 0;
    m_isCreatingSequenceVideo = false;
    m_isCancelingSequenceVideo = false;
}

void MainWindow::clearActiveVideoTranscodeTask()
{
    m_activeTranscodeRequest = VideoTranscodeRequest{};
    m_transcodeProcessedFrames = 0;
    m_transcodeOutputTimeUs = 0;
    m_transcodeTotalDurationUs = 0;
    m_isTranscoding = false;
    m_isCancelingTranscode = false;
}

bool MainWindow::hasTranscodeSourceFileChanged() const
{
    if (!m_hasIndexedFileInfo || m_currentVideoPath.isEmpty()) {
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

void MainWindow::recordIndexedFileInfo()
{
    clearIndexedFileInfo();
    const QFileInfo videoFile(m_currentVideoPath);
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

bool MainWindow::stepFrameByDirection(FrameStepDirection direction)
{
    if (!m_hasMedia || !hasUsableFrameIndex()) {
        return false;
    }

    const qint64 internalFrameIndex = frameSeekReferenceInternalIndex();
    const qint64 lastInternalFrameIndex =
        static_cast<qint64>(m_frameIndex.frameTimesUs.size()) - 1;
    qint64 targetInternalFrameIndex = -1;
    switch (direction) {
    case FrameStepDirection::Backward:
        if (internalFrameIndex <= 0) {
            return false;
        }
        targetInternalFrameIndex = internalFrameIndex - 1;
        break;
    case FrameStepDirection::Forward:
        if (internalFrameIndex < 0
            || internalFrameIndex >= lastInternalFrameIndex) {
            return false;
        }
        targetInternalFrameIndex = internalFrameIndex + 1;
        break;
    case FrameStepDirection::None:
        return false;
    }

    const qint64 targetUiFrameNumber = toUiFrameNumber(
        targetInternalFrameIndex);
    if (!isValidUiFrameNumber(targetUiFrameNumber, m_frameIndex)) {
        return false;
    }

    seekToUiFrame(targetUiFrameNumber);
    return m_isFrameSeekPending
        && (m_activeSeekUiFrameNumber == targetUiFrameNumber
            || m_queuedSeekUiFrameNumber == targetUiFrameNumber);
}

void MainWindow::seekToUiFrame(qint64 uiFrameNumber)
{
    if (!m_hasMedia
        || !hasUsableFrameIndex()
        || !isValidUiFrameNumber(uiFrameNumber, m_frameIndex)
        || m_isSequenceExporting
        || m_frameSequenceExportService->isRunning()
        || m_isCreatingSequenceVideo
        || m_frameSequenceVideoService->isRunning()
        || m_isTranscoding
        || m_videoTranscodeService->isRunning()) {
        return;
    }

    if (m_isFrameSeekPending) {
        m_queuedSeekUiFrameNumber = uiFrameNumber;
        logPlaybackDiagnostic(
            QStringLiteral("FRAME_SEEK_COALESCED active_ui=%1 queued_ui=%2 %3")
                .arg(m_activeSeekUiFrameNumber)
                .arg(uiFrameNumber)
                .arg(playbackDiagnosticTaskState()));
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
        || m_frameSequenceExportService->isRunning()
        || m_isCreatingSequenceVideo
        || m_frameSequenceVideoService->isRunning()
        || m_isTranscoding
        || m_videoTranscodeService->isRunning()) {
        return;
    }

    const qint64 frameTimeUs = frameTimeUsAtUiFrame(m_frameIndex,
                                                    uiFrameNumber);
    const qint64 frameTimeMs = frameTimeMsAtUiFrame(m_frameIndex,
                                                    uiFrameNumber);
    if (frameTimeUs < 0 || frameTimeMs < 0) {
        return;
    }

    connectVideoFrameSink();
    clearFrameSeekDeliveryState();
    m_isFrameSeekPending = true;
    m_isSeeking = false;
    m_activeSeekUiFrameNumber = uiFrameNumber;
    m_queuedSeekUiFrameNumber = 0;
    ++m_nextFrameSeekRequestId;
    if (m_nextFrameSeekRequestId == 0) {
        ++m_nextFrameSeekRequestId;
    }
    m_activeFrameSeekRequestId = m_nextFrameSeekRequestId;
    m_activeSeekVideoPath = m_currentVideoPath;
    m_activeSeekMediaGeneration = m_mediaGeneration;
    m_activeSeekFirstVideoFrameSerial = m_videoFrameSerial;
    m_frameSeekTimeoutTimer->start(kFrameSeekTimeoutMs);
    logPlaybackDiagnostic(
        QStringLiteral(
            "FRAME_SEEK_START request=%1 target_ui=%2 target_us=%3 "
            "target_ms=%4 playback_state=%5 media_generation=%6 %7")
            .arg(m_activeFrameSeekRequestId)
            .arg(uiFrameNumber)
            .arg(frameTimeUs)
            .arg(frameTimeMs)
            .arg(playbackStateText(m_playbackState))
            .arg(m_activeSeekMediaGeneration)
            .arg(playbackDiagnosticTaskState()));
    if (m_playbackState == QMediaPlayer::PlayingState) {
#ifndef NDEBUG
        ++m_frameSeekPauseRequestCount;
#endif
        m_playbackState = QMediaPlayer::PausedState;
        m_playerController->pause();
    }

    setStatusText(
        tr("定位目标：第%1帧 · %2 us → %3 ms（向上取整）")
            .arg(uiFrameNumber)
            .arg(frameTimeUs)
            .arg(frameTimeMs));
    updatePlaybackControls();
    m_playerController->setPosition(frameTimeMs);
    const quint64 requestId = m_activeFrameSeekRequestId;
    QTimer::singleShot(0, this, [this, requestId]() {
        if (!m_isFrameSeekPending
            || m_activeFrameSeekRequestId != requestId
            || m_activeSeekVideoPath != m_currentVideoPath) {
            return;
        }
        m_isFrameSeekAudioSuppressed = true;
        m_playerController->setMuted(true);
        m_isFrameSeekDecodePulse = true;
        m_playerController->play();
    });
}

void MainWindow::tryFinishFrameSeekRequest()
{
    if (!m_isFrameSeekPending
        || !m_hasFrameSeekPositionReached
        || !m_hasFrameSeekTargetFrameDelivered) {
        return;
    }

    logPlaybackDiagnostic(
        QStringLiteral(
            "FRAME_SEEK_COMPLETE request=%1 target_ui=%2 actual_ms=%3 "
            "delivered_start_us=%4 delivered_normalized_us=%5")
            .arg(m_activeFrameSeekRequestId)
            .arg(m_activeSeekUiFrameNumber)
            .arg(m_position)
            .arg(m_activeSeekDeliveredStartTimeUs)
            .arg(m_activeSeekDeliveredNormalizedTimeUs));
#ifndef NDEBUG
    const bool shouldAdvanceDeliveryVerification =
        m_isFrameDeliveryVerificationPending;
    recordFrameDeliveryVerificationResult(
        m_activeSeekUiFrameNumber,
        m_activeSeekDeliveredStartTimeUs,
        m_activeSeekDeliveredNormalizedTimeUs);
#endif
    finishFrameSeekRequest();
#ifndef NDEBUG
    if (shouldAdvanceDeliveryVerification) {
        QTimer::singleShot(0, this, [this]() {
            advanceFrameDeliveryVerification();
        });
    }
#endif
}

void MainWindow::finishFrameSeekRequest()
{
    m_frameSeekTimeoutTimer->stop();
    const qint64 queuedUiFrameNumber = m_queuedSeekUiFrameNumber;
    clearFrameSeekDeliveryState();
    m_isFrameSeekPending = false;
    m_activeSeekUiFrameNumber = 0;
    m_queuedSeekUiFrameNumber = 0;

    if (isValidUiFrameNumber(queuedUiFrameNumber, m_frameIndex)
        && queuedUiFrameNumber != m_currentUiFrameNumber
        && !m_isSequenceExporting
        && !m_frameSequenceExportService->isRunning()
        && !m_isCreatingSequenceVideo
        && !m_frameSequenceVideoService->isRunning()
        && !m_isTranscoding
        && !m_videoTranscodeService->isRunning()) {
        performFrameSeek(queuedUiFrameNumber);
        return;
    }

    updatePlaybackControls();
    setStatusText(tr("已暂停"));
    scheduleHeldFrameStep();
}

void MainWindow::resetFrameSeekRequest()
{
    m_frameSeekTimeoutTimer->stop();
    clearFrameSeekDeliveryState();
    m_isFrameSeekPending = false;
    m_activeSeekUiFrameNumber = 0;
    m_queuedSeekUiFrameNumber = 0;
    clearFrameStepKeyState();
}

void MainWindow::clearFrameSeekDeliveryState()
{
    stopFrameSeekDecodePulse();
    m_activeSeekVideoPath.clear();
    m_activeSeekMediaGeneration = 0;
    m_activeFrameSeekRequestId = 0;
    m_activeSeekFirstVideoFrameSerial = 0;
    m_activeSeekDeliveredStartTimeUs = -1;
    m_activeSeekDeliveredNormalizedTimeUs = -1;
    m_activeSeekDeliveredUiFrameNumber = 0;
    m_hasFrameSeekPositionReached = false;
    m_hasFrameSeekTargetFrameDelivered = false;
}

void MainWindow::stopFrameSeekDecodePulse()
{
    if (m_isFrameSeekDecodePulse) {
        m_playerController->pause();
        m_isFrameSeekDecodePulse = false;
        m_playbackState = QMediaPlayer::PausedState;
    }
    restoreFrameSeekAudio();
}

void MainWindow::restoreFrameSeekAudio()
{
    if (!m_isFrameSeekAudioSuppressed) {
        return;
    }

    m_isFrameSeekAudioSuppressed = false;
    m_playerController->setMuted(m_muteButton->isChecked());
}

qint64 MainWindow::internalFrameAtNormalizedTime(qint64 normalizedTimeUs) const
{
    if (!hasUsableFrameIndex() || normalizedTimeUs < 0) {
        return -1;
    }

    const auto upperFrame = std::upper_bound(
        m_frameIndex.frameTimesUs.cbegin(),
        m_frameIndex.frameTimesUs.cend(),
        normalizedTimeUs);
    if (upperFrame == m_frameIndex.frameTimesUs.cbegin()) {
        return 0;
    }
    if (upperFrame == m_frameIndex.frameTimesUs.cend()) {
        return static_cast<qint64>(m_frameIndex.frameTimesUs.size()) - 1;
    }
    return static_cast<qint64>(
        upperFrame - m_frameIndex.frameTimesUs.cbegin() - 1);
}

bool MainWindow::mapVideoFrameTimestamp(qint64 startTimeUs,
                                        qint64 targetUiFrameNumber,
                                        qint64 *internalFrameIndex,
                                        qint64 *normalizedTimeUs)
{
    if (!internalFrameIndex
        || !normalizedTimeUs
        || startTimeUs < 0
        || !isValidUiFrameNumber(targetUiFrameNumber, m_frameIndex)) {
        return false;
    }

    const auto checkedAdd = [](qint64 left, qint64 right, qint64 *result) {
        if (!result
            || (right > 0
                && left > std::numeric_limits<qint64>::max() - right)
            || (right < 0
                && left < std::numeric_limits<qint64>::min() - right)) {
            return false;
        }
        *result = left + right;
        return true;
    };
    const auto checkedSubtract = [](qint64 left,
                                    qint64 right,
                                    qint64 *result) {
        if (!result
            || (right > 0
                && left < std::numeric_limits<qint64>::min() + right)
            || (right < 0
                && left > std::numeric_limits<qint64>::max() + right)) {
            return false;
        }
        *result = left - right;
        return true;
    };

    qint64 playbackTimeUs = -1;
    const bool hasPlaybackTime = checkedAdd(startTimeUs,
                                            m_frameIndex.playbackOffsetUs,
                                            &playbackTimeUs)
        && playbackTimeUs >= 0;
    qint64 sourceTimeUs = -1;
    const bool hasSourceTime = checkedSubtract(
        startTimeUs,
        m_frameIndex.sourceFirstFrameTimeUs,
        &sourceTimeUs) && sourceTimeUs >= 0;
    const qint64 playbackInternalFrame = hasPlaybackTime
        ? internalFrameAtNormalizedTime(playbackTimeUs)
        : -1;
    const qint64 sourceInternalFrame = hasSourceTime
        ? internalFrameAtNormalizedTime(sourceTimeUs)
        : -1;

    if (m_videoFrameTimestampOrigin
        == VideoFrameTimestampOrigin::PlaybackTimeline) {
        *internalFrameIndex = playbackInternalFrame;
        *normalizedTimeUs = playbackTimeUs;
        return playbackInternalFrame >= 0;
    }
    if (m_videoFrameTimestampOrigin
        == VideoFrameTimestampOrigin::SourceTimeline) {
        *internalFrameIndex = sourceInternalFrame;
        *normalizedTimeUs = sourceTimeUs;
        return sourceInternalFrame >= 0;
    }

    const qint64 targetInternalFrameIndex = toInternalFrameIndex(
        targetUiFrameNumber);
    const bool playbackMatches = playbackInternalFrame
        == targetInternalFrameIndex;
    const bool sourceMatches = sourceInternalFrame
        == targetInternalFrameIndex;
    if (!playbackMatches && !sourceMatches) {
        return false;
    }

    bool usePlaybackTimeline = playbackMatches;
    if (playbackMatches && sourceMatches) {
        const qint64 targetTimeUs = frameTimeUsAtUiFrame(
            m_frameIndex, targetUiFrameNumber);
        const qint64 playbackDistance = playbackTimeUs >= targetTimeUs
            ? playbackTimeUs - targetTimeUs
            : targetTimeUs - playbackTimeUs;
        const qint64 sourceDistance = sourceTimeUs >= targetTimeUs
            ? sourceTimeUs - targetTimeUs
            : targetTimeUs - sourceTimeUs;
        usePlaybackTimeline = playbackDistance <= sourceDistance;
    }

    m_videoFrameTimestampOrigin = usePlaybackTimeline
        ? VideoFrameTimestampOrigin::PlaybackTimeline
        : VideoFrameTimestampOrigin::SourceTimeline;
    *internalFrameIndex = usePlaybackTimeline
        ? playbackInternalFrame
        : sourceInternalFrame;
    *normalizedTimeUs = usePlaybackTimeline
        ? playbackTimeUs
        : sourceTimeUs;
    logPlaybackDiagnostic(
        QStringLiteral(
            "VIDEO_FRAME_TIMESTAMP_ORIGIN origin=%1 start_us=%2 "
            "source_first_us=%3 playback_offset_us=%4")
            .arg(usePlaybackTimeline
                     ? QStringLiteral("playback")
                     : QStringLiteral("source"))
            .arg(startTimeUs)
            .arg(m_frameIndex.sourceFirstFrameTimeUs)
            .arg(m_frameIndex.playbackOffsetUs));
    return true;
}

bool MainWindow::canUseFrameStepKeys() const
{
    return m_hasMedia
        && hasUsableFrameIndex()
        && !m_isBuildingFrameIndex
        && !m_isSeeking
        && m_mediaStatus != QMediaPlayer::NoMedia
        && m_mediaStatus != QMediaPlayer::LoadingMedia
        && m_mediaStatus != QMediaPlayer::InvalidMedia
        && !m_isExporting
        && !m_isCancelingExport
        && !m_frameExportService->isRunning()
        && !m_isSequenceExporting
        && !m_isCancelingSequenceExport
        && !m_frameSequenceExportService->isRunning()
        && !m_isCreatingSequenceVideo
        && !m_isCancelingSequenceVideo
        && !m_frameSequenceVideoService->isRunning()
        && !m_isTranscoding
        && !m_isCancelingTranscode
        && !m_videoTranscodeService->isRunning()
        && m_frameNumberEdit->isEnabled();
}

bool MainWindow::isFrameStepDirectionHeld(
    FrameStepDirection direction) const
{
    switch (direction) {
    case FrameStepDirection::Backward:
        return m_isDKeyPressed;
    case FrameStepDirection::Forward:
        return m_isFKeyPressed;
    case FrameStepDirection::None:
        return false;
    }
    return false;
}

void MainWindow::handleFrameStepKeyPressed(FrameStepDirection direction)
{
    if (isFrameStepDirectionHeld(direction)) {
        return;
    }

    if (direction == FrameStepDirection::Backward) {
        m_isDKeyPressed = true;
    } else if (direction == FrameStepDirection::Forward) {
        m_isFKeyPressed = true;
    } else {
        return;
    }

    m_frameStepDirection = direction;
    m_isFrameStepContinuous = false;
    if (!canUseFrameStepKeys()) {
        clearFrameStepKeyState();
        return;
    }

    m_frameStepHoldTimer->start(kFrameStepHoldThresholdMs);

    logPlaybackDiagnostic(
        QStringLiteral("FRAME_STEP_KEY_PRESS direction=%1 current_ui=%2")
            .arg(direction == FrameStepDirection::Backward
                     ? QStringLiteral("backward")
                     : QStringLiteral("forward"))
            .arg(m_currentUiFrameNumber));
    requestHeldFrameStep();
}

void MainWindow::handleFrameStepKeyReleased(FrameStepDirection direction)
{
    if (direction == FrameStepDirection::Backward) {
        m_isDKeyPressed = false;
    } else if (direction == FrameStepDirection::Forward) {
        m_isFKeyPressed = false;
    }

    bool switchedToOtherHeldDirection = false;
    if (m_frameStepDirection == direction) {
        if (direction == FrameStepDirection::Backward
            && m_isFKeyPressed) {
            m_frameStepDirection = FrameStepDirection::Forward;
            switchedToOtherHeldDirection = true;
        } else if (direction == FrameStepDirection::Forward
                   && m_isDKeyPressed) {
            m_frameStepDirection = FrameStepDirection::Backward;
            switchedToOtherHeldDirection = true;
        } else {
            m_frameStepDirection = FrameStepDirection::None;
        }
    }

    if (!isFrameStepDirectionHeld(m_frameStepDirection)) {
        m_frameStepHoldTimer->stop();
        m_isFrameStepContinuous = false;
        m_frameStepDirection = FrameStepDirection::None;
    } else if (switchedToOtherHeldDirection) {
        m_isFrameStepContinuous = false;
        m_frameStepHoldTimer->start(kFrameStepHoldThresholdMs);
    }

    logPlaybackDiagnostic(
        QStringLiteral("FRAME_STEP_KEY_RELEASE current_ui=%1")
            .arg(m_currentUiFrameNumber));
}

void MainWindow::requestHeldFrameStep()
{
    if (!isFrameStepDirectionHeld(m_frameStepDirection)
        || !canUseFrameStepKeys()) {
        clearFrameStepKeyState();
        return;
    }
    if (m_isFrameSeekPending) {
        return;
    }

    if (m_frameStepDirection == FrameStepDirection::None) {
        clearFrameStepKeyState();
        return;
    }

    if (!stepFrameByDirection(m_frameStepDirection)) {
        clearFrameStepKeyState();
        return;
    }
#ifndef NDEBUG
    ++m_frameStepSeekSubmissionCount;
#endif
}

void MainWindow::scheduleHeldFrameStep()
{
    if (!m_isFrameStepContinuous
        || !isFrameStepDirectionHeld(m_frameStepDirection)) {
        return;
    }
    QTimer::singleShot(0, this, [this]() {
        requestHeldFrameStep();
    });
}

void MainWindow::clearFrameStepKeyState()
{
    m_frameStepHoldTimer->stop();
    m_isDKeyPressed = false;
    m_isFKeyPressed = false;
    m_isFrameStepContinuous = false;
    m_frameStepDirection = FrameStepDirection::None;
}

void MainWindow::updateFrameDisplays()
{
    m_frameCountLabel->setText(totalFrameText());
    updateCurrentFrame(m_position);
}

void MainWindow::updateCurrentFrame(qint64 position)
{
    qint64 internalFrameIndex = -1;
    if (hasUsableFrameIndex()) {
        const qint64 safePosition = qBound<qint64>(
            0,
            position,
            std::numeric_limits<qint64>::max() / 1000);
        internalFrameIndex = findInternalFrameAtTime(
            m_frameIndex, safePosition * 1000);
    }

    updateCurrentFrameFromInternalIndex(internalFrameIndex);
}

void MainWindow::updateCurrentFrameFromInternalIndex(
    qint64 internalFrameIndex)
{
    QString currentFrameText = QStringLiteral("—");
    const qint64 uiFrameNumber = toUiFrameNumber(internalFrameIndex);
    if (isValidUiFrameNumber(uiFrameNumber, m_frameIndex)) {
        m_currentUiFrameNumber = uiFrameNumber;
        currentFrameText = QString::number(uiFrameNumber);
    } else {
        m_currentUiFrameNumber = 0;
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
        && !m_frameSequenceExportService->isRunning()
        && !m_isCreatingSequenceVideo
        && !m_frameSequenceVideoService->isRunning()
        && !m_isTranscoding
        && !m_videoTranscodeService->isRunning();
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
        && isValidUiFrameNumber(m_currentUiFrameNumber, m_frameIndex)
        && !m_frameNumberEdit->hasFocus()) {
        m_frameNumberEdit->setText(
            QString::number(m_currentUiFrameNumber));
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
        && !m_frameSequenceExportService->isRunning()
        && !m_isCreatingSequenceVideo
        && !m_frameSequenceVideoService->isRunning()
        && !m_isTranscoding
        && !m_videoTranscodeService->isRunning();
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
        && !m_frameSequenceExportService->isRunning()
        && !m_isCreatingSequenceVideo
        && !m_frameSequenceVideoService->isRunning()
        && !m_isTranscoding
        && !m_videoTranscodeService->isRunning();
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
    updateFrameSequenceVideoControls();
}

void MainWindow::updateFrameSequenceVideoControls()
{
    const bool isVideoTaskActive = m_isCreatingSequenceVideo
        || m_frameSequenceVideoService->isRunning();
    const bool isTranscodeTaskActive = m_isTranscoding
        || m_videoTranscodeService->isRunning();
    const bool isOtherExportActive = m_isExporting
        || m_frameExportService->isRunning()
        || m_isSequenceExporting
        || m_frameSequenceExportService->isRunning()
        || isTranscodeTaskActive;
    const bool hasSelection = !m_selectedSequenceVideoDirectory.isEmpty()
        && !m_selectedSequenceVideoOutputPath.isEmpty();

    m_selectSequenceVideoDirectoryButton->setEnabled(
        !isVideoTaskActive && !isTranscodeTaskActive);
    m_selectSequenceVideoOutputButton->setEnabled(
        !isVideoTaskActive
        && !isTranscodeTaskActive
        && !m_selectedSequenceVideoDirectory.isEmpty());
    m_createSequenceVideoButton->setEnabled(
        hasSelection
        && !isVideoTaskActive
        && !isOtherExportActive);
    m_cancelSequenceVideoButton->setEnabled(
        m_isCreatingSequenceVideo
        && !m_isCancelingSequenceVideo);
    updateVideoTranscodeControls();
}

void MainWindow::updateVideoTranscodeControls()
{
    const bool isTranscodeTaskActive = m_isTranscoding
        || m_videoTranscodeService->isRunning();
    const bool isOtherHeavyTaskActive = m_isExporting
        || m_frameExportService->isRunning()
        || m_isSequenceExporting
        || m_frameSequenceExportService->isRunning()
        || m_isCreatingSequenceVideo
        || m_frameSequenceVideoService->isRunning();
    const bool hasValidInput = m_hasMedia
        && m_hasMediaInfo
        && m_mediaInfo.filePath == m_currentVideoPath
        && m_mediaInfo.width > 0
        && m_mediaInfo.height > 0
        && m_mediaInfo.durationMs > 0
        && m_hasIndexedFileInfo;
    const bool canConfigure = hasValidInput
        && !isTranscodeTaskActive
        && !isOtherHeavyTaskActive;
    const bool usesCustomFrameRate =
        m_transcodeFrameRateCombo->currentData().toDouble() < 0.0;
    const bool hasOutputPath = !m_selectedTranscodeOutputPath.isEmpty();
    const bool hasCommittedResult = !m_transcodeResultEdit->text().isEmpty();

    m_transcodeFormatCombo->setEnabled(canConfigure);
    m_transcodeResolutionCombo->setEnabled(canConfigure);
    m_transcodeFrameRateCombo->setEnabled(canConfigure);
    m_transcodeCustomFpsSpin->setEnabled(
        canConfigure && usesCustomFrameRate);
    m_selectTranscodeOutputButton->setEnabled(canConfigure);
    m_startTranscodeButton->setEnabled(
        canConfigure && hasOutputPath && !hasCommittedResult);
    m_cancelTranscodeButton->setEnabled(
        m_isTranscoding
        && !m_isCancelingTranscode);
}

void MainWindow::updateTranscodeInputDisplay()
{
    const QString nativePath = QDir::toNativeSeparators(m_currentVideoPath);
    m_transcodeInputEdit->setText(nativePath);
    m_transcodeInputEdit->setToolTip(nativePath);
    if (!m_hasMediaInfo
        || m_mediaInfo.filePath != m_currentVideoPath
        || m_mediaInfo.width <= 0
        || m_mediaInfo.height <= 0) {
        m_transcodeSourceInfoLabel->setText(
            m_currentVideoPath.isEmpty()
                ? tr("尚无输入视频")
                : tr("正在读取原始分辨率和帧率……"));
        return;
    }

    QString frameRateText = m_mediaInfo.averageFps > 0.0
        ? tr("平均 %1 FPS").arg(m_mediaInfo.averageFps, 0, 'f', 3)
        : tr("帧率未知");
    if (m_mediaInfo.averageFps > 0.0
        && m_mediaInfo.referenceFps > 0.0
        && std::abs(m_mediaInfo.averageFps
                    - m_mediaInfo.referenceFps) > 0.01) {
        frameRateText += tr(" · 可能为VFR");
    }
    m_transcodeSourceInfoLabel->setText(
        tr("原始：%1×%2 · %3")
            .arg(m_mediaInfo.width)
            .arg(m_mediaInfo.height)
            .arg(frameRateText));
}

void MainWindow::updateEstimatedTranscodeSize()
{
    if (!m_hasMediaInfo
        || m_mediaInfo.filePath != m_currentVideoPath
        || m_mediaInfo.width <= 0
        || m_mediaInfo.height <= 0) {
        m_transcodeEstimatedSizeLabel->setText(QStringLiteral("—"));
        return;
    }

    const QSize estimatedSize = estimatedTranscodeSize(
        QSize(m_mediaInfo.width, m_mediaInfo.height),
        transcodeResolutionBoundary());
    m_transcodeEstimatedSizeLabel->setText(
        estimatedSize.isValid()
            ? tr("%1×%2（预计）")
                  .arg(estimatedSize.width())
                  .arg(estimatedSize.height())
            : tr("无法估算"));
}

QString MainWindow::transcodeOutputSuffix() const
{
    const QString suffix = m_transcodeFormatCombo->currentData().toString()
                               .toLower();
    return suffix == QStringLiteral("mkv")
            || suffix == QStringLiteral("mov")
        ? suffix
        : QStringLiteral("mp4");
}

QString MainWindow::defaultTranscodeOutputPath() const
{
    if (m_currentVideoPath.isEmpty()) {
        return QString();
    }
    const QFileInfo inputInfo(m_currentVideoPath);
    QString baseName = inputInfo.completeBaseName();
    if (baseName.isEmpty()) {
        baseName = tr("视频");
    }
    return QDir(inputInfo.absolutePath()).filePath(
        QStringLiteral("%1_transcoded.%2")
            .arg(baseName, transcodeOutputSuffix()));
}

QSize MainWindow::transcodeResolutionBoundary() const
{
    return m_transcodeResolutionCombo->currentData().toSize();
}

QSize MainWindow::estimatedTranscodeSize(const QSize &sourceSize,
                                         const QSize &boundary) const
{
    if (sourceSize.width() <= 0 || sourceSize.height() <= 0) {
        return {};
    }
    if (!boundary.isValid()) {
        return sourceSize;
    }

    const double scaleFactor = std::min(
        static_cast<double>(boundary.width()) / sourceSize.width(),
        static_cast<double>(boundary.height()) / sourceSize.height());
    if (!std::isfinite(scaleFactor) || scaleFactor <= 0.0) {
        return {};
    }

    const auto evenDimension = [](double scaledValue, int maximum) {
        int value = qBound(1, qRound(scaledValue), maximum);
        if (value % 2 != 0) {
            value += value < maximum ? 1 : -1;
        }
        return value >= 2 ? value : 0;
    };
    const int width = evenDimension(sourceSize.width() * scaleFactor,
                                    boundary.width());
    const int height = evenDimension(sourceSize.height() * scaleFactor,
                                     boundary.height());
    return width > 0 && height > 0 ? QSize(width, height) : QSize();
}

double MainWindow::selectedTranscodeFrameRate() const
{
    const double preset = m_transcodeFrameRateCombo->currentData()
                              .toDouble();
    return preset < 0.0 ? m_transcodeCustomFpsSpin->value() : preset;
}

bool MainWindow::isTranscodeUpscaling() const
{
    if (!m_hasMediaInfo) {
        return false;
    }
    const QSize estimatedSize = estimatedTranscodeSize(
        QSize(m_mediaInfo.width, m_mediaInfo.height),
        transcodeResolutionBoundary());
    return estimatedSize.width() > m_mediaInfo.width
        || estimatedSize.height() > m_mediaInfo.height;
}

bool MainWindow::validateTranscodeRequest(
    VideoTranscodeRequest *request,
    QString *errorMessage) const
{
    if (!m_hasMedia
        || !m_hasMediaInfo
        || m_mediaInfo.filePath != m_currentVideoPath
        || m_mediaInfo.width <= 0
        || m_mediaInfo.height <= 0
        || m_mediaInfo.durationMs <= 0) {
        *errorMessage = tr("请先打开一个有效视频并等待媒体信息读取完成。");
        return false;
    }
    const QFileInfo inputInfo(m_currentVideoPath);
    if (!inputInfo.exists() || !inputInfo.isFile() || !inputInfo.isReadable()) {
        *errorMessage = tr("未找到输入视频。");
        return false;
    }
    if (m_selectedTranscodeOutputPath.isEmpty()) {
        *errorMessage = tr("请选择输出文件。");
        return false;
    }

    const QFileInfo outputInfo(m_selectedTranscodeOutputPath);
    if (outputInfo.suffix().compare(transcodeOutputSuffix(),
                                    Qt::CaseInsensitive) != 0) {
        *errorMessage = tr("输出格式与文件后缀不一致。");
        return false;
    }
    if (QString::compare(QDir::cleanPath(inputInfo.absoluteFilePath()),
                         QDir::cleanPath(outputInfo.absoluteFilePath()),
                         Qt::CaseInsensitive) == 0) {
        *errorMessage = tr("输入视频和输出文件不能相同。");
        return false;
    }
    if (outputInfo.exists()) {
        *errorMessage = tr("输出文件已经存在，请重新选择。");
        return false;
    }
    const QFileInfo outputParentInfo(outputInfo.absolutePath());
    if (!outputParentInfo.exists()
        || !outputParentInfo.isDir()
        || !outputParentInfo.isWritable()) {
        *errorMessage = tr("输出父目录不存在或不可写。");
        return false;
    }

    const QSize boundary = transcodeResolutionBoundary();
    const double frameRate = selectedTranscodeFrameRate();
    if ((!boundary.isEmpty()
         && (!boundary.isValid()
             || boundary.width() > 3840
             || boundary.height() > 2160
             || boundary.width() % 2 != 0
             || boundary.height() % 2 != 0))
        || !std::isfinite(frameRate)
        || frameRate < 0.0
        || frameRate > 240.0) {
        *errorMessage = tr("目标分辨率或目标帧率无效。");
        return false;
    }

    request->inputFilePath = inputInfo.absoluteFilePath();
    request->outputFilePath = outputInfo.absoluteFilePath();
    request->targetWidth = boundary.isValid() ? boundary.width() : 0;
    request->targetHeight = boundary.isValid() ? boundary.height() : 0;
    request->targetFrameRate = frameRate;
    errorMessage->clear();
    return true;
}

bool MainWindow::isCurrentTranscodeTask(
    const VideoTranscodeRequest &request) const
{
    const bool inputMatches = QString::compare(
        QDir::cleanPath(request.inputFilePath),
        QDir::cleanPath(m_activeTranscodeRequest.inputFilePath),
        Qt::CaseInsensitive) == 0;
    const bool outputMatches = QString::compare(
        QDir::cleanPath(request.outputFilePath),
        QDir::cleanPath(m_activeTranscodeRequest.outputFilePath),
        Qt::CaseInsensitive) == 0;
    return m_isTranscoding
        && !m_activeTranscodeRequest.inputFilePath.isEmpty()
        && !m_activeTranscodeRequest.outputFilePath.isEmpty()
        && inputMatches
        && outputMatches
        && request.targetWidth == m_activeTranscodeRequest.targetWidth
        && request.targetHeight == m_activeTranscodeRequest.targetHeight
        && std::abs(request.targetFrameRate
                    - m_activeTranscodeRequest.targetFrameRate) < 0.000001;
}

void MainWindow::finishVideoTranscodeTask()
{
    clearActiveVideoTranscodeTask();
    updatePlaybackControls();
}

void MainWindow::setVideoTranscodeStatus(const QString &statusText)
{
    m_transcodeStatusLabel->setText(statusText);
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
        || m_isCreatingSequenceVideo
        || m_frameSequenceVideoService->isRunning()
        || m_isTranscoding
        || m_videoTranscodeService->isRunning()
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

    resetFrameSeekRequest();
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

QString MainWindow::defaultFrameSequenceVideoOutputPath(
    const QString &sequenceDirectory) const
{
    const QFileInfo sequenceInfo(sequenceDirectory);
    const QString directoryName = sequenceInfo.fileName().isEmpty()
        ? tr("图片序列")
        : sequenceInfo.fileName();
    return sequenceInfo.dir().filePath(
        QStringLiteral("%1_silent.mp4").arg(directoryName));
}

bool MainWindow::setFrameSequenceVideoDirectory(
    const QString &sequenceDirectory,
    QString *errorMessage)
{
    const QFileInfo sequenceInfo(sequenceDirectory);
    if (!sequenceInfo.exists()
        || !sequenceInfo.isDir()
        || !sequenceInfo.isReadable()) {
        if (errorMessage) {
            *errorMessage = tr("图片序列目录不存在、不是目录或不可读。");
        }
        return false;
    }

    const QString absoluteDirectory = QDir::cleanPath(
        sequenceInfo.absoluteFilePath());
    const QFileInfo csvInfo(QDir(absoluteDirectory).filePath(
        QStringLiteral("frame_index.csv")));
    if (!csvInfo.exists() || !csvInfo.isFile() || !csvInfo.isReadable()) {
        if (errorMessage) {
            *errorMessage = tr("所选目录中缺少可读的frame_index.csv。");
        }
        return false;
    }

    resetFrameSequenceVideoTask(true);
    m_selectedSequenceVideoDirectory = absoluteDirectory;
    m_selectedSequenceVideoOutputPath = QFileInfo(
        defaultFrameSequenceVideoOutputPath(absoluteDirectory))
                                            .absoluteFilePath();
    const QString nativeDirectory = QDir::toNativeSeparators(
        m_selectedSequenceVideoDirectory);
    const QString nativeOutputPath = QDir::toNativeSeparators(
        m_selectedSequenceVideoOutputPath);
    m_sequenceVideoDirectoryEdit->setText(nativeDirectory);
    m_sequenceVideoDirectoryEdit->setToolTip(nativeDirectory);
    m_sequenceVideoOutputEdit->setText(nativeOutputPath);
    m_sequenceVideoOutputEdit->setToolTip(nativeOutputPath);
    setFrameSequenceVideoStatus(
        tr("已选择图片序列，等待生成无声视频。"));
    if (errorMessage) {
        errorMessage->clear();
    }
    updateFrameSequenceVideoControls();
    return true;
}

bool MainWindow::validateFrameSequenceVideoSelection(
    QString *sequenceDirectory,
    QString *outputFilePath,
    QString *errorMessage) const
{
    const QFileInfo sequenceInfo(m_selectedSequenceVideoDirectory);
    if (!sequenceInfo.exists()
        || !sequenceInfo.isDir()
        || !sequenceInfo.isReadable()) {
        *errorMessage = tr("图片序列目录不存在、不是目录或不可读。");
        return false;
    }

    const QString absoluteDirectory = QDir::cleanPath(
        sequenceInfo.absoluteFilePath());
    const QFileInfo csvInfo(QDir(absoluteDirectory).filePath(
        QStringLiteral("frame_index.csv")));
    if (!csvInfo.exists() || !csvInfo.isFile() || !csvInfo.isReadable()) {
        *errorMessage = tr("所选目录中缺少可读的frame_index.csv。");
        return false;
    }

    if (m_selectedSequenceVideoOutputPath.trimmed().isEmpty()) {
        *errorMessage = tr("请选择输出MP4路径。");
        return false;
    }
    const QFileInfo outputInfo(m_selectedSequenceVideoOutputPath);
    const QString outputFileName = outputInfo.fileName();
    const QRegularExpression framePngPattern(
        QStringLiteral("^frame_[0-9]+\\.png$"),
        QRegularExpression::CaseInsensitiveOption);
    if (outputFileName.compare(QStringLiteral("frame_index.csv"),
                               Qt::CaseInsensitive) == 0
        || framePngPattern.match(outputFileName).hasMatch()) {
        *errorMessage = tr("输出路径不能指向图片序列的PNG或frame_index.csv。");
        return false;
    }
    if (outputInfo.suffix().compare(QStringLiteral("mp4"),
                                    Qt::CaseInsensitive) != 0) {
        *errorMessage = tr("输出文件扩展名必须为.mp4。");
        return false;
    }

    const QString absoluteOutputPath = QDir::cleanPath(
        outputInfo.absoluteFilePath());
    if (QString::compare(absoluteDirectory,
                         absoluteOutputPath,
                         Qt::CaseInsensitive) == 0) {
        *errorMessage = tr("输出路径不能是图片序列目录本身。");
        return false;
    }
    const QFileInfo absoluteOutputInfo(absoluteOutputPath);
    if (absoluteOutputInfo.exists()) {
        *errorMessage = tr("输出MP4已存在，请选择新的文件名。");
        return false;
    }
    const QFileInfo outputParentInfo(absoluteOutputInfo.absolutePath());
    if (!outputParentInfo.exists()
        || !outputParentInfo.isDir()
        || !outputParentInfo.isWritable()) {
        *errorMessage = tr("输出父目录不存在、不是目录或不可写。");
        return false;
    }

    *sequenceDirectory = absoluteDirectory;
    *outputFilePath = absoluteOutputPath;
    errorMessage->clear();
    return true;
}

bool MainWindow::isCurrentFrameSequenceVideoTask(
    const QString &sequenceDirectory,
    const QString &outputFilePath) const
{
    const bool directoryMatches = QString::compare(
        QDir::cleanPath(sequenceDirectory),
        QDir::cleanPath(m_activeSequenceVideoDirectory),
        Qt::CaseInsensitive) == 0;
    const bool outputMatches = QString::compare(
        QDir::cleanPath(outputFilePath),
        QDir::cleanPath(m_activeSequenceVideoOutputPath),
        Qt::CaseInsensitive) == 0;
    return m_isCreatingSequenceVideo
        && !m_activeSequenceVideoDirectory.isEmpty()
        && !m_activeSequenceVideoOutputPath.isEmpty()
        && directoryMatches
        && outputMatches;
}

void MainWindow::finishFrameSequenceVideoTask()
{
    clearActiveFrameSequenceVideoTask();
    updatePlaybackControls();
}

void MainWindow::setFrameSequenceVideoStatus(const QString &statusText)
{
    m_sequenceVideoStatusLabel->setText(statusText);
}

void MainWindow::completeFrameStepKeyVerification()
{
#ifndef NDEBUG
    if (!m_isFrameStepKeyVerificationPending
        || !m_hasMedia
        || !hasUsableFrameIndex()
        || m_frameIndex.frameTimesUs.size() < 180) {
        return;
    }

    show();
    activateWindow();
    raise();
    m_previousFrameButton->setFocus();
    QApplication::processEvents();

    QSignalBlocker controllerSignalBlocker(m_playerController);
    m_isBuildingFrameIndex = false;
    m_mediaStatus = QMediaPlayer::LoadedMedia;
    m_playbackState = QMediaPlayer::PausedState;

    const auto moveToUiFrame = [this](qint64 uiFrameNumber) {
        resetFrameSeekRequest();
        const qint64 positionMs = frameTimeMsAtUiFrame(
            m_frameIndex, uiFrameNumber);
        if (positionMs < 0) {
            return false;
        }
        m_position = positionMs;
        updateCurrentFrame(positionMs);
        updatePlaybackControls();
        return m_currentUiFrameNumber == uiFrameNumber;
    };
    const auto sendKey = [this](QObject *target,
                                QEvent::Type type,
                                int key,
                                Qt::KeyboardModifiers modifiers = Qt::NoModifier,
                                bool isAutoRepeat = false) {
        QKeyEvent event(type,
                        key,
                        modifiers,
                        QString(),
                        isAutoRepeat,
                        1);
        QCoreApplication::sendEvent(target, &event);
    };
    const auto completeActiveSeek = [this]() {
        if (!m_isFrameSeekPending
            || !isValidUiFrameNumber(m_activeSeekUiFrameNumber,
                                      m_frameIndex)) {
            return false;
        }
        const qint64 targetUiFrame = m_activeSeekUiFrameNumber;
        const qint64 positionMs = frameTimeMsAtUiFrame(
            m_frameIndex, targetUiFrame);
        m_position = positionMs;
        m_hasFrameSeekPositionReached = true;
        const qint64 targetInternalFrame = toInternalFrameIndex(
            targetUiFrame);
        updateCurrentFrameFromInternalIndex(targetInternalFrame);
        m_activeSeekDeliveredStartTimeUs = frameTimeUsAtUiFrame(
            m_frameIndex, targetUiFrame);
        m_activeSeekDeliveredNormalizedTimeUs =
            m_activeSeekDeliveredStartTimeUs;
        m_activeSeekDeliveredUiFrameNumber = targetUiFrame;
        m_hasFrameSeekTargetFrameDelivered = true;
        tryFinishFrameSeekRequest();
        QApplication::processEvents();
        return m_currentUiFrameNumber == targetUiFrame;
    };

    m_frameStepSeekSubmissionCount = 0;
    bool shortForwardValid = moveToUiFrame(100);
    sendKey(m_previousFrameButton, QEvent::KeyPress, Qt::Key_F);
    shortForwardValid = shortForwardValid
        && m_isFrameSeekPending
        && m_activeSeekUiFrameNumber == 101
        && m_frameStepSeekSubmissionCount == 1
        && m_frameStepHoldTimer->isActive()
        && !m_isFrameStepContinuous;
    m_hasFrameSeekPositionReached = true;
    tryFinishFrameSeekRequest();
    const bool positionAloneWaitsForFrame = m_isFrameSeekPending
        && !m_hasFrameSeekTargetFrameDelivered;

    QVideoFrame staleVideoFrame(QVideoFrameFormat(
        QSize(2, 2), QVideoFrameFormat::Format_RGBA8888));
    staleVideoFrame.setStartTime(frameTimeUsAtUiFrame(m_frameIndex, 100));
    m_videoFrameTimestampOrigin = VideoFrameTimestampOrigin::Unknown;
    handleVideoFrameChanged(staleVideoFrame);
    const bool oldFrameIgnoredValid = m_isFrameSeekPending
        && m_activeSeekUiFrameNumber == 101
        && !m_hasFrameSeekTargetFrameDelivered
        && m_currentUiFrameNumber == 100;

    const quint64 activeMediaGeneration = m_activeSeekMediaGeneration;
    m_activeSeekMediaGeneration = activeMediaGeneration + 1;
    staleVideoFrame.setStartTime(frameTimeUsAtUiFrame(m_frameIndex, 101));
    handleVideoFrameChanged(staleVideoFrame);
    const bool oldMediaFrameIgnoredValid = m_isFrameSeekPending
        && !m_hasFrameSeekTargetFrameDelivered;
    m_activeSeekMediaGeneration = activeMediaGeneration;

    const quint64 activeFirstVideoFrameSerial =
        m_activeSeekFirstVideoFrameSerial;
    m_activeSeekFirstVideoFrameSerial = m_videoFrameSerial + 1;
    handleVideoFrameChanged(staleVideoFrame);
    const bool preRequestFrameIgnoredValid = m_isFrameSeekPending
        && !m_hasFrameSeekTargetFrameDelivered;
    m_activeSeekFirstVideoFrameSerial = activeFirstVideoFrameSerial;
    sendKey(m_previousFrameButton, QEvent::KeyRelease, Qt::Key_F);
    const bool shortReleaseStopsHoldValid = !m_frameStepHoldTimer->isActive()
        && !m_isFrameStepContinuous;
    shortForwardValid = shortForwardValid
        && completeActiveSeek()
        && !m_isFrameSeekPending
        && m_currentUiFrameNumber == 101
        && m_frameStepSeekSubmissionCount == 1
        && m_frameStepDirection == FrameStepDirection::None;

    m_frameStepSeekSubmissionCount = 0;
    bool shortBackwardValid = moveToUiFrame(100);
    sendKey(m_nextFrameButton, QEvent::KeyPress, Qt::Key_D);
    shortBackwardValid = shortBackwardValid
        && m_isFrameSeekPending
        && m_activeSeekUiFrameNumber == 99
        && m_frameStepSeekSubmissionCount == 1;
    sendKey(m_nextFrameButton, QEvent::KeyRelease, Qt::Key_D);
    shortBackwardValid = shortBackwardValid
        && completeActiveSeek()
        && !m_isFrameSeekPending
        && m_currentUiFrameNumber == 99
        && m_frameStepSeekSubmissionCount == 1;

    m_frameStepSeekSubmissionCount = 0;
    bool frame271ShortValid = true;
    if (m_frameIndex.frameTimesUs.size() >= 272) {
        frame271ShortValid = moveToUiFrame(271);
        sendKey(m_nextFrameButton, QEvent::KeyPress, Qt::Key_F);
        sendKey(m_nextFrameButton, QEvent::KeyRelease, Qt::Key_F);
        frame271ShortValid = frame271ShortValid
            && completeActiveSeek()
            && !m_isFrameSeekPending
            && m_currentUiFrameNumber == 272
            && m_frameStepSeekSubmissionCount == 1;
    }

    bool buttonStepCoreValid = moveToUiFrame(100);
    m_nextFrameButton->click();
    buttonStepCoreValid = buttonStepCoreValid
        && m_isFrameSeekPending
        && m_activeSeekUiFrameNumber == 101
        && completeActiveSeek()
        && m_currentUiFrameNumber == 101;

    m_frameStepSeekSubmissionCount = 0;
    bool preThresholdCompletionValid = moveToUiFrame(100);
    sendKey(m_nextFrameButton, QEvent::KeyPress, Qt::Key_F);
    preThresholdCompletionValid = preThresholdCompletionValid
        && completeActiveSeek()
        && !m_isFrameSeekPending
        && m_currentUiFrameNumber == 101
        && m_frameStepSeekSubmissionCount == 1
        && !m_isFrameStepContinuous;
    sendKey(m_nextFrameButton, QEvent::KeyRelease, Qt::Key_F);
    preThresholdCompletionValid = preThresholdCompletionValid
        && !m_frameStepHoldTimer->isActive()
        && m_frameStepDirection == FrameStepDirection::None;

    m_frameStepSeekSubmissionCount = 0;
    bool firstBoundaryValid = moveToUiFrame(1);
    sendKey(m_previousFrameButton, QEvent::KeyPress, Qt::Key_D);
    firstBoundaryValid = firstBoundaryValid
        && !m_isFrameSeekPending
        && m_currentUiFrameNumber == 1
        && m_frameStepSeekSubmissionCount == 0
        && m_frameStepDirection == FrameStepDirection::None;
    sendKey(m_previousFrameButton, QEvent::KeyRelease, Qt::Key_D);

    const qint64 lastUiFrame = m_frameIndex.frameTimesUs.size();
    m_frameStepSeekSubmissionCount = 0;
    bool lastBoundaryValid = moveToUiFrame(lastUiFrame);
    sendKey(m_nextFrameButton, QEvent::KeyPress, Qt::Key_F);
    lastBoundaryValid = lastBoundaryValid
        && !m_isFrameSeekPending
        && m_currentUiFrameNumber == lastUiFrame
        && m_frameStepSeekSubmissionCount == 0
        && m_frameStepDirection == FrameStepDirection::None;
    sendKey(m_nextFrameButton, QEvent::KeyRelease, Qt::Key_F);

    m_frameStepSeekSubmissionCount = 0;
    bool longForwardValid = moveToUiFrame(100);
    sendKey(m_nextFrameButton, QEvent::KeyPress, Qt::Key_F);
    handleFrameStepHoldTimeout();
    longForwardValid = longForwardValid
        && m_isFrameStepContinuous
        && m_activeSeekUiFrameNumber == 101
        && completeActiveSeek()
        && m_isFrameSeekPending
        && m_activeSeekUiFrameNumber == 102
        && completeActiveSeek()
        && m_isFrameSeekPending
        && m_activeSeekUiFrameNumber == 103;
    sendKey(m_nextFrameButton, QEvent::KeyRelease, Qt::Key_F);
    longForwardValid = longForwardValid
        && completeActiveSeek()
        && !m_isFrameSeekPending
        && m_currentUiFrameNumber == 103
        && m_frameStepSeekSubmissionCount == 3;
    const qint64 releasedForwardFrame = m_currentUiFrameNumber;
    QApplication::processEvents();
    const bool releaseStopsValid = !m_isFrameSeekPending
        && m_currentUiFrameNumber == releasedForwardFrame
        && m_frameStepDirection == FrameStepDirection::None;

    m_frameStepSeekSubmissionCount = 0;
    bool longBackwardValid = moveToUiFrame(100);
    sendKey(m_previousFrameButton, QEvent::KeyPress, Qt::Key_D);
    handleFrameStepHoldTimeout();
    longBackwardValid = longBackwardValid
        && m_isFrameStepContinuous
        && m_activeSeekUiFrameNumber == 99
        && completeActiveSeek()
        && m_activeSeekUiFrameNumber == 98
        && completeActiveSeek()
        && m_activeSeekUiFrameNumber == 97;
    sendKey(m_previousFrameButton, QEvent::KeyRelease, Qt::Key_D);
    longBackwardValid = longBackwardValid
        && completeActiveSeek()
        && !m_isFrameSeekPending
        && m_currentUiFrameNumber == 97
        && m_frameStepSeekSubmissionCount == 3;

    m_frameStepSeekSubmissionCount = 0;
    bool directionSwitchValid = moveToUiFrame(100);
    sendKey(m_previousFrameButton, QEvent::KeyPress, Qt::Key_D);
    sendKey(m_nextFrameButton, QEvent::KeyPress, Qt::Key_F);
    handleFrameStepHoldTimeout();
    directionSwitchValid = directionSwitchValid
        && m_activeSeekUiFrameNumber == 99
        && m_queuedSeekUiFrameNumber == 0
        && m_frameStepDirection == FrameStepDirection::Forward
        && completeActiveSeek()
        && m_isFrameSeekPending
        && m_activeSeekUiFrameNumber == 100;
    sendKey(m_previousFrameButton, QEvent::KeyRelease, Qt::Key_D);
    sendKey(m_nextFrameButton, QEvent::KeyRelease, Qt::Key_F);
    directionSwitchValid = directionSwitchValid
        && completeActiveSeek()
        && !m_isFrameSeekPending
        && m_currentUiFrameNumber == 100;

    m_frameStepSeekSubmissionCount = 0;
    bool autoRepeatBoundedValid = moveToUiFrame(100);
    sendKey(m_nextFrameButton, QEvent::KeyPress, Qt::Key_F);
    for (int repeatIndex = 0; repeatIndex < 32; ++repeatIndex) {
        sendKey(m_nextFrameButton,
                QEvent::KeyPress,
                Qt::Key_F,
                Qt::NoModifier,
                true);
    }
    autoRepeatBoundedValid = autoRepeatBoundedValid
        && m_frameStepSeekSubmissionCount == 1
        && m_activeSeekUiFrameNumber == 101
        && m_queuedSeekUiFrameNumber == 0;
    sendKey(m_nextFrameButton, QEvent::KeyRelease, Qt::Key_F);
    autoRepeatBoundedValid = autoRepeatBoundedValid
        && completeActiveSeek()
        && !m_isFrameSeekPending;

    m_frameStepSeekSubmissionCount = 0;
    bool timeoutStopsHoldValid = moveToUiFrame(100);
    sendKey(m_nextFrameButton, QEvent::KeyPress, Qt::Key_F);
    timeoutStopsHoldValid = timeoutStopsHoldValid
        && m_isFrameSeekPending
        && m_frameStepSeekSubmissionCount == 1;
    handleFrameSeekTimeout();
    QApplication::processEvents();
    timeoutStopsHoldValid = timeoutStopsHoldValid
        && !m_isFrameSeekPending
        && m_frameStepDirection == FrameStepDirection::None
        && m_frameStepSeekSubmissionCount == 1;
    sendKey(m_nextFrameButton, QEvent::KeyRelease, Qt::Key_F);

    const int volumeBeforePlayingSeek = m_volumeSlider->value();
    const bool mutedBeforePlayingSeek = m_muteButton->isChecked();
    m_frameSeekPauseRequestCount = 0;
    bool playingPauseValid = moveToUiFrame(100);
    m_playbackState = QMediaPlayer::PlayingState;
    sendKey(m_nextFrameButton, QEvent::KeyPress, Qt::Key_F);
    QApplication::processEvents();
    playingPauseValid = playingPauseValid
        && m_isFrameSeekPending
        && m_activeSeekUiFrameNumber == 101
        && m_frameSeekPauseRequestCount == 1
        && m_playbackState == QMediaPlayer::PausedState
        && m_isFrameSeekDecodePulse
        && m_isFrameSeekAudioSuppressed;
    handlePlaybackStateChanged(QMediaPlayer::PlayingState);
    const bool pulseStateHiddenValid =
        m_playbackState == QMediaPlayer::PausedState;
    const bool audioStateUnchanged =
        m_volumeSlider->value() == volumeBeforePlayingSeek
        && m_muteButton->isChecked() == mutedBeforePlayingSeek;
    sendKey(m_nextFrameButton, QEvent::KeyRelease, Qt::Key_F);
    playingPauseValid = playingPauseValid
        && completeActiveSeek()
        && m_playbackState == QMediaPlayer::PausedState;
    const bool pulseAudioRestoredValid = !m_isFrameSeekDecodePulse
        && !m_isFrameSeekAudioSuppressed
        && m_volumeSlider->value() == volumeBeforePlayingSeek
        && m_muteButton->isChecked() == mutedBeforePlayingSeek;

    const bool vfrTimestampValid = m_frameIndex.frameTimesUs.size() != 180
        || (frameTimeUsAtUiFrame(m_frameIndex, 60) == 3933333
            && frameTimeUsAtUiFrame(m_frameIndex, 61) == 4000000
            && frameTimeUsAtUiFrame(m_frameIndex, 62) == 4033333);
    const bool cfrTimestampValid = m_frameIndex.frameTimesUs.size() != 250
        || (frameTimeUsAtUiFrame(m_frameIndex, 1) == 0
            && frameTimeUsAtUiFrame(m_frameIndex, 100) == 3960000
            && frameTimeUsAtUiFrame(m_frameIndex, 250) == 9960000);

    m_frameStepSeekSubmissionCount = 0;
    bool editableFocusValid = moveToUiFrame(100);
    m_frameNumberEdit->setFocus();
    QApplication::processEvents();
    sendKey(m_frameNumberEdit, QEvent::KeyPress, Qt::Key_F);
    sendKey(m_frameNumberEdit, QEvent::KeyRelease, Qt::Key_F);
    editableFocusValid = editableFocusValid
        && !m_isFrameSeekPending
        && m_frameStepSeekSubmissionCount == 0;
    const double customFpsBefore = m_transcodeCustomFpsSpin->value();
    const bool customFpsWasEnabled = m_transcodeCustomFpsSpin->isEnabled();
    m_transcodeCustomFpsSpin->setEnabled(true);
    m_transcodeCustomFpsSpin->setFocus();
    QApplication::processEvents();
    sendKey(m_transcodeCustomFpsSpin, QEvent::KeyPress, Qt::Key_D);
    sendKey(m_transcodeCustomFpsSpin, QEvent::KeyRelease, Qt::Key_D);
    editableFocusValid = editableFocusValid
        && !m_isFrameSeekPending
        && m_transcodeCustomFpsSpin->value() == customFpsBefore;
    m_transcodeCustomFpsSpin->setEnabled(customFpsWasEnabled);

    m_previousFrameButton->setFocus();
    m_frameStepSeekSubmissionCount = 0;
    bool taskLockValid = moveToUiFrame(100);
    m_isTranscoding = true;
    updatePlaybackControls();
    sendKey(m_previousFrameButton, QEvent::KeyPress, Qt::Key_F);
    sendKey(m_previousFrameButton, QEvent::KeyRelease, Qt::Key_F);
    taskLockValid = taskLockValid
        && !m_isFrameSeekPending
        && m_frameStepSeekSubmissionCount == 0
        && !m_nextFrameButton->isEnabled();
    m_isTranscoding = false;
    updatePlaybackControls();

    m_frameStepSeekSubmissionCount = 0;
    bool windowDeactivateValid = moveToUiFrame(100);
    activateWindow();
    raise();
    m_previousFrameButton->setFocus();
    QApplication::processEvents();
    const bool windowWasActive = QApplication::activeWindow() == this;
    sendKey(m_previousFrameButton, QEvent::KeyPress, Qt::Key_F);
    const bool deactivatedSeekStarted = m_isFrameSeekPending
        && m_frameStepSeekSubmissionCount == 1;
    QEvent windowDeactivateEvent(QEvent::WindowDeactivate);
    QCoreApplication::sendEvent(this, &windowDeactivateEvent);
    const bool deactivatedDirectionCleared =
        m_frameStepDirection == FrameStepDirection::None;
    const bool deactivatedSeekCanceled = !m_isFrameSeekPending;
    const bool deactivatedSubmissionBounded =
        m_frameStepSeekSubmissionCount == 1;
    windowDeactivateValid = windowDeactivateValid
        && windowWasActive
        && deactivatedSeekStarted
        && deactivatedDirectionCleared
        && deactivatedSeekCanceled
        && deactivatedSubmissionBounded;

    activateWindow();
    raise();
    m_previousFrameButton->setFocus();
    QApplication::processEvents();
    bool videoResetValid = moveToUiFrame(100);
    sendKey(m_previousFrameButton, QEvent::KeyPress, Qt::Key_F);
    videoResetValid = videoResetValid && m_isFrameSeekPending;
    resetFrameSeekRequest();
    videoResetValid = videoResetValid
        && !m_isFrameSeekPending
        && m_frameStepDirection == FrameStepDirection::None
        && !m_isDKeyPressed
        && !m_isFKeyPressed;

    const bool tooltipValid = m_previousFrameButton->toolTip().contains(
                                  QStringLiteral("D"))
        && m_nextFrameButton->toolTip().contains(QStringLiteral("F"));
    const bool verificationPassed = shortForwardValid
        && shortBackwardValid
        && shortReleaseStopsHoldValid
        && frame271ShortValid
        && buttonStepCoreValid
        && preThresholdCompletionValid
        && firstBoundaryValid
        && lastBoundaryValid
        && longForwardValid
        && longBackwardValid
        && releaseStopsValid
        && positionAloneWaitsForFrame
        && oldFrameIgnoredValid
        && oldMediaFrameIgnoredValid
        && preRequestFrameIgnoredValid
        && directionSwitchValid
        && autoRepeatBoundedValid
        && timeoutStopsHoldValid
        && playingPauseValid
        && pulseStateHiddenValid
        && pulseAudioRestoredValid
        && audioStateUnchanged
        && vfrTimestampValid
        && cfrTimestampValid
        && editableFocusValid
        && taskLockValid
        && windowDeactivateValid
        && videoResetValid
        && tooltipValid;

    resetFrameSeekRequest();
    m_isFrameStepKeyVerificationPending = false;
    m_mediaProbeService->cancel();
    m_frameIndexService->cancel();
    QTextStream output(stdout);
    output << "FRAME_STEP_KEY_RESULT="
           << (verificationPassed ? "success" : "failure") << '\n'
           << "SHORT_FORWARD_VALID=" << shortForwardValid << '\n'
           << "SHORT_BACKWARD_VALID=" << shortBackwardValid << '\n'
           << "SHORT_RELEASE_STOPS_HOLD_VALID="
           << shortReleaseStopsHoldValid << '\n'
           << "FRAME_271_SHORT_VALID=" << frame271ShortValid << '\n'
           << "BUTTON_STEP_CORE_VALID=" << buttonStepCoreValid << '\n'
           << "PRE_THRESHOLD_COMPLETION_VALID="
           << preThresholdCompletionValid << '\n'
           << "FIRST_BOUNDARY_VALID=" << firstBoundaryValid << '\n'
           << "LAST_BOUNDARY_VALID=" << lastBoundaryValid << '\n'
           << "LONG_FORWARD_VALID=" << longForwardValid << '\n'
           << "LONG_BACKWARD_VALID=" << longBackwardValid << '\n'
           << "RELEASE_STOPS_VALID=" << releaseStopsValid << '\n'
           << "POSITION_ALONE_WAITS_FOR_FRAME="
           << positionAloneWaitsForFrame << '\n'
           << "OLD_FRAME_IGNORED_VALID=" << oldFrameIgnoredValid << '\n'
           << "OLD_MEDIA_FRAME_IGNORED_VALID="
           << oldMediaFrameIgnoredValid << '\n'
           << "PRE_REQUEST_FRAME_IGNORED_VALID="
           << preRequestFrameIgnoredValid << '\n'
           << "DIRECTION_SWITCH_VALID=" << directionSwitchValid << '\n'
           << "AUTO_REPEAT_BOUNDED_VALID="
           << autoRepeatBoundedValid << '\n'
           << "TIMEOUT_STOPS_HOLD_VALID="
           << timeoutStopsHoldValid << '\n'
           << "PLAYING_PAUSE_VALID=" << playingPauseValid << '\n'
           << "PULSE_STATE_HIDDEN_VALID=" << pulseStateHiddenValid << '\n'
           << "PULSE_AUDIO_RESTORED_VALID="
           << pulseAudioRestoredValid << '\n'
           << "AUDIO_STATE_UNCHANGED=" << audioStateUnchanged << '\n'
           << "VFR_TIMESTAMP_VALID=" << vfrTimestampValid << '\n'
           << "CFR_TIMESTAMP_VALID=" << cfrTimestampValid << '\n'
           << "EDITABLE_FOCUS_VALID=" << editableFocusValid << '\n'
           << "TASK_LOCK_VALID=" << taskLockValid << '\n'
           << "WINDOW_DEACTIVATE_VALID=" << windowDeactivateValid << '\n'
           << "WINDOW_WAS_ACTIVE=" << windowWasActive << '\n'
           << "WINDOW_DEACTIVATE_SEEK_STARTED="
           << deactivatedSeekStarted << '\n'
           << "WINDOW_DEACTIVATE_DIRECTION_CLEARED="
           << deactivatedDirectionCleared << '\n'
           << "WINDOW_DEACTIVATE_SEEK_CANCELED="
           << deactivatedSeekCanceled << '\n'
           << "WINDOW_DEACTIVATE_SUBMISSION_BOUNDED="
           << deactivatedSubmissionBounded << '\n'
           << "VIDEO_RESET_VALID=" << videoResetValid << '\n'
           << "TOOLTIP_VALID=" << tooltipValid << '\n';
    output.flush();
    QCoreApplication::exit(verificationPassed ? 0 : 1);
#endif
}

void MainWindow::completeFrameSequenceVideoUiVerification(
    const QString &sequenceDirectory)
{
#ifndef NDEBUG
    resize(minimumSize());
    QApplication::processEvents();

    auto *card = findChild<QFrame *>(
        QStringLiteral("frameSequenceVideoCard"));
    const bool initialStateValid = card
        && m_selectedSequenceVideoDirectory.isEmpty()
        && !m_createSequenceVideoButton->isEnabled()
        && !m_cancelSequenceVideoButton->isEnabled();

    QString errorMessage;
    const bool directoryAccepted = setFrameSequenceVideoDirectory(
        sequenceDirectory, &errorMessage);
    const QString expectedOutputPath = directoryAccepted
        ? QFileInfo(defaultFrameSequenceVideoOutputPath(sequenceDirectory))
              .absoluteFilePath()
        : QString();
    const bool defaultOutputValid = directoryAccepted
        && m_selectedSequenceVideoOutputPath == expectedOutputPath
        && m_createSequenceVideoButton->isEnabled();

    const int volumeBeforeLock = m_volumeSlider->value();
    const bool mutedBeforeLock = m_muteButton->isChecked();
    m_activeSequenceVideoDirectory = m_selectedSequenceVideoDirectory;
    m_activeSequenceVideoOutputPath = m_selectedSequenceVideoOutputPath;
    m_isCreatingSequenceVideo = true;
    m_isCancelingSequenceVideo = false;
    updatePlaybackControls();
    const bool taskLockValid = !m_openButton->isEnabled()
        && !m_playButton->isEnabled()
        && !m_progressSlider->isEnabled()
        && !m_previousFrameButton->isEnabled()
        && !m_nextFrameButton->isEnabled()
        && !m_seekFrameButton->isEnabled()
        && !m_frameNumberEdit->isEnabled()
        && !m_exportFrameButton->isEnabled()
        && !m_exportRangeButton->isEnabled()
        && !m_exportAllButton->isEnabled()
        && !m_selectSequenceVideoDirectoryButton->isEnabled()
        && !m_selectSequenceVideoOutputButton->isEnabled()
        && !m_createSequenceVideoButton->isEnabled()
        && m_cancelSequenceVideoButton->isEnabled()
        && m_volumeSlider->value() == volumeBeforeLock
        && m_muteButton->isChecked() == mutedBeforeLock;

    const QString activeDirectory = m_activeSequenceVideoDirectory;
    const QString activeOutput = m_activeSequenceVideoOutputPath;
    handleVideoCreationSucceeded(activeDirectory,
                                 activeOutput,
                                 2,
                                 100000,
                                 100000);
    const bool successRestoresControls = !m_isCreatingSequenceVideo
        && m_createSequenceVideoButton->isEnabled()
        && !m_cancelSequenceVideoButton->isEnabled()
        && m_sequenceVideoProgressBar->value() == 100
        && m_sequenceVideoResultEdit->text()
            == QDir::toNativeSeparators(activeOutput);

    m_activeSequenceVideoDirectory = m_selectedSequenceVideoDirectory;
    m_activeSequenceVideoOutputPath = m_selectedSequenceVideoOutputPath;
    m_isCreatingSequenceVideo = true;
    updatePlaybackControls();
    handleVideoCreationFailed(m_activeSequenceVideoDirectory,
                              m_activeSequenceVideoOutputPath,
                              tr("验证失败"));
    const bool failureRestoresControls = !m_isCreatingSequenceVideo
        && m_createSequenceVideoButton->isEnabled()
        && !m_cancelSequenceVideoButton->isEnabled()
        && m_sequenceVideoResultEdit->text().isEmpty();

    m_activeSequenceVideoDirectory = m_selectedSequenceVideoDirectory;
    m_activeSequenceVideoOutputPath = m_selectedSequenceVideoOutputPath;
    m_isCreatingSequenceVideo = true;
    m_isCancelingSequenceVideo = true;
    updatePlaybackControls();
    handleVideoCreationCanceled(m_activeSequenceVideoDirectory,
                                m_activeSequenceVideoOutputPath);
    const bool cancelRestoresControls = !m_isCreatingSequenceVideo
        && m_createSequenceVideoButton->isEnabled()
        && !m_cancelSequenceVideoButton->isEnabled()
        && m_sequenceVideoResultEdit->text().isEmpty();

    m_isExporting = true;
    updatePlaybackControls();
    const bool singleExportDisablesVideoCreation =
        !m_createSequenceVideoButton->isEnabled();
    m_isExporting = false;
    m_isSequenceExporting = true;
    updatePlaybackControls();
    const bool sequenceExportDisablesVideoCreation =
        !m_createSequenceVideoButton->isEnabled();
    m_isSequenceExporting = false;
    updatePlaybackControls();

    const QString longChinesePath = QStringLiteral(
        "E:/中文测试目录/一个用于验证右侧滚动布局不会被超长路径撑开的图片序列/"
        "合成结果_这是一个很长的中文文件名_silent.mp4");
    m_sequenceVideoResultEdit->setText(longChinesePath);
    m_sequenceVideoResultEdit->setToolTip(longChinesePath);
    QApplication::processEvents();
    auto *sideScrollArea = findChild<QScrollArea *>(
        QStringLiteral("sideScrollArea"));
    const bool longPathAndScrollValid = sideScrollArea
        && sideScrollArea->horizontalScrollBarPolicy()
            == Qt::ScrollBarAlwaysOff
        && sideScrollArea->verticalScrollBarPolicy()
            == Qt::ScrollBarAsNeeded
        && sideScrollArea->verticalScrollBar()->maximum() > 0
        && m_sequenceVideoResultEdit->toolTip() == longChinesePath;

    const bool verificationPassed = initialStateValid
        && directoryAccepted
        && defaultOutputValid
        && taskLockValid
        && successRestoresControls
        && failureRestoresControls
        && cancelRestoresControls
        && singleExportDisablesVideoCreation
        && sequenceExportDisablesVideoCreation
        && longPathAndScrollValid
        && isVisible()
        && winId() != 0;

    QTextStream output(stdout);
    output << "SEQUENCE_VIDEO_UI_RESULT="
           << (verificationPassed ? "success" : "failure") << '\n'
           << "DIRECTORY_ACCEPTED="
           << (directoryAccepted ? "true" : "false") << '\n'
           << "DEFAULT_OUTPUT_VALID="
           << (defaultOutputValid ? "true" : "false") << '\n'
           << "TASK_LOCK_VALID="
           << (taskLockValid ? "true" : "false") << '\n'
           << "SUCCESS_RESTORE_VALID="
           << (successRestoresControls ? "true" : "false") << '\n'
           << "FAILURE_RESTORE_VALID="
           << (failureRestoresControls ? "true" : "false") << '\n'
           << "CANCEL_RESTORE_VALID="
           << (cancelRestoresControls ? "true" : "false") << '\n'
           << "MUTUAL_EXCLUSION_VALID="
           << ((singleExportDisablesVideoCreation
                && sequenceExportDisablesVideoCreation)
                   ? "true" : "false") << '\n'
           << "LONG_PATH_SCROLL_VALID="
           << (longPathAndScrollValid ? "true" : "false") << '\n'
           << "DEFAULT_OUTPUT=" << expectedOutputPath << '\n';
    if (!errorMessage.isEmpty()) {
        output << "ERROR=" << errorMessage << '\n';
    }
    output.flush();
    QCoreApplication::exit(verificationPassed ? 0 : 1);
#else
    Q_UNUSED(sequenceDirectory);
#endif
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

void MainWindow::completeVideoTranscodeUiVerification()
{
#ifndef NDEBUG
    if (!m_isTranscodeUiVerificationPending
        || !m_hasMediaInfo
        || !m_hasMedia
        || m_mediaInfo.filePath != m_currentVideoPath) {
        return;
    }

    resize(minimumSize());
    QApplication::processEvents();
    auto *card = findChild<QFrame *>(QStringLiteral("videoTranscodeCard"));
    const QString expectedDefaultOutput = QFileInfo(
        defaultTranscodeOutputPath()).absoluteFilePath();
    const bool defaultStateValid = m_transcodeUiInitialStateValid
        && card
        && m_transcodeFormatCombo->currentIndex() == 0
        && m_transcodeResolutionCombo->currentIndex() == 0
        && m_transcodeFrameRateCombo->currentIndex() == 0
        && !m_transcodeCustomFpsSpin->isEnabled()
        && m_selectedTranscodeOutputPath == expectedDefaultOutput
        && m_transcodeInputEdit->text()
            == QDir::toNativeSeparators(m_currentVideoPath)
        && m_startTranscodeButton->isEnabled()
        && !m_cancelTranscodeButton->isEnabled();
    const qint64 recordedSourceSize = m_indexedFileSize;
    const bool sourceInitiallyUnchanged = !hasTranscodeSourceFileChanged();
    ++m_indexedFileSize;
    const bool simulatedSourceChangeDetected = hasTranscodeSourceFileChanged();
    m_indexedFileSize = recordedSourceSize;
    const bool sourceChangeCheckValid = sourceInitiallyUnchanged
        && simulatedSourceChangeDetected;
    const QString technicalDiagnostic = QStringLiteral(
        "ffmpeg version 8.0\nError while opening encoder: Invalid argument");
    const QString technicalFallback = tr("视频编码失败。");
    const QString simpleValidationMessage = tr("输出父目录不存在。");
    const bool uiErrorSanitizationValid =
        conciseUiError(technicalDiagnostic, technicalFallback)
            == technicalFallback
        && conciseUiError(simpleValidationMessage, technicalFallback)
            == simpleValidationMessage;

    const bool presetMappingValid = m_transcodeResolutionCombo->count() == 5
        && !m_transcodeResolutionCombo->itemData(0).toSize().isValid()
        && m_transcodeResolutionCombo->itemData(1).toSize()
            == QSize(1280, 720)
        && m_transcodeResolutionCombo->itemData(2).toSize()
            == QSize(1920, 1080)
        && m_transcodeResolutionCombo->itemData(3).toSize()
            == QSize(2560, 1440)
        && m_transcodeResolutionCombo->itemData(4).toSize()
            == QSize(3840, 2160);
    const QString popupStyleSheet = styleSheet();
    const auto popupPaletteIsReadable = [](QComboBox *comboBox) {
        if (!comboBox || !comboBox->view()) {
            return false;
        }
        comboBox->showPopup();
        QApplication::processEvents();
        const QPalette palette = comboBox->view()->palette();
        const QColor textColor = palette.color(QPalette::Active,
                                               QPalette::Text);
        const QColor baseColor = palette.color(QPalette::Active,
                                               QPalette::Base);
        const QColor highlightedTextColor = palette.color(
            QPalette::Active, QPalette::HighlightedText);
        const QColor highlightColor = palette.color(QPalette::Active,
                                                    QPalette::Highlight);
        const bool isVisible = comboBox->view()->isVisible();
        comboBox->hidePopup();
        return isVisible
            && std::abs(textColor.lightness() - baseColor.lightness()) >= 80
            && std::abs(highlightedTextColor.lightness()
                        - highlightColor.lightness()) >= 60;
    };
    const bool popupItemsValid =
        m_transcodeFormatCombo->itemText(0) == QStringLiteral("MP4")
        && m_transcodeFormatCombo->itemText(1) == QStringLiteral("MKV")
        && m_transcodeFormatCombo->itemText(2) == QStringLiteral("MOV")
        && m_transcodeResolutionCombo->itemText(0)
            == tr("保持原分辨率")
        && m_transcodeResolutionCombo->itemText(4).startsWith(
            QStringLiteral("4K"))
        && m_transcodeFrameRateCombo->itemText(0)
            == tr("保持原帧率")
        && m_transcodeFrameRateCombo->itemText(
               m_transcodeFrameRateCombo->count() - 1) == tr("自定义");
    const bool popupStyleSelectorsValid = popupStyleSheet.contains(
            QStringLiteral("QComboBox QAbstractItemView::item:hover"))
        && popupStyleSheet.contains(
            QStringLiteral("QComboBox QAbstractItemView::item:selected"))
        && popupStyleSheet.contains(
            QStringLiteral("QComboBox QAbstractItemView::item:disabled"));
    const bool comboPopupReadableValid = popupItemsValid
        && popupStyleSelectorsValid
        && popupPaletteIsReadable(m_transcodeFormatCombo)
        && popupPaletteIsReadable(m_transcodeResolutionCombo)
        && popupPaletteIsReadable(m_transcodeFrameRateCombo);
    const QStringList transcodeFieldTexts{
        tr("输入视频"),
        tr("输出格式"),
        tr("目标分辨率"),
        tr("预计输出尺寸"),
        tr("目标帧率"),
        tr("自定义帧率")
    };
    bool transcodeFieldLabelsReadableValid = true;
    for (const QString &fieldText : transcodeFieldTexts) {
        QLabel *matchingLabel = nullptr;
        const QList<QLabel *> labels = card->findChildren<QLabel *>();
        for (QLabel *label : labels) {
            if (label->text() == fieldText) {
                matchingLabel = label;
                break;
            }
        }
        if (!matchingLabel
            || matchingLabel->palette()
                   .color(QPalette::Active, QPalette::WindowText)
                   .lightness() < 120) {
            transcodeFieldLabelsReadableValid = false;
            break;
        }
    }
    const QSize fourByThree = estimatedTranscodeSize(
        QSize(640, 480), QSize(1920, 1080));
    const QSize portrait = estimatedTranscodeSize(
        QSize(720, 1280), QSize(1920, 1080));
    const bool estimatedSizeValid = fourByThree == QSize(1440, 1080)
        && portrait.isValid()
        && portrait.width() <= 1920
        && portrait.height() <= 1080
        && portrait.width() % 2 == 0
        && portrait.height() % 2 == 0;

    m_transcodeFormatCombo->setCurrentIndex(1);
    const bool mkvSuffixValid = QFileInfo(
        m_selectedTranscodeOutputPath).suffix()
                                    .compare(QStringLiteral("mkv"),
                                             Qt::CaseInsensitive) == 0
        && !m_selectedTranscodeOutputPath.endsWith(
            QStringLiteral(".mp4.mkv"), Qt::CaseInsensitive);
    m_transcodeFormatCombo->setCurrentIndex(2);
    const bool movSuffixValid = QFileInfo(
        m_selectedTranscodeOutputPath).suffix()
                                    .compare(QStringLiteral("mov"),
                                             Qt::CaseInsensitive) == 0;
    m_transcodeFormatCombo->setCurrentIndex(0);
    const bool mp4SuffixValid = QFileInfo(
        m_selectedTranscodeOutputPath).suffix()
                                    .compare(QStringLiteral("mp4"),
                                             Qt::CaseInsensitive) == 0;
    const bool formatSuffixValid = mkvSuffixValid
        && movSuffixValid
        && mp4SuffixValid;

    m_transcodeFrameRateCombo->setCurrentIndex(
        m_transcodeFrameRateCombo->count() - 1);
    m_transcodeCustomFpsSpin->setValue(29.970);
    updateVideoTranscodeControls();
    const bool customFrameRateValid = m_transcodeCustomFpsSpin->isEnabled()
        && m_transcodeCustomFpsSpin->minimum() == 1.0
        && m_transcodeCustomFpsSpin->maximum() == 240.0
        && m_transcodeCustomFpsSpin->decimals() == 3
        && std::abs(selectedTranscodeFrameRate() - 29.970) < 0.000001;
    m_transcodeFrameRateCombo->setCurrentIndex(0);
    const bool keepsFrameRateValid = selectedTranscodeFrameRate() == 0.0
        && m_transcodeFrameRateHintLabel->text().contains(
            QStringLiteral("VFR"));
    const QSize upscaleSize = estimatedTranscodeSize(
        QSize(640, 360), QSize(1920, 1080));
    const bool upscaleDetectionValid = upscaleSize == QSize(1920, 1080);

    const int volumeBeforeLock = m_volumeSlider->value();
    const bool mutedBeforeLock = m_muteButton->isChecked();
    VideoTranscodeRequest taskRequest;
    taskRequest.inputFilePath = QFileInfo(m_currentVideoPath)
                                    .absoluteFilePath();
    taskRequest.outputFilePath = QFileInfo(m_selectedTranscodeOutputPath)
                                     .absoluteFilePath();
    m_activeTranscodeRequest = taskRequest;
    m_isTranscoding = true;
    m_isCancelingTranscode = false;
    updatePlaybackControls();
    const bool taskLockValid = !m_openButton->isEnabled()
        && !m_playButton->isEnabled()
        && !m_pauseButton->isEnabled()
        && !m_stopButton->isEnabled()
        && !m_progressSlider->isEnabled()
        && !m_previousFrameButton->isEnabled()
        && !m_nextFrameButton->isEnabled()
        && !m_seekFrameButton->isEnabled()
        && !m_exportFrameButton->isEnabled()
        && !m_exportRangeButton->isEnabled()
        && !m_exportAllButton->isEnabled()
        && !m_createSequenceVideoButton->isEnabled()
        && !m_transcodeFormatCombo->isEnabled()
        && !m_transcodeResolutionCombo->isEnabled()
        && !m_transcodeFrameRateCombo->isEnabled()
        && !m_selectTranscodeOutputButton->isEnabled()
        && !m_startTranscodeButton->isEnabled()
        && m_cancelTranscodeButton->isEnabled()
        && m_volumeSlider->value() == volumeBeforeLock
        && m_muteButton->isChecked() == mutedBeforeLock;

    VideoTranscodeResult result;
    result.outputFilePath = taskRequest.outputFilePath;
    result.inputDurationUs = m_mediaInfo.durationMs * 1000;
    result.outputFrameCount = 250;
    handleTranscodeSucceeded(taskRequest, result);
    const bool successRestoreValid = !m_isTranscoding
        && m_transcodeFormatCombo->isEnabled()
        && !m_cancelTranscodeButton->isEnabled()
        && m_transcodeProgressBar->value() == 100
        && m_transcodeResultEdit->text()
            == QDir::toNativeSeparators(result.outputFilePath);

    m_transcodeResultEdit->clear();
    m_activeTranscodeRequest = taskRequest;
    m_isTranscoding = true;
    updatePlaybackControls();
    handleTranscodeFailed(taskRequest, tr("验证失败"));
    const bool failureRestoreValid = !m_isTranscoding
        && m_transcodeFormatCombo->isEnabled()
        && !m_cancelTranscodeButton->isEnabled()
        && m_transcodeResultEdit->text().isEmpty();

    m_activeTranscodeRequest = taskRequest;
    m_isTranscoding = true;
    m_isCancelingTranscode = true;
    updatePlaybackControls();
    handleTranscodeCanceled(taskRequest);
    const bool cancelRestoreValid = !m_isTranscoding
        && m_transcodeFormatCombo->isEnabled()
        && !m_cancelTranscodeButton->isEnabled()
        && m_transcodeResultEdit->text().isEmpty();

    m_isExporting = true;
    updatePlaybackControls();
    const bool singleExportLockValid = !m_startTranscodeButton->isEnabled();
    m_isExporting = false;
    m_isSequenceExporting = true;
    updatePlaybackControls();
    const bool sequenceExportLockValid = !m_startTranscodeButton->isEnabled();
    m_isSequenceExporting = false;
    m_isCreatingSequenceVideo = true;
    updatePlaybackControls();
    const bool sequenceVideoLockValid = !m_startTranscodeButton->isEnabled();
    m_isCreatingSequenceVideo = false;
    updatePlaybackControls();
    const bool mutualExclusionValid = singleExportLockValid
        && sequenceExportLockValid
        && sequenceVideoLockValid;

    const QString longChinesePath = QStringLiteral(
        "E:/中文测试目录/一个用于验证右侧滚动布局不会被超长路径撑开的目录/"
        "这是一个非常长的中文视频文件名_transcoded.mp4");
    m_transcodeResultEdit->setText(longChinesePath);
    m_transcodeResultEdit->setToolTip(longChinesePath);
    QApplication::processEvents();
    auto *sideScrollArea = findChild<QScrollArea *>(
        QStringLiteral("sideScrollArea"));
    const bool longPathAndScrollValid = sideScrollArea
        && sideScrollArea->horizontalScrollBarPolicy()
            == Qt::ScrollBarAlwaysOff
        && sideScrollArea->verticalScrollBarPolicy()
            == Qt::ScrollBarAsNeeded
        && sideScrollArea->verticalScrollBar()->maximum() > 0
        && m_transcodeResultEdit->toolTip() == longChinesePath;

    const bool verificationPassed = defaultStateValid
        && sourceChangeCheckValid
        && uiErrorSanitizationValid
        && presetMappingValid
        && comboPopupReadableValid
        && transcodeFieldLabelsReadableValid
        && estimatedSizeValid
        && formatSuffixValid
        && customFrameRateValid
        && keepsFrameRateValid
        && upscaleDetectionValid
        && taskLockValid
        && successRestoreValid
        && failureRestoreValid
        && cancelRestoreValid
        && mutualExclusionValid
        && longPathAndScrollValid
        && isVisible()
        && winId() != 0;

    m_isTranscodeUiVerificationPending = false;
    m_mediaProbeService->cancel();
    m_frameIndexService->cancel();
    QTextStream output(stdout);
    output << "VIDEO_TRANSCODE_UI_RESULT="
           << (verificationPassed ? "success" : "failure") << '\n'
           << "DEFAULT_STATE_VALID="
           << (defaultStateValid ? "true" : "false") << '\n'
           << "SOURCE_CHANGE_CHECK_VALID="
           << (sourceChangeCheckValid ? "true" : "false") << '\n'
           << "UI_ERROR_SANITIZATION_VALID="
           << (uiErrorSanitizationValid ? "true" : "false") << '\n'
           << "PRESET_MAPPING_VALID="
           << (presetMappingValid ? "true" : "false") << '\n'
           << "COMBO_POPUP_READABLE_VALID="
           << (comboPopupReadableValid ? "true" : "false") << '\n'
           << "TRANSCODE_FIELD_LABELS_READABLE_VALID="
           << (transcodeFieldLabelsReadableValid ? "true" : "false") << '\n'
           << "ESTIMATED_SIZE_VALID="
           << (estimatedSizeValid ? "true" : "false") << '\n'
           << "FORMAT_SUFFIX_VALID="
           << (formatSuffixValid ? "true" : "false") << '\n'
           << "CUSTOM_FPS_VALID="
           << (customFrameRateValid ? "true" : "false") << '\n'
           << "KEEP_VFR_VALID="
           << (keepsFrameRateValid ? "true" : "false") << '\n'
           << "UPSCALE_DETECTION_VALID="
           << (upscaleDetectionValid ? "true" : "false") << '\n'
           << "TASK_LOCK_VALID="
           << (taskLockValid ? "true" : "false") << '\n'
           << "RESTORE_VALID="
           << ((successRestoreValid
                && failureRestoreValid
                && cancelRestoreValid) ? "true" : "false") << '\n'
           << "MUTUAL_EXCLUSION_VALID="
           << (mutualExclusionValid ? "true" : "false") << '\n'
           << "LONG_PATH_SCROLL_VALID="
           << (longPathAndScrollValid ? "true" : "false") << '\n'
           << "DEFAULT_OUTPUT=" << expectedDefaultOutput << '\n';
    output.flush();
    QCoreApplication::exit(verificationPassed ? 0 : 1);
#endif
}

void MainWindow::updatePlaybackControls()
{
    const bool isSequenceExportActive = m_isSequenceExporting
        || m_frameSequenceExportService->isRunning();
    const bool isSequenceVideoActive = m_isCreatingSequenceVideo
        || m_frameSequenceVideoService->isRunning();
    const bool isTranscodeActive = m_isTranscoding
        || m_videoTranscodeService->isRunning();
    m_openButton->setEnabled(!isSequenceVideoActive && !isTranscodeActive);
    m_playButton->setEnabled(
        m_hasMedia
        && m_playbackState != QMediaPlayer::PlayingState
        && !m_isFrameSeekPending
        && !isSequenceExportActive
        && !isSequenceVideoActive
        && !isTranscodeActive);
    m_pauseButton->setEnabled(
        m_hasMedia
        && m_playbackState == QMediaPlayer::PlayingState
        && !isSequenceVideoActive
        && !isTranscodeActive);
    m_stopButton->setEnabled(
        m_hasMedia
        && m_playbackState != QMediaPlayer::StoppedState
        && !isTranscodeActive);
    m_progressSlider->setEnabled(
        m_hasMedia
        && m_duration > 0
        && !m_isFrameSeekPending
        && !isSequenceExportActive
        && !isSequenceVideoActive
        && !isTranscodeActive);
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
               "tasks=ffprobe(media:%1,index:%2),ffmpeg(single:%3,sequence:%4,video:%5,transcode:%6)")
        .arg(m_mediaProbeService->isRunning() ? 1 : 0)
        .arg(m_frameIndexService->isRunning() ? 1 : 0)
        .arg(m_frameExportService->isRunning() ? 1 : 0)
        .arg(m_frameSequenceExportService->isRunning() ? 1 : 0)
        .arg(m_frameSequenceVideoService->isRunning() ? 1 : 0)
        .arg(m_videoTranscodeService->isRunning() ? 1 : 0);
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
