#include "ui/MainWindow.h"
#include "ui/AuroraBackground.h"
#include "ui/AuroraControls.h"

#include "export/FrameExportService.h"
#include "export/FrameSequenceExportService.h"
#include "export/FrameSequenceVideoService.h"
#include "frame/FrameIndexService.h"
#include "media/MediaProbeService.h"
#include "player/VideoPlayerController.h"
#ifdef VIDEOMAGIC_LIBMPV_INDEXED
#include "ui/PixelPointDialog.h"
#endif
#if defined(VIDEOMAGIC_PLAYBACK_DIAGNOSTICS) && defined(VIDEOMAGIC_LIBMPV_INDEXED)
#include "player/MpvPlaybackBackend.h"
#include <QGraphicsView>
#include <QMap>
#include <QToolButton>
#endif

#include <QAbstractItemView>
#include <QAbstractSpinBox>
#include <QApplication>
#include <QColor>
#include <QComboBox>
#include <QCoreApplication>
#include <QCursor>
#include <QDateTime>
#include <QDir>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QEvent>
#include <QEventLoop>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QIcon>
#include <QIntValidator>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QMimeData>
#include <QMouseEvent>
#include <QPalette>
#include <QPainter>
#include <QProgressBar>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QRegularExpressionValidator>
#include <QScrollArea>
#include <QScrollBar>
#include <QSaveFile>
#include <QScreen>
#include <QSignalBlocker>
#include <QSize>
#include <QSizePolicy>
#include <QSlider>
#include <QSplitter>
#include <QStringList>
#include <QStyle>
#include <QTextEdit>
#include <QTextStream>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>
#ifndef VIDEOMAGIC_USE_LIBMPV
#include <QVideoFrame>
#include <QVideoFrameFormat>
#include <QVideoWidget>
#include <QVideoSink>
#endif
#include <QWidget>
#include <QDebug>
#include <QtGlobal>

#include <algorithm>
#include <cstdio>
#include <cmath>
#include <limits>
#include <memory>
#include <utility>
#ifdef VIDEOMAGIC_LIBMPV_INDEXED
#include <QBuffer>
#include <QFutureWatcher>
#include <QtConcurrent/QtConcurrentRun>
#endif
#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif
#include "ui/NativeTitleBar.h"

namespace
{
constexpr int kProgressMaximum = 10000;
constexpr int kDefaultVolume = 100;
constexpr int kFrameSeekTimeoutMs = 1000;
constexpr int kFrameStepHoldThresholdMs = 300;
constexpr int kIndexedFrameStepRepeatIntervalMs = 125;
constexpr int kPlayerControlsIdleMs = 2000;
constexpr int kPlayerCursorSampleMs = 100;
constexpr int kPlayerWaitNoticeDelayMs = 300;
constexpr qint64 kLargeSequenceExportThreshold = 500;

const QStringList kVideoExtensions = QStringLiteral(
    "mp4 mov mkv avi wmv m4v webm ts mts m2ts mpg mpeg flv 3gp mxf vob").split(' ');

QIcon displayModeIcon(const QWidget *widget, QStyle::StandardPixmap icon)
{
    QPixmap pixels = widget->style()->standardIcon(icon).pixmap(18, 18);
    QPainter painter(&pixels);
    painter.setCompositionMode(QPainter::CompositionMode_SourceIn);
    painter.fillRect(pixels.rect(), QColor(QStringLiteral("#85efff")));
    painter.end();
    return QIcon(pixels);
}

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

QString playbackStateText(PlaybackTypes::PlaybackState state)
{
    switch (state) {
    case PlaybackTypes::StoppedState:
        return QStringLiteral("Stopped");
    case PlaybackTypes::PlayingState:
        return QStringLiteral("Playing");
    case PlaybackTypes::PausedState:
        return QStringLiteral("Paused");
    }

    return QStringLiteral("Unknown");
}

QString mediaStatusText(PlaybackTypes::MediaStatus status)
{
    switch (status) {
    case PlaybackTypes::NoMedia:
        return QStringLiteral("NoMedia");
    case PlaybackTypes::LoadingMedia:
        return QStringLiteral("LoadingMedia");
    case PlaybackTypes::LoadedMedia:
        return QStringLiteral("LoadedMedia");
    case PlaybackTypes::StalledMedia:
        return QStringLiteral("StalledMedia");
    case PlaybackTypes::BufferingMedia:
        return QStringLiteral("BufferingMedia");
    case PlaybackTypes::BufferedMedia:
        return QStringLiteral("BufferedMedia");
    case PlaybackTypes::EndOfMedia:
        return QStringLiteral("EndOfMedia");
    case PlaybackTypes::InvalidMedia:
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
    m_frameStepHoldTimer->setTimerType(Qt::PreciseTimer);
    connect(m_frameStepHoldTimer,
            &QTimer::timeout,
            this,
            &MainWindow::handleFrameStepHoldTimeout);
    m_stepPresentationTimer = new QTimer(this);
    m_stepPresentationTimer->setSingleShot(true);
    m_stepPresentationTimer->setTimerType(Qt::PreciseTimer);
    connect(m_stepPresentationTimer, &QTimer::timeout, this, [this] {
        if (!m_stepPresentationActive || !m_isFrameSeekPending) return;
        setStatusText(m_playerSourceIndexFrames > 0
            ? tr("等待第%1帧：播放器已索引%2 / %3")
                .arg(m_activeSeekUiFrameNumber).arg(m_playerSourceIndexFrames).arg(totalFrameText())
            : tr("正在确认第%1帧").arg(m_activeSeekUiFrameNumber));
    });
    setupUi();
    setAcceptDrops(true);
    m_videoWidget->setAcceptDrops(true);
    installFrameStepEventFilters();
    m_isStyleLoaded = loadStyleSheet();
    setupIcons();
    connectUi();
    connectPlayerController();
    setupIndexedPngExport();
#ifdef VIDEOMAGIC_LIBMPV_INDEXED
    setupPixelPointTool();
#endif
    connectMediaProbeService();
    connectFrameIndexService();
    connectFrameExportService();
    connectFrameSequenceExportService();
    connectFrameSequenceVideoService();
    connectVideoTranscodeService();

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
    setupIndexedLocationVerification();
    setupStartupVerification();
    setupMediaUiVerification();
    setupFrameSequenceVideoUiVerification();
    setupVideoTranscodeUiVerification();
    setupFrameStepKeyVerification();
    setupFrameDeliveryVerification();
}

MainWindow::~MainWindow()
{
    cancelIndexedPng();
    resetFrameSeekRequest();
    m_videoTranscodeService->cancel();
    m_frameSequenceVideoService->cancel();
    m_frameSequenceExportService->cancel();
    m_frameExportService->cancel();
    m_frameIndexService->cancel();
    m_playerController->shutdown();
}

bool MainWindow::event(QEvent *event)
{
    if (event->type() == QEvent::WindowDeactivate
        || event->type() == QEvent::Hide
        || event->type() == QEvent::Close) {
        m_pendingPausedStep = FrameStepDirection::None;
        m_pendingPreviewPng = false;
#ifdef VIDEOMAGIC_PLAYBACK_DIAGNOSTICS
        if (m_isDKeyPressed || m_isFKeyPressed || m_isFrameStepContinuous
            || !m_playerController->confirmedSourceFrame().isEmpty()) {
            qInfo() << "HOLD_TRACE_WINDOW event=" << event->type()
                << "active=" << (QApplication::activeWindow() == this)
                << "pending=" << m_isFrameSeekPending
                << "identity=" << m_playerController->confirmedSourceFrame();
        }
#endif
        bool keepSaveIdentity = false;
        bool keepPixelPointIdentity = false;
#ifdef VIDEOMAGIC_LIBMPV_INDEXED
        keepSaveIdentity = event->type() == QEvent::WindowDeactivate
            && m_pngDialog && !m_isFrameSeekPending
            && m_playerController->sourceFrameMatches(m_pngExpected);
        keepPixelPointIdentity = event->type() == QEvent::WindowDeactivate
            && m_pixelPointDialog && !m_isFrameSeekPending
            && m_playerController->sourceFrameMatches(m_playerController->confirmedSourceFrame());
#endif
        const bool keepIndexedRequest = event->type() == QEvent::WindowDeactivate
            && m_playerController->supportsIndexedFrameLocation()
            && m_isFrameSeekPending;
        const bool keepDisplayIdentity = m_changingDisplayMode && event->type() != QEvent::Close;
        const bool keepOpenIdentity = m_isChoosingVideo && event->type() == QEvent::WindowDeactivate;
        if (keepSaveIdentity || keepPixelPointIdentity || keepIndexedRequest
            || keepDisplayIdentity || keepOpenIdentity) {
            clearFrameStepKeyState();
        } else {
            resetFrameSeekRequest();
        }
    }
    if ((event->type() == QEvent::KeyPress
         || event->type() == QEvent::KeyRelease)
        && eventFilter(this, event)) {
        return true;
    }
#if defined(Q_OS_WIN) && defined(VIDEOMAGIC_DARK_TITLE_BAR)
    if (NativeTitleBar::needsUpdate(event->type())) {
        const bool handled = QMainWindow::event(event);
        NativeTitleBar::applyColors(internalWinId());
        return handled;
    }
#endif
    return QMainWindow::event(event);
}

bool MainWindow::eventFilter(QObject *watched, QEvent *event)
{
    if (event->type() == QEvent::Paint && !m_stepButtonImages.isEmpty()) {
        auto *widget = qobject_cast<QWidget *>(watched);
        const auto image = m_stepButtonImages.constFind(widget);
        if (image != m_stepButtonImages.cend() && !widget->isEnabled()
            && image->geometry == widget->geometry()
            && image->surface.devicePixelRatio() == widget->devicePixelRatioF()
            && image->surface.deviceIndependentSize().toSize() == widget->parentWidget()->size()) {
            QPainter painter(widget);
            painter.drawPixmap(-widget->pos(), image->surface);
            return true;
        }
    }
    // Native video surfaces and editable children can receive drops before the main window.
    if (event->type() == QEvent::DragEnter || event->type() == QEvent::DragMove
        || event->type() == QEvent::Drop) {
        auto *drop = static_cast<QDropEvent *>(event);
        if (drop->mimeData()->hasUrls()) {
            handleVideoDrop(drop, event->type() == QEvent::Drop);
            return true;
        }
    }
    if (m_isFocusPlayback && (event->type() == QEvent::MouseMove
        || event->type() == QEvent::MouseButtonPress || event->type() == QEvent::MouseButtonRelease
        || event->type() == QEvent::Wheel)) {
#ifdef VIDEOMAGIC_PLAYBACK_DIAGNOSTICS
        if (m_isolatingVisualInput) return QMainWindow::eventFilter(watched, event);
#endif
        auto *receiver = qobject_cast<QWidget *>(watched);
        if (receiver && m_playerStage && (receiver == m_playerStage || m_playerStage->isAncestorOf(receiver))) {
            if (event->type() == QEvent::MouseMove) {
                trackPlayerCursor(static_cast<QMouseEvent *>(event)->globalPosition().toPoint());
            } else if (m_playerControlsVisible) {
                m_playerControlsIdleClock.start();
            }
        }
    }
    if (event->type() != QEvent::KeyPress
        && event->type() != QEvent::KeyRelease) {
        return QMainWindow::eventFilter(watched, event);
    }

    auto *keyEvent = static_cast<QKeyEvent *>(event);
    if (QApplication::activeWindow() == this && !QApplication::activeModalWidget()
        && !QApplication::activePopupWidget()) {
        auto *receiver = qobject_cast<QWidget *>(watched);
        const bool ownWidget = receiver && (receiver == this || isAncestorOf(receiver));
        if (ownWidget && keyEvent->key() == Qt::Key_O && keyEvent->modifiers() == Qt::ControlModifier) {
            if (event->type() == QEvent::KeyPress && !keyEvent->isAutoRepeat()) openVideo();
            return true;
        }
        if (ownWidget && m_isFocusPlayback && keyEvent->key() == Qt::Key_Tab
            && keyEvent->modifiers() == Qt::NoModifier) {
            bool editing = false;
            for (QWidget *focus = QApplication::focusWidget(); focus && focus != this; focus = focus->parentWidget()) {
                if (qobject_cast<QLineEdit *>(focus) || qobject_cast<QTextEdit *>(focus)
                    || qobject_cast<QPlainTextEdit *>(focus) || qobject_cast<QAbstractSpinBox *>(focus)
                    || qobject_cast<QComboBox *>(focus)) editing = true;
            }
            if (!editing) {
                if (event->type() == QEvent::KeyPress && !keyEvent->isAutoRepeat()) {
                    setPlayerControlsVisible(!m_playerControlsVisible);
                }
                return true;
            }
        }
    }
    if ((keyEvent->key() == Qt::Key_F11 || keyEvent->key() == Qt::Key_Escape)
        && keyEvent->modifiers() == Qt::NoModifier
        && QApplication::activeWindow() == this && !QApplication::activeModalWidget()
        && !QApplication::activePopupWidget()) {
        auto *receiver = qobject_cast<QWidget *>(watched);
        const bool ownWidget = receiver && (receiver == this || isAncestorOf(receiver));
        if (ownWidget && (keyEvent->key() == Qt::Key_F11 || isFullScreen() || m_isFocusPlayback)) {
            if (event->type() == QEvent::KeyPress && !keyEvent->isAutoRepeat()) {
                if (keyEvent->key() == Qt::Key_F11 || isFullScreen()) togglePlaybackFullScreen();
                else setFocusPlayback(false);
            }
            return true;
        }
    }
    const bool isPlaybackToggle = keyEvent->key() == Qt::Key_Space;
    FrameStepDirection direction = FrameStepDirection::None;
    if (keyEvent->key() == Qt::Key_D) {
        direction = FrameStepDirection::Backward;
    } else if (keyEvent->key() == Qt::Key_F) {
        direction = FrameStepDirection::Forward;
    } else if (!isPlaybackToggle) {
        return QMainWindow::eventFilter(watched, event);
    }

    auto *watchedWidget = qobject_cast<QWidget *>(watched);
    if (!watchedWidget
        || (watchedWidget != this && !isAncestorOf(watchedWidget))) {
        return QMainWindow::eventFilter(watched, event);
    }

    const bool isKeyRelease = event->type() == QEvent::KeyRelease;
    if (!isPlaybackToggle && isKeyRelease && !keyEvent->isAutoRepeat()) {
#ifdef VIDEOMAGIC_PLAYBACK_DIAGNOSTICS
        if (m_isDKeyPressed || m_isFKeyPressed || m_isFrameStepContinuous) {
            qInfo() << "HOLD_TRACE_RELEASE key=" << keyEvent->key()
                << "receiver=" << watchedWidget->objectName()
                << "active=" << (QApplication::activeWindow() == this)
                << "pending=" << m_isFrameSeekPending;
        }
#endif
        handleFrameStepKeyReleased(direction);
    }

    if (!isPlaybackToggle && !isKeyRelease && !keyEvent->isAutoRepeat()
        && m_playerController->supportsIndexedFrameLocation()) {
        const QWidget *focusWidget = QApplication::focusWidget();
        qInfo().noquote() << "FRAME_STEP_KEY_INPUT key=" << keyEvent->key()
            << "focus=" << (focusWidget ? focusWidget->objectName() : QString())
            << "active=" << (QApplication::activeWindow() == this)
            << "modifiers=" << keyEvent->modifiers().toInt()
            << "allowed=" << canUseFrameStepKeys();
    }

    if (QApplication::activeWindow() != this
        || QApplication::activeModalWidget()) {
        if (!isPlaybackToggle) resetFrameSeekRequest();
        return QMainWindow::eventFilter(watched, event);
    }

    bool hasEditableFocus = false;
    for (QWidget *focusWidget = QApplication::focusWidget();
         focusWidget && focusWidget != this;
         focusWidget = focusWidget->parentWidget()) {
        if (focusWidget == m_frameNumberEdit
            && (isPlaybackToggle || m_playerController->supportsIndexedFrameLocation())) {
            continue;
        }
        const auto *lineEdit = qobject_cast<QLineEdit *>(focusWidget);
        if (isPlaybackToggle && lineEdit && lineEdit->isReadOnly()) continue;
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
    if (isPlaybackToggle) {
        if (!isKeyRelease) {
            if (m_playbackState == PlaybackTypes::PlayingState) {
                if (m_pauseButton->isEnabled()) pauseVideo();
            } else if (m_playButton->isEnabled()) {
                playVideo();
            }
        }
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
        if (m_playerStage && (childWidget == m_playerStage || m_playerStage->isAncestorOf(childWidget))) {
            childWidget->setMouseTracking(true);
        }
    }
}

void MainWindow::dragEnterEvent(QDragEnterEvent *event)
{
    handleVideoDrop(event, false);
}

void MainWindow::dropEvent(QDropEvent *event)
{
    handleVideoDrop(event, true);
}

void MainWindow::handleVideoDrop(QDropEvent *event, bool openFile)
{
    event->ignore();
    if (!event->possibleActions().testFlag(Qt::CopyAction)
        || m_isChoosingVideo || QApplication::activeModalWidget()
        || m_isCreatingSequenceVideo || m_frameSequenceVideoService->isRunning()
        || m_isTranscoding || m_videoTranscodeService->isRunning()
        || m_isExporting || m_frameExportService->isRunning()
        || m_isSequenceExporting || m_frameSequenceExportService->isRunning()
        || m_playerController->isSourceFrameImagePending()) {
        return;
    }
    const auto urls = event->mimeData()->urls();
    if (urls.size() != 1 || !urls.first().isLocalFile()) return;
    const QFileInfo file(urls.first().toLocalFile());
    if (!file.isAbsolute() || !kVideoExtensions.contains(file.suffix(), Qt::CaseInsensitive)) return;
    // Only touch the filesystem on release, never on every mouse move.
    if (openFile) {
        if (!file.isFile() || !file.isReadable() || file.size() <= 0) {
            setStatusText(tr("无法打开拖入的文件，请选择可读的非空视频。"));
            return;
        }
        if (!loadVideoFile(file.absoluteFilePath())) return;
        wakePlayerControls();
    }
    // Never advertise a move to Explorer, even when Shift is held.
    event->setDropAction(Qt::CopyAction);
    event->accept();
}

void MainWindow::openVideo()
{
    if (m_isCreatingSequenceVideo
        || m_frameSequenceVideoService->isRunning()
        || m_isTranscoding
        || m_videoTranscodeService->isRunning()) {
        return;
    }

    clearFrameStepKeyState();
    m_pendingPausedStep = FrameStepDirection::None;
    m_pendingPreviewPng = false;
    m_isChoosingVideo = true;
    wakePlayerControls();
    QFileDialog dialog(this, tr("选择视频"));
    dialog.setObjectName(QStringLiteral("openVideoDialog"));
    dialog.setFileMode(QFileDialog::ExistingFile);
    dialog.setNameFilter(tr("视频文件 (*.%1);;所有文件 (*.*)").arg(kVideoExtensions.join(QStringLiteral(" *."))));
#ifdef VIDEOMAGIC_PLAYBACK_DIAGNOSTICS
    if (QCoreApplication::arguments().contains(QStringLiteral("--verify-indexed-step"))) {
        dialog.setOption(QFileDialog::DontUseNativeDialog);
    }
#endif
    const bool accepted = dialog.exec() == QDialog::Accepted;
    const QString videoPath = accepted && !dialog.selectedFiles().isEmpty() ? dialog.selectedFiles().first() : QString();
    m_isChoosingVideo = false;
    wakePlayerControls();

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
    m_isTimePreview = false;
    ++m_mediaGeneration;
    if (m_mediaGeneration == 0) {
        ++m_mediaGeneration;
    }
    m_frameSequenceExportService->cancel();
    resetFrameSequenceExport();
    m_frameExportService->cancel();
    resetFrameExport();
    m_frameIndexService->cancel();
    qInfo().noquote() << "MEDIA_LOAD source=" << absolutePath;
    m_currentVideoPath = absolutePath;
    m_lastLoggedBufferProgress = -1.0F;
    m_probeDiagnosticStartMs = -1;
    m_indexDiagnosticStartMs = -1;
    m_lastDiagnosticPositionNs = -1;
    m_lastDiagnosticVideoFrameNs = -1;
    m_hasMedia = false;
    m_playbackState = PlaybackTypes::StoppedState;
    m_mediaStatus = PlaybackTypes::LoadingMedia;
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
    m_isTimePreview = false;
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
        || m_playbackState != PlaybackTypes::PlayingState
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
    m_isTimePreview = false;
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
    requestFrameStep(FrameStepDirection::Backward);
}

void MainWindow::seekToNextFrame()
{
    requestFrameStep(FrameStepDirection::Forward);
}

void MainWindow::exportCurrentFrame()
{
    if (m_playerController->supportsIndexedFrameLocation()) {
        exportIndexedPng();
        return;
    }
    const qint64 uiFrameNumber = m_currentUiFrameNumber;
    if (!m_playerController->supportsPreciseFrameAccess()
        || !m_hasMedia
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

    if (m_playbackState == PlaybackTypes::PlayingState) {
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
    if (m_playerController->supportsIndexedFrameLocation()) {
        cancelIndexedPng();
        return;
    }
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
    if (m_playbackState == PlaybackTypes::PlayingState) {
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
    if (m_playbackState == PlaybackTypes::PlayingState) {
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
    m_muteButton->setToolTip(m_muteButton->text());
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
    m_isTimePreview = m_playerController->supportsIndexedFrameLocation();
    m_pendingPausedStep = FrameStepDirection::None;
    m_pendingPreviewPng = false;
    if (m_isTimePreview) clearFrameStepKeyState();
    if (m_isTimePreview) {
        m_frameNumberEdit->clear();
        updateCurrentFrameFromInternalIndex(-1);
    } else {
        updateCurrentFrame(m_position);
    }
    logPlaybackDiagnostic(
        QStringLiteral("SLIDER_SEEK target_ms=%1 playback_state=%2 %3")
            .arg(m_position)
            .arg(playbackStateText(m_playbackState))
            .arg(playbackDiagnosticTaskState()));
    m_playerController->setPosition(m_position);
    if (m_isTimePreview && m_playbackState != PlaybackTypes::PlayingState) {
        setStatusText(tr("时间预览，帧号未确认"));
    }
}

void MainWindow::handlePositionChanged(qint64 position)
{
    // Indexed seeks publish intermediate decoder positions, including late ones.
    if (m_stepPresentationActive || (m_isFrameSeekPending && m_playerController->supportsIndexedFrameLocation())
        || (m_useConfirmedPosition && !m_isTimePreview && !m_isSeeking
            && m_playbackState == PlaybackTypes::PausedState)) return;
    m_position = qMax<qint64>(0, position);
    recordPlaybackPositionTiming(m_position);
    if (m_isSeeking) {
        return;
    }

    m_progressSlider->setValue(sliderFromPosition(m_position));
    updateTimeLabel(m_position);
    if (m_playerController->supportsIndexedFrameLocation()) {
        updateCurrentFrame(m_position);
        return;
    }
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

#ifndef VIDEOMAGIC_USE_LIBMPV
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
#endif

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

void MainWindow::handlePlaybackStateChanged(PlaybackTypes::PlaybackState state)
{
    const bool isInternalDecodePulseTransition = m_isFrameSeekPending
        && m_isFrameSeekDecodePulse
        && (state == PlaybackTypes::PlayingState
            || state == PlaybackTypes::PausedState);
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

    const bool stateChanged = m_playbackState != state;
    m_playbackState = state;
    if (stateChanged && (state == PlaybackTypes::PlayingState
        || state == PlaybackTypes::StoppedState)) {
        resetFrameSeekRequest();
    }
    if (state == PlaybackTypes::PlayingState) {
        m_lastDiagnosticPositionNs = -1;
        m_lastDiagnosticVideoFrameNs = -1;
    }
    logPlaybackDiagnostic(
        QStringLiteral("PLAYBACK_STATE state=%1 position_ms=%2 %3")
            .arg(playbackStateText(state))
            .arg(m_position)
            .arg(playbackDiagnosticTaskState()));
    if (state == PlaybackTypes::PausedState) {
        restorePausedSourceFrame();
        QTimer::singleShot(0, this, &MainWindow::resumePendingFrameStep);
    }
    if (stateChanged && m_playerHideTimer && m_isFocusPlayback) wakePlayerControls();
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

    if (m_mediaStatus == PlaybackTypes::EndOfMedia) {
        setStatusText(tr("播放结束"));
        return;
    }

    switch (state) {
    case PlaybackTypes::PlayingState:
        setStatusText(tr("正在播放"));
        break;
    case PlaybackTypes::PausedState:
        if (!m_isFrameSeekPending) {
            setStatusText(m_isTimePreview ? tr("时间预览，帧号未确认") : tr("已暂停"));
        }
        break;
    case PlaybackTypes::StoppedState:
        setStatusText(m_isTimePreview ? tr("时间预览，帧号未确认") : tr("已停止"));
        break;
    }
}

void MainWindow::handleMediaStatusChanged(PlaybackTypes::MediaStatus status)
{
    m_mediaStatus = status;
    logPlaybackDiagnostic(
        QStringLiteral("MEDIA_STATUS status=%1 position_ms=%2 %3")
            .arg(mediaStatusText(status))
            .arg(m_position)
            .arg(playbackDiagnosticTaskState()));

    if (m_isFrameSeekPending
        && m_isFrameSeekDecodePulse
        && (status == PlaybackTypes::StalledMedia
            || status == PlaybackTypes::BufferingMedia
            || status == PlaybackTypes::BufferedMedia)) {
        return;
    }

    switch (status) {
    case PlaybackTypes::NoMedia:
        m_isTimePreview = false;
        resetFrameSeekRequest();
        m_hasMedia = false;
        setStatusText(tr("未加载视频"));
        break;
    case PlaybackTypes::LoadingMedia:
        m_isTimePreview = false;
        resetFrameSeekRequest();
        m_hasMedia = false;
        setStatusText(tr("正在加载视频…"));
        break;
    case PlaybackTypes::LoadedMedia:
        m_hasMedia = true;
        setStatusText(tr("视频已加载"));
        restorePausedSourceFrame();
        break;
    case PlaybackTypes::StalledMedia:
        m_hasMedia = true;
        setStatusText(tr("播放暂时停滞"));
        break;
    case PlaybackTypes::BufferingMedia:
        m_hasMedia = true;
        setStatusText(tr("正在缓冲…"));
        break;
    case PlaybackTypes::BufferedMedia:
        m_hasMedia = true;
        setStatusText(tr("缓冲完成"));
        break;
    case PlaybackTypes::EndOfMedia:
        m_hasMedia = true;
        setStatusText(tr("播放结束"));
        if (!m_isFrameSeekPending) {
            updateCurrentFrame(std::numeric_limits<qint64>::max() / 1000);
        }
        break;
    case PlaybackTypes::InvalidMedia:
        m_hasMedia = false;
        m_isSeeking = false;
        m_isTimePreview = false;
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

void MainWindow::handleMediaError(PlaybackTypes::Error error, const QString &errorMessage)
{
    logPlaybackDiagnostic(
        QStringLiteral("MEDIA_ERROR code=%1 message=%2 %3")
            .arg(static_cast<int>(error))
            .arg(errorMessage)
            .arg(playbackDiagnosticTaskState()));
    m_hasMedia = false;
    m_isSeeking = false;
    m_isTimePreview = false;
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
    restorePausedSourceFrame();
    if (m_pendingPausedStep != FrameStepDirection::None) {
        QTimer::singleShot(0, this, &MainWindow::resumePendingFrameStep);
    }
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
#ifndef VIDEOMAGIC_USE_LIBMPV
    auto *videoWidget = qobject_cast<QVideoWidget *>(m_videoWidget);
    if (QVideoSink *videoSink = videoWidget ? videoWidget->videoSink() : nullptr) {
        const QVideoFrame currentFrame = videoSink->videoFrame();
        if (currentFrame.isValid()) {
            sinkStartTimeUs = currentFrame.startTime();
        }
    }
#endif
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
        || (!canUseFrameStepKeys()
            && !(m_playerController->supportsIndexedFrameLocation()
                && m_isFrameSeekPending))) {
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
    qCritical().noquote() << "TASK_ERROR task=" << taskName << "message=" << message;
}

void MainWindow::setupUi()
{
    setWindowTitle(QStringLiteral("VideoMagic · Aurora"));
    setWindowIcon(QIcon(QStringLiteral(":/icons/aurora.svg")));
    setMinimumSize(920, 600);
    resize(1320, 820);

    auto *centralWidget = new AuroraBackground(this);
    centralWidget->setObjectName(QStringLiteral("centralWidget"));
    auto *rootLayout = new QVBoxLayout(centralWidget);
    rootLayout->setContentsMargins(12, 12, 12, 12);
    rootLayout->setSpacing(12);

    m_contentSplitter = new QSplitter(Qt::Horizontal, centralWidget);
    m_contentSplitter->setObjectName(QStringLiteral("contentSplitter"));
    m_contentSplitter->setChildrenCollapsible(false);
    m_contentSplitter->addWidget(createVideoPanel(m_contentSplitter));
    m_toolsPanel = createSidePanel(m_contentSplitter);
    m_contentSplitter->addWidget(m_toolsPanel);
    m_contentSplitter->setStretchFactor(0, 3);
    m_contentSplitter->setStretchFactor(1, 1);
    m_contentSplitter->setSizes({950, 330});

    m_headerFrame = createHeader(centralWidget);
    rootLayout->addWidget(m_contentSplitter, 1);
    rootLayout->addWidget(m_headerFrame);

    setCentralWidget(centralWidget);
    QTimer::singleShot(0, this, [this] {
        if (!isVisible() || isMaximized() || isFullScreen() || !screen()) return;
        const QRect available = screen()->availableGeometry();
        const QSize decoration = frameGeometry().size() - size();
        resize(size().boundedTo(available.size() - decoration).expandedTo(minimumSize()));
        if (!available.contains(frameGeometry())) {
            move(available.center() - QPoint(frameGeometry().width() / 2, frameGeometry().height() / 2));
        }
    });
}

void MainWindow::setFocusPlayback(bool enabled)
{
    if (!enabled && isFullScreen()) {
        m_focusBeforeFullScreen = false;
        togglePlaybackFullScreen();
        return;
    }
    if (m_isFocusPlayback == enabled) return;
    clearFrameStepKeyState();
    if (enabled) m_toolSplitterSizes = m_contentSplitter->sizes();
    m_isFocusPlayback = enabled;
    m_headerFrame->setVisible(!enabled);
    m_toolsPanel->setVisible(!enabled);
    m_pathArea->setVisible(!enabled);
    m_frameIndexStatusLabel->setVisible(!enabled);
    const int inset = enabled ? 16 : 0;
    m_headerDock->setContentsMargins(inset, inset, inset, 0);
    m_transportDock->setContentsMargins(inset, 0, inset, inset);
    m_headerDock->setAlignment(m_playerHeader, enabled ? Qt::AlignRight : Qt::Alignment());
    m_playerControls->setMaximumWidth(enabled ? 1040 : QWIDGETSIZE_MAX);
    m_playerTitle->setVisible(!enabled);
    centralWidget()->layout()->setContentsMargins(enabled ? 0 : 12, enabled ? 0 : 12,
        enabled ? 0 : 12, enabled ? 0 : 12);
    m_videoPanel->layout()->setContentsMargins(enabled ? 0 : 14, enabled ? 0 : 14,
        enabled ? 0 : 14, enabled ? 0 : 14);
    m_videoPanel->setStyleSheet(enabled ? QStringLiteral("QFrame#playerPanel {border:0;border-radius:0;background:#000000;}") : QString());
    m_videoFrame->layout()->setContentsMargins(enabled ? 0 : 1, enabled ? 0 : 1,
        enabled ? 0 : 1, enabled ? 0 : 1);
    m_videoFrame->setStyleSheet(enabled ? QStringLiteral("QFrame#videoFrame {border:0;border-radius:0;background:#000000;}") : QString());
    m_playerGrid->removeWidget(m_videoFrame);
    m_playerGrid->addWidget(m_videoFrame, enabled ? 0 : 1, 0, enabled ? 3 : 1, 1);
    m_playerGrid->setRowStretch(1, 1);
    setPlayerControlsVisible(true);
    if (!enabled && !m_toolSplitterSizes.isEmpty()) m_contentSplitter->setSizes(m_toolSplitterSizes);
    const QSignalBlocker blocker(m_focusPlaybackButton);
    m_focusPlaybackButton->setChecked(enabled);
    m_focusPlaybackButton->setText(enabled ? tr("返回工具") : tr("专注播放"));
    m_focusPlaybackButton->setToolTip(enabled ? tr("返回工具界面") : tr("专注播放"));
    m_focusPlaybackButton->setIcon(displayModeIcon(this, enabled ? QStyle::SP_ArrowBack : QStyle::SP_TitleBarShadeButton));
}

void MainWindow::setPlayerControlsVisible(bool visible)
{
    if (!m_playerHeader || !m_playerControls) return;
    m_playerControlsVisible = !m_isFocusPlayback || visible;
    QWidget *focus = QApplication::focusWidget();
    if (!m_playerControlsVisible
        && (m_playerControls->isAncestorOf(focus) || m_playerHeader->isAncestorOf(focus))) setFocus();
    m_playerHideTimer->stop();
    m_playerHeader->setVisible(m_playerControlsVisible);
    m_playerControls->setVisible(m_playerControlsVisible);
    if (m_playerControlsVisible) {
        m_playerHeader->raise();
        m_playerControls->raise();
        m_videoWidget->unsetCursor();
        m_playerStage->unsetCursor();
    } else {
        m_videoWidget->setCursor(Qt::BlankCursor);
        m_playerStage->setCursor(Qt::BlankCursor);
    }
    if (m_isFocusPlayback) {
        m_playerCursorPosition = QCursor::pos();
        m_playerControlsIdleClock.start();
        m_playerHideTimer->start(kPlayerCursorSampleMs);
    }
    updatePlayerWaitNotice();
}

void MainWindow::updatePlayerWaitNotice()
{
    if (!m_playerWaitNotice) return;
    const bool locating = m_isFrameSeekPending;
    const bool indexing = m_isBuildingFrameIndex && !m_currentVideoPath.isEmpty();
    if (!m_isFocusPlayback || m_mediaStatus == PlaybackTypes::InvalidMedia || (!locating && !indexing)) {
        m_playerWaitClock.invalidate();
        m_playerWaitNotice->hide();
        return;
    }
    if (!m_playerWaitClock.isValid()) m_playerWaitClock.start();
    if (m_playerControlsVisible || m_playerWaitClock.elapsed() < kPlayerWaitNoticeDelayMs) {
        m_playerWaitNotice->hide();
        return;
    }

    QString text;
    if (locating) {
        text = m_activeSeekUiFrameNumber > 0 ? tr("正在定位第 %1 帧").arg(m_activeSeekUiFrameNumber)
                                            : tr("正在确认暂停画面");
        if (m_playerSourceIndexFrames > 0) {
            text += tr(" · 播放器已索引 %1 帧").arg(m_playerSourceIndexFrames);
        }
    } else {
        text = tr("正在建立时间索引");
        if (m_lastIndexProgress > 0) text += tr(" · 已解析 %1 帧").arg(m_lastIndexProgress);
    }
    constexpr int margin = 12;
    const int maximumWidth = qMax(0, m_playerStage->width() - 2 * margin);
    if (m_playerWaitNotice->text() != text || m_playerWaitNotice->maximumWidth() != maximumWidth) {
        m_playerWaitNotice->setText(text);
        m_playerWaitNotice->setMaximumWidth(maximumWidth);
        m_playerWaitNotice->adjustSize();
    }
    if (m_playerWaitNotice->isHidden()) {
#ifdef Q_OS_WIN
        const HWND window = reinterpret_cast<HWND>(m_playerWaitNotice->winId());
        const LONG_PTR style = GetWindowLongPtrW(window, GWL_EXSTYLE);
        constexpr LONG_PTR inputTransparent = WS_EX_LAYERED | WS_EX_TRANSPARENT;
        if ((style & inputTransparent) != inputTransparent) {
            SetLastError(ERROR_SUCCESS);
            if (!SetWindowLongPtrW(window, GWL_EXSTYLE, style | inputTransparent)
                && GetLastError() != ERROR_SUCCESS) return;
        }
        if (!SetLayeredWindowAttributes(window, 0, 255, LWA_ALPHA)) {
            SetWindowLongPtrW(window, GWL_EXSTYLE, style);
            return;
        }
#endif
        m_playerWaitNotice->show();
        m_playerWaitNotice->raise();
    }
}

void MainWindow::trackPlayerCursor(const QPoint &position)
{
    if (position == m_playerCursorPosition) return;
    m_playerCursorPosition = position;
    if (isActiveWindow() && !QApplication::activeModalWidget() && !QApplication::activePopupWidget()
        && m_playerStage->rect().contains(m_playerStage->mapFromGlobal(position))) {
        if (m_playerControlsVisible) m_playerControlsIdleClock.start();
        else wakePlayerControls();
    }
}

void MainWindow::wakePlayerControls()
{
    if (m_isFocusPlayback) setPlayerControlsVisible(true);
}

void MainWindow::togglePlaybackFullScreen()
{
    clearFrameStepKeyState();
    if (!isFullScreen()) {
        m_focusBeforeFullScreen = m_isFocusPlayback;
        m_beforeFullScreenState = windowState();
        m_beforeFullScreenGeometry = saveGeometry();
        setFocusPlayback(true);
        m_changingDisplayMode = true;
        showFullScreen();
        m_changingDisplayMode = false;
    } else {
        m_changingDisplayMode = true;
        if (m_beforeFullScreenState.testFlag(Qt::WindowMaximized)) showMaximized();
        else {
            showNormal();
            restoreGeometry(m_beforeFullScreenGeometry);
        }
        m_changingDisplayMode = false;
        setFocusPlayback(m_focusBeforeFullScreen);
    }
    const bool fullScreen = isFullScreen();
    m_playbackFullScreenButton->setText(fullScreen ? tr("退出全屏") : tr("全屏"));
    m_playbackFullScreenButton->setIcon(displayModeIcon(this,
        fullScreen ? QStyle::SP_TitleBarNormalButton : QStyle::SP_TitleBarMaxButton));
    m_playbackFullScreenButton->setToolTip(fullScreen ? tr("退出全屏（F11 或 Esc）") : tr("进入全屏（F11）"));
    m_playbackFullScreenButton->setAccessibleName(m_playbackFullScreenButton->text());
    wakePlayerControls();
}

QFrame *MainWindow::createHeader(QWidget *parentWidget)
{
    auto *headerFrame = new QFrame(parentWidget);
    headerFrame->setObjectName(QStringLiteral("headerFrame"));
    auto *headerLayout = new QHBoxLayout(headerFrame);
    headerLayout->setContentsMargins(8, 1, 8, 1);
    headerLayout->setSpacing(18);
    auto *shortcuts = new QLabel(tr("D / F  逐帧     空格  播放 / 暂停     F11  全屏"), headerFrame);
    shortcuts->setProperty("role", QStringLiteral("muted"));
    headerLayout->addWidget(shortcuts);
    m_frameIndexStatusLabel->setAlignment(Qt::AlignVCenter | Qt::AlignRight);
    headerLayout->addWidget(m_frameIndexStatusLabel, 1);
    return headerFrame;
}

QFrame *MainWindow::createVideoPanel(QWidget *parentWidget)
{
    auto *videoPanel = new QFrame(parentWidget);
    m_videoPanel = videoPanel;
    videoPanel->setObjectName(QStringLiteral("playerPanel"));
    videoPanel->setProperty("panel", true);
    videoPanel->setMinimumWidth(540);
    auto *panelLayout = new QVBoxLayout(videoPanel);
    panelLayout->setContentsMargins(14, 14, 14, 14);
    panelLayout->setSpacing(10);

    m_playerStage = new QWidget(videoPanel);
    m_playerStage->setObjectName(QStringLiteral("playerStage"));
    m_playerGrid = new QGridLayout(m_playerStage);
    m_playerGrid->setContentsMargins(0, 0, 0, 0);
    m_playerGrid->setSpacing(0);
    panelLayout->addWidget(m_playerStage, 1);
    m_playerHeader = new AuroraPanel(m_playerStage);
    m_playerHeader->setObjectName(QStringLiteral("playerHeader"));
    m_playerHeader->setAttribute(Qt::WA_NativeWindow);
    auto *titleLabel = new QLabel(QStringLiteral("VideoMagic"), m_playerHeader);
    m_playerTitle = titleLabel;
    titleLabel->setProperty("role", QStringLiteral("sectionTitle"));
    auto *titleLayout = new QHBoxLayout(m_playerHeader);
    titleLayout->setContentsMargins(10, 6, 10, 6);
    titleLayout->addWidget(titleLabel);
    titleLabel->setObjectName(QStringLiteral("titleLabel"));
    m_playerOpenButton = new QPushButton(m_playerHeader);
    m_playerOpenButton->setObjectName(QStringLiteral("playerOpenButton"));
    m_playerOpenButton->setFixedWidth(48);
    m_playerOpenButton->setIcon(loadIcon(QStringLiteral(":/icons/browse.svg")));
    m_playerOpenButton->setToolTip(tr("选择视频（Ctrl+O）"));
    m_playerOpenButton->setAccessibleName(tr("选择视频"));
    titleLayout->addWidget(m_playerOpenButton);
    m_focusPlaybackButton = new QPushButton(tr("专注播放"), videoPanel);
    m_focusPlaybackButton->setObjectName(QStringLiteral("focusPlaybackButton"));
    m_focusPlaybackButton->setCheckable(true);
    m_focusPlaybackButton->setMinimumWidth(112);
    m_focusPlaybackButton->setIcon(displayModeIcon(this, QStyle::SP_TitleBarShadeButton));
    m_focusPlaybackButton->setToolTip(tr("专注播放"));
    m_playbackFullScreenButton = new QPushButton(tr("全屏"), m_playerHeader);
    m_playbackFullScreenButton->setObjectName(QStringLiteral("playbackFullScreenButton"));
    m_playbackFullScreenButton->setFixedWidth(112);
    m_playbackFullScreenButton->setIcon(displayModeIcon(this, QStyle::SP_TitleBarMaxButton));
    m_playbackFullScreenButton->setToolTip(tr("进入全屏（F11）"));
    m_playbackFullScreenButton->setAccessibleName(m_playbackFullScreenButton->text());
    titleLayout->addWidget(m_focusPlaybackButton);
    titleLayout->addWidget(m_playbackFullScreenButton);
    connect(m_focusPlaybackButton, &QPushButton::toggled, this, &MainWindow::setFocusPlayback);
    connect(m_playbackFullScreenButton, &QPushButton::clicked, this, &MainWindow::togglePlaybackFullScreen);
    m_headerDock = new QHBoxLayout;
    m_headerDock->setContentsMargins(0, 0, 0, 0);
    m_headerDock->addWidget(m_playerHeader);
    m_playerGrid->addLayout(m_headerDock, 0, 0, Qt::AlignTop);
    m_playerControls = new AuroraPanel(m_playerStage);
    m_playerControls->setObjectName(QStringLiteral("playerControls"));
    m_playerControls->setAttribute(Qt::WA_NativeWindow);
    auto *controlsLayout = new QVBoxLayout(m_playerControls);
    controlsLayout->setContentsMargins(10, 6, 10, 8);
    controlsLayout->setSpacing(6);
    setupVideoArea(m_playerControls, controlsLayout);
    setupControlArea(m_playerControls, controlsLayout);
    setupFrameControlArea(m_playerControls, controlsLayout);
    setupPathArea(m_playerControls, controlsLayout);
    titleLayout->insertWidget(1, m_pathArea, 1);
    m_transportDock = new QHBoxLayout;
    m_transportDock->setContentsMargins(0, 0, 0, 0);
    m_transportDock->addStretch();
    m_transportDock->addWidget(m_playerControls, 1);
    m_transportDock->addStretch();
    m_playerGrid->addLayout(m_transportDock, 2, 0, Qt::AlignBottom);
    m_playerGrid->setRowStretch(1, 1);
    m_playerWaitNotice = new QLabel(m_playerStage);
    m_playerWaitNotice->setObjectName(QStringLiteral("playerWaitNotice"));
    m_playerWaitNotice->setWindowFlag(Qt::WindowTransparentForInput);
    m_playerWaitNotice->setAttribute(Qt::WA_NativeWindow);
    m_playerWaitNotice->setAttribute(Qt::WA_TransparentForMouseEvents);
    m_playerWaitNotice->setTextFormat(Qt::PlainText);
    m_playerWaitNotice->setWordWrap(true);
    m_playerWaitNotice->move(12, 12);
    m_playerWaitNotice->hide();
    m_playerHideTimer = new QTimer(this);
    connect(m_playerHideTimer, &QTimer::timeout, this, [this] {
        if (!m_isFocusPlayback) return;
#ifdef VIDEOMAGIC_PLAYBACK_DIAGNOSTICS
        if (!m_isolatingVisualInput)
#endif
            trackPlayerCursor(QCursor::pos());
    updatePlayerWaitNotice();
        if (!m_playerControlsVisible) return;
        QWidget *focus = QApplication::focusWidget();
        if (!m_hasMedia || m_isChoosingVideo || QApplication::activeModalWidget() || QApplication::activePopupWidget()
            || m_progressSlider->isSliderDown() || m_volumeSlider->isSliderDown()
            || qobject_cast<QLineEdit *>(focus) || qobject_cast<QAbstractSpinBox *>(focus)) {
            m_playerControlsIdleClock.start();
            return;
        }
        if (m_playerControlsIdleClock.elapsed() >= kPlayerControlsIdleMs) setPlayerControlsVisible(false);
    });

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
    sideLayout->setContentsMargins(6, 6, 6, 6);
    sideLayout->setVerticalSizeConstraint(QLayout::SetMinimumSize);
    sideLayout->setSpacing(2);
    const auto addSection = [&](QFrame *card, const QString &name, const QString &title,
                                const QString &icon, bool expanded) {
        auto *header = new AuroraSection(loadIcon(icon), title, card, expanded);
        header->setObjectName(name);
        connect(header, &QPushButton::clicked, scrollArea, [header, scrollArea](bool open) {
            if (!open) return;
            QTimer::singleShot(0, header, [header, scrollArea] {
                if (header->isChecked() && header->isVisible() && !QApplication::activePopupWidget())
                    scrollArea->verticalScrollBar()->setValue(header->y() - 6);
            });
        });
        sideLayout->addWidget(header);
        sideLayout->addWidget(card);
        return header;
    };
    addSection(createInfoCard(sideContent), QStringLiteral("infoSection"), tr("视频信息"),
               QStringLiteral(":/icons/info.svg"), true);
    m_transcodeSection = addSection(createTranscodeCard(sideContent), QStringLiteral("transcodeSection"),
        tr("视频转码"), QStringLiteral(":/icons/convert.svg"), false);
    m_exportSection = addSection(createExportCard(sideContent), QStringLiteral("exportSection"),
        tr("帧导出"), QStringLiteral(":/icons/export.svg"), false);
    m_sequenceSection = addSection(createFrameSequenceVideoCard(sideContent), QStringLiteral("sequenceSection"),
        tr("图片序列合成视频"), QStringLiteral(":/icons/convert.svg"), false);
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
    const auto metric = [card, infoLayout](int row, int column, const QString &title) {
        auto *label = new QLabel(title, card);
        label->setProperty("role", QStringLiteral("muted"));
        auto *value = new QLabel(QStringLiteral("—"), card);
        value->setProperty("role", QStringLiteral("metric"));
        value->setTextFormat(Qt::PlainText);
        value->setWordWrap(true);
        value->setTextInteractionFlags(Qt::TextSelectableByMouse);
        infoLayout->addWidget(label, row * 2, column);
        infoLayout->addWidget(value, row * 2 + 1, column, Qt::AlignTop);
        return value;
    };
    infoLayout->setColumnStretch(0, 1);
    infoLayout->setColumnStretch(1, 1);
    infoLayout->setHorizontalSpacing(12);
    infoLayout->setVerticalSpacing(5);
    m_resolutionLabel = metric(0, 0, tr("分辨率"));
    m_averageFpsLabel = metric(0, 1, tr("平均 FPS"));
    m_videoCodecLabel = metric(1, 0, tr("视频编码"));
    m_frameCountLabel = metric(1, 1, tr("总帧数"));
    cardLayout->addLayout(infoLayout);

    auto *details = new QWidget(card);
    auto *fields = new QGridLayout(details);
    fields->setContentsMargins(0, 0, 0, 0);
    fields->setColumnStretch(1, 1);
    m_containerFormatLabel = addInfoRow(fields, 0, tr("文件格式"), details);
    m_audioCodecLabel = addInfoRow(fields, 1, tr("音频编码"), details);
    m_referenceFpsLabel = addInfoRow(fields, 2, tr("参考帧率"), details);
    m_mediaDurationLabel = addInfoRow(fields, 3, tr("时长"), details);
    m_overallBitRateLabel = addInfoRow(fields, 4, tr("总体码率"), details);
    m_videoBitRateLabel = addInfoRow(fields, 5, tr("视频码率"), details);
    m_audioBitRateLabel = addInfoRow(fields, 6, tr("音频码率"), details);
    auto *toggle = new AuroraSection(QIcon(), tr("更多参数"), details, false);
    toggle->setObjectName(QStringLiteral("mediaDetails"));
    cardLayout->addWidget(toggle);
    cardLayout->addWidget(details);
    m_mediaInfoStatusLabel = new QLabel(tr("尚未读取媒体信息"), card);
    m_mediaInfoStatusLabel->setProperty("role", QStringLiteral("muted"));
    m_mediaInfoStatusLabel->setWordWrap(true);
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
    formLayout->setRowWrapPolicy(QFormLayout::WrapLongRows);
    formLayout->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    cardLayout->setSpacing(7);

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
    m_exportAllButton->setObjectName(QStringLiteral("exportAllButton"));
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
    auto *videoFrame = new QFrame(m_playerStage);
    m_videoFrame = videoFrame;
    videoFrame->setObjectName(QStringLiteral("videoFrame"));
    auto *videoLayout = new QVBoxLayout(videoFrame);
    videoLayout->setContentsMargins(1, 1, 1, 1);

    m_videoWidget = m_playerController->createVideoOutput(videoFrame);
    m_videoWidget->setObjectName(QStringLiteral("videoWidget"));
    m_videoWidget->setMinimumSize(480, 135);
    m_videoWidget->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    videoLayout->addWidget(m_videoWidget);

    m_progressSlider = new AuroraTimeline(parentWidget);
    m_progressSlider->setToolTip(tr("播放进度"));
    m_progressSlider->setObjectName(QStringLiteral("progressSlider"));
    m_progressSlider->setRange(0, kProgressMaximum);

    m_timeLabel = new QLabel(QStringLiteral("00:00 / 00:00"), parentWidget);
    m_timeLabel->setObjectName(QStringLiteral("timeLabel"));
    m_framePositionLabel = new QLabel(QStringLiteral("— / —"), parentWidget);
    m_framePositionLabel->setObjectName(QStringLiteral("framePositionLabel"));

    auto *playbackInfoLayout = new QHBoxLayout;
    m_framePositionLabel->setToolTip(tr("当前帧 / 总帧数"));
    playbackInfoLayout->addWidget(m_progressSlider, 1);
    playbackInfoLayout->addWidget(m_timeLabel);

    m_playerGrid->addWidget(videoFrame, 1, 0);
    mainLayout->addLayout(playbackInfoLayout);
}

void MainWindow::setupControlArea(QWidget *parentWidget, QVBoxLayout *mainLayout)
{
    m_playButton = new CrystalButton(CrystalButton::Action::Play, tr("播放"), parentWidget);
    m_pauseButton = new CrystalButton(CrystalButton::Action::Pause, tr("暂停"), parentWidget);
    m_previousFrameButton = new CrystalButton(CrystalButton::Action::Previous, tr("上一帧"), parentWidget);
    m_nextFrameButton = new CrystalButton(CrystalButton::Action::Next, tr("下一帧"), parentWidget);
    m_playButton->setObjectName(QStringLiteral("playButton"));
    m_playButton->setToolTip(tr("播放（空格）"));
    m_playButton->setProperty("primary", true);
    m_pauseButton->setObjectName(QStringLiteral("pauseButton"));
    m_pauseButton->setToolTip(tr("暂停（空格）"));
    m_stopButton = new QPushButton(tr("停止"), parentWidget);
    m_stopButton->setObjectName(QStringLiteral("stopButton"));
    m_stopButton->setToolTip(tr("停止播放"));
    m_muteButton = new QPushButton(tr("静音"), parentWidget);
    m_muteButton->setObjectName(QStringLiteral("muteButton"));
    m_muteButton->setToolTip(m_muteButton->text());
    m_muteButton->setCheckable(true);

    m_volumeSlider = new QSlider(Qt::Horizontal, parentWidget);
    m_volumeSlider->setObjectName(QStringLiteral("volumeSlider"));
    m_volumeSlider->setToolTip(tr("调节音量"));
    m_volumeSlider->setRange(0, 100);
    m_volumeSlider->setValue(kDefaultVolume);
    m_volumeSlider->setMaximumWidth(180);

    auto *controlLayout = new QGridLayout;
    auto *volume = new QHBoxLayout;
    auto *percent = new QLabel(parentWidget);
    percent->setObjectName(QStringLiteral("volumePercent"));
    percent->setText(QString::number(m_volumeSlider->value()) + '%');
    percent->setFixedWidth(percent->fontMetrics().horizontalAdvance(QStringLiteral("100%")) + 8);
    connect(m_volumeSlider, &QSlider::valueChanged, percent, [percent](int value) {
        percent->setText(QString::number(value) + '%');
    });
    m_muteButton->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    volume->addWidget(m_muteButton);
    volume->addWidget(m_volumeSlider, 1);
    volume->addWidget(percent);
    volume->addStretch(0);
    auto *transport = new QHBoxLayout;
    transport->setSpacing(12);
    transport->addWidget(m_previousFrameButton);
    transport->addWidget(m_playButton);
    transport->addWidget(m_pauseButton);
    transport->addWidget(m_nextFrameButton);
    controlLayout->addLayout(volume, 0, 0);
    controlLayout->addLayout(transport, 0, 1);
    controlLayout->addWidget(m_stopButton, 0, 2, Qt::AlignRight);
    controlLayout->setColumnStretch(0, 1);
    controlLayout->setColumnStretch(2, 1);

    mainLayout->addLayout(controlLayout);
}

void MainWindow::setupFrameControlArea(QWidget *parentWidget,
                                       QVBoxLayout *mainLayout)
{
    auto *frameControlLayout = new QHBoxLayout;

    m_previousFrameButton->setObjectName(QStringLiteral("previousFrameButton"));
    m_previousFrameButton->setToolTip(tr("上一帧（快捷键 D）"));
    m_nextFrameButton->setObjectName(QStringLiteral("nextFrameButton"));
    m_nextFrameButton->setToolTip(tr("下一帧（快捷键 F）"));
    auto *frameNumberLabel = new QLabel(tr("帧号"), parentWidget);
    frameNumberLabel->setProperty("role", QStringLiteral("fieldLabel"));
    m_frameNumberEdit = new QLineEdit(parentWidget);
    m_frameNumberEdit->setObjectName(QStringLiteral("frameNumberEdit"));
    m_frameNumberEdit->setToolTip(tr("输入要定位的帧号"));
    m_frameNumberEdit->setPlaceholderText(QStringLiteral("—"));
    m_frameNumberEdit->setAlignment(Qt::AlignCenter);
    m_frameNumberEdit->setMinimumWidth(100);
    m_frameNumberValidator = new QIntValidator(1, 1, m_frameNumberEdit);
    m_frameNumberEdit->setValidator(m_frameNumberValidator);
    m_seekFrameButton = new QPushButton(tr("跳转"), parentWidget);
    m_seekFrameButton->setObjectName(QStringLiteral("seekFrameButton"));
    m_seekFrameButton->setToolTip(tr("跳转到输入的帧号"));
    m_seekFrameButton->setProperty("primary", true);

    // Keep the jump and annotation controls anchored when the frame gains a digit.
    frameControlLayout->addWidget(m_framePositionLabel, 1, Qt::AlignLeft);
    m_frameNumberEdit->setMaximumWidth(115);
    frameControlLayout->addWidget(frameNumberLabel);
    frameControlLayout->addWidget(m_frameNumberEdit);
    frameControlLayout->addWidget(m_seekFrameButton);
#ifdef VIDEOMAGIC_LIBMPV_INDEXED
    m_pixelPointButton = new QPushButton(tr("像素标点"), parentWidget);
    m_pixelPointButton->setObjectName(QStringLiteral("pixelPointButton"));
    m_pixelPointButton->setToolTip(tr("在已确认的暂停帧上标点"));
    connect(m_pixelPointButton, &QPushButton::clicked, this, &MainWindow::openPixelPointTool);
    frameControlLayout->addWidget(m_pixelPointButton);
#endif
    frameControlLayout->addStretch(1);
    m_playerPngButton = new QPushButton(parentWidget);
    m_playerPngButton->setObjectName(QStringLiteral("playerPngButton"));
    m_playerPngButton->setIcon(loadIcon(QStringLiteral(":/icons/export.svg")));
    m_playerPngButton->setToolTip(tr("保存当前帧PNG"));
    m_playerPngButton->setAccessibleName(tr("保存当前帧PNG"));
    m_playerPngButton->setText(tr("保存 PNG"));
    m_playerPngButton->setFixedWidth(106);
    connect(m_playerPngButton, &QPushButton::clicked, this, &MainWindow::exportCurrentFrame);
    frameControlLayout->addWidget(m_playerPngButton);

    mainLayout->addLayout(frameControlLayout);
}

void MainWindow::setupPathArea(QWidget *parentWidget, QVBoxLayout *mainLayout)
{
    m_pathArea = new QWidget(parentWidget);
    auto *pathLayout = new QHBoxLayout(m_pathArea);
    pathLayout->setContentsMargins(0, 0, 0, 0);

    m_pathEdit = new AuroraPathEdit(m_pathArea);
    m_pathEdit->setObjectName(QStringLiteral("pathEdit"));
    m_pathEdit->setReadOnly(true);
    m_pathEdit->setPlaceholderText(tr("点击打开或拖入一个视频文件"));
    m_pathEdit->setToolTip(tr("可将一个本地视频拖到窗口中打开，支持 %1 等格式。")
        .arg(kVideoExtensions.join(QStringLiteral("、")).toUpper()));
    m_pathEdit->setAccessibleName(tr("视频路径"));
    m_pathEdit->setPlaceholderText(tr("拖入视频或按 Ctrl+O 打开"));
    m_pathEdit->setMinimumWidth(32);
    connect(m_pathEdit, &QLineEdit::textChanged, m_pathEdit, &QLineEdit::setToolTip);
    pathLayout->addWidget(m_pathEdit);

    m_statusLabel = new QLabel(tr("未加载视频"), parentWidget);
    m_statusLabel->setObjectName(QStringLiteral("statusLabel"));
    m_frameIndexStatusLabel = new QLabel(tr("尚未建立帧索引"), parentWidget);
    m_frameIndexStatusLabel->setProperty("role", QStringLiteral("muted"));
    m_frameIndexStatusLabel->setWordWrap(true);

    m_statusLabel->setWordWrap(true);
    mainLayout->addWidget(m_statusLabel);
}

void MainWindow::setupIcons()
{
    const QSize iconSize(18, 18);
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
    m_playerOpenButton->setIconSize(iconSize);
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
    QFile styleFile(QStringLiteral(":/styles/aurora_glass.qss"));
    if (!styleFile.open(QIODevice::ReadOnly | QIODevice::Text)) {
        qWarning().noquote()
            << tr("无法加载样式 %1：%2").arg(styleFile.fileName(), styleFile.errorString());
        return false;
    }

    const QByteArray styleData = styleFile.readAll();
    if (styleData.isEmpty()) {
        qWarning().noquote() << tr("样式资源内容为空：%1").arg(styleFile.fileName());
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
        return icon;
    }
    QPixmap pixels = icon.pixmap(QSize(24, 24), 2.0);
    QPainter painter(&pixels);
    painter.setCompositionMode(QPainter::CompositionMode_SourceIn);
    painter.fillRect(pixels.rect(), QColor(QStringLiteral("#85efff")));
    painter.end();
    return QIcon(pixels);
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
    setupBasicPlaybackVerification();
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

void MainWindow::setupBasicPlaybackVerification()
{
#if defined(VIDEOMAGIC_PLAYBACK_DIAGNOSTICS) && defined(VIDEOMAGIC_USE_LIBMPV)
    const QStringList arguments = QCoreApplication::arguments();
    const int argumentIndex = arguments.indexOf(
        QStringLiteral("--verify-basic-playback-controls"));
    if (argumentIndex < 0) {
        return;
    }
    if (argumentIndex + 2 >= arguments.size()) {
        QTimer::singleShot(0, this, []() { QCoreApplication::exit(2); });
        return;
    }
    struct VerificationState {
        int phase = 0;
        QElapsedTimer clock;
        QJsonArray observations;
    };
    const auto state = std::make_shared<VerificationState>();
    state->clock.start();
    const QString source = arguments.at(argumentIndex + 1);
    const QString reportPath = arguments.at(argumentIndex + 2);
    auto *timer = new QTimer(this);
    timer->setInterval(20);
    const auto finish = [this, timer, state, reportPath](const QString &error) {
        timer->stop();
        QSaveFile report(reportPath);
        const QByteArray bytes = QJsonDocument(QJsonObject{
            {QStringLiteral("complete"), error.isEmpty()},
            {QStringLiteral("error"), error},
            {QStringLiteral("backend"), QStringLiteral("libmpv")},
            {QStringLiteral("phase"), state->phase},
            {QStringLiteral("observations"), state->observations},
            {QStringLiteral("position_ms"), m_position},
            {QStringLiteral("next_enabled"), m_nextFrameButton->isEnabled()},
            {QStringLiteral("step_allowed"), canUseFrameStepKeys()},
            {QStringLiteral("status_text"), m_statusLabel->text()},
            {QStringLiteral("precise_frame_access"), m_playerController->supportsPreciseFrameAccess()},
            {QStringLiteral("export_current_enabled"), m_exportFrameButton->isEnabled()}}).toJson();
        const bool written = report.open(QIODevice::WriteOnly)
            && report.write(bytes) == bytes.size() && report.commit();
        m_playerController->pause();
        QCoreApplication::exit(error.isEmpty() && written ? 0 : 2);
    };
    connect(timer, &QTimer::timeout, this, [this, state, finish]() {
        if (state->clock.elapsed() > 30000) {
            finish(QStringLiteral("main window playback controls timeout"));
            return;
        }
        if (m_playerController->supportsPreciseFrameAccess()
            || m_frameNumberEdit->isEnabled() || m_seekFrameButton->isEnabled()
            || m_exportFrameButton->isEnabled()) {
            finish(QStringLiteral("basic playback enabled a precise-frame control"));
            return;
        }
        const auto observe = [this, state](const QString &action) {
            state->observations.append(QJsonObject{
                {QStringLiteral("action"), action},
                {QStringLiteral("position_ms"), m_position},
                {QStringLiteral("state"), playbackStateText(m_playbackState)}});
        };
        if (state->phase == 0 && m_hasMedia && m_playButton->isEnabled()
            && m_nextFrameButton->isEnabled()) {
            m_playButton->click();
            state->phase = 1;
        } else if (state->phase == 1 && m_playbackState == PlaybackTypes::PlayingState
                   && m_position >= 200) {
            observe(QStringLiteral("play"));
            pauseVideo();
            state->phase = 2;
        } else if (state->phase == 2 && m_playbackState == PlaybackTypes::PausedState) {
            observe(QStringLiteral("pause"));
            m_playerController->setPosition(2000);
            state->phase = 3;
        } else if (state->phase == 3 && std::abs(m_position - 2000) <= 1) {
            observe(QStringLiteral("seek"));
            m_nextFrameButton->click();
            state->phase = 4;
        } else if (state->phase == 4 && std::abs(m_position - 2040) <= 1
                   && m_playbackState == PlaybackTypes::PausedState) {
            observe(QStringLiteral("button-next"));
            activateWindow();
            setFocus();
            QKeyEvent press(QEvent::KeyPress, Qt::Key_D, Qt::NoModifier);
            QKeyEvent release(QEvent::KeyRelease, Qt::Key_D, Qt::NoModifier);
            QApplication::sendEvent(this, &press);
            QApplication::sendEvent(this, &release);
            state->phase = 5;
        } else if (state->phase == 5 && std::abs(m_position - 2000) <= 1
                   && m_playbackState == PlaybackTypes::PausedState) {
            observe(QStringLiteral("key-back"));
            finish(QString());
        }
    });
    QTimer::singleShot(0, this, [this, source, timer, finish]() {
        m_playerController->setMuted(true);
        if (!loadVideoFile(source)) {
            finish(QStringLiteral("cannot load verification source"));
            return;
        }
        timer->start();
    });
#endif
}

void MainWindow::setupIndexedLocationVerification()
{
#if defined(VIDEOMAGIC_PLAYBACK_DIAGNOSTICS) && defined(VIDEOMAGIC_LIBMPV_INDEXED)
    const QStringList arguments = QCoreApplication::arguments();
    const int argumentIndex = arguments.indexOf(QStringLiteral("--verify-indexed-location"));
    if (argumentIndex < 0) {
        return;
    }
    if (argumentIndex + 2 >= arguments.size()) {
        QTimer::singleShot(0, this, []() { QCoreApplication::exit(2); });
        return;
    }
    QFile planFile(arguments.at(argumentIndex + 1));
    if (!planFile.open(QIODevice::ReadOnly)) {
        QTimer::singleShot(0, this, []() { QCoreApplication::exit(2); });
        return;
    }
    const QJsonObject plan = QJsonDocument::fromJson(planFile.readAll()).object();
    const bool dialogMode = arguments.contains(QStringLiteral("--verify-png-dialog"));
    const bool stepMode = arguments.contains(QStringLiteral("--verify-indexed-step"));
    m_isolatingVisualInput = stepMode && plan.value(QStringLiteral("capture_desktop")).toBool(true)
        && plan.value(QStringLiteral("visual_topmost")).toBool();
    const QString reportPath = arguments.at(argumentIndex + 2);
    struct VerificationState {
        int phase = 0;
        int invalidSamples = 0;
        qint64 originalFile = -1;
        QElapsedTimer clock;
        QJsonArray identities;
        QJsonArray pngChecks;
        QJsonArray dialogChecks;
        QJsonArray stepChecks;
        int stepIndex = 0;
        qint64 stepTarget = -1;
        QJsonObject stepBefore;
        QElapsedTimer holdClock;
        QElapsedTimer holdQuietClock;
        QJsonArray holdIdentities;
        int holdKey = 0;
        FrameIndex deferredTimeIndex;
        QSize redrawSize;
        bool redrawRestored = false;
        WId displayVideoWindow = 0;
        QSize displayVideoSize;
        QRect displayVideoRect;
        bool displayWasFocused = false;
        bool displayPlaying = false;
        bool displayExpectedFocus = false;
        bool displayExpectedFullScreen = false;
        bool displayExpectedControls = true;
        qint64 displayPosition = 0;
        qint64 savedIndexProgress = 0;
        QString expectedWaitText;
        qint64 previewTargetMs = 0;
        qint64 previewPrefixFrames = 0;
    };
    const auto state = std::make_shared<VerificationState>();
    state->clock.start();
    auto *timer = new QTimer(this);
    timer->setInterval(20);
    const auto finish = [this, timer, state, reportPath](const QString &error) {
        timer->stop();
        QSaveFile report(reportPath);
        const QByteArray bytes = QJsonDocument(QJsonObject{
            {QStringLiteral("complete"), error.isEmpty()}, {QStringLiteral("error"), error},
            {QStringLiteral("phase"), state->phase},
            {QStringLiteral("identities"), state->identities},
            {QStringLiteral("png_checks"), state->pngChecks},
            {QStringLiteral("dialog_checks"), state->dialogChecks},
            {QStringLiteral("step_checks"), state->stepChecks},
            {QStringLiteral("step_index"), state->stepIndex},
            {QStringLiteral("hold_state"), QJsonObject{
                {QStringLiteral("d_pressed"), m_isDKeyPressed},
                {QStringLiteral("f_pressed"), m_isFKeyPressed},
                {QStringLiteral("continuous"), m_isFrameStepContinuous},
                {QStringLiteral("timer_active"), m_frameStepHoldTimer->isActive()},
                {QStringLiteral("seek_pending"), m_isFrameSeekPending},
                {QStringLiteral("seeking"), m_isSeeking},
                {QStringLiteral("allowed"), canUseFrameStepKeys()},
                {QStringLiteral("confirmations"), state->holdIdentities}}},
            {QStringLiteral("cancel_invalid_samples"), state->invalidSamples},
            {QStringLiteral("ui_frame"), m_currentUiFrameNumber},
            {QStringLiteral("identity"), m_playerController->confirmedSourceFrame()},
            {QStringLiteral("status_text"), m_statusLabel->text()},
            {QStringLiteral("precise_frame_access"), m_playerController->supportsPreciseFrameAccess()},
            {QStringLiteral("export_current_enabled"), m_exportFrameButton->isEnabled()}}).toJson();
        const bool written = report.open(QIODevice::WriteOnly)
            && report.write(bytes) == bytes.size() && report.commit();
        QCoreApplication::exit(error.isEmpty() && written ? 0 : 2);
    };
    disconnect(m_playerController, &VideoPlayerController::errorOccurred,
               this, &MainWindow::handleMediaError);
    connect(m_playerController, &VideoPlayerController::errorOccurred,
            this, [finish](PlaybackTypes::Error, const QString &message) {
        finish(QStringLiteral("indexed wiring playback error: ") + message);
    });
    connect(m_playerController, &VideoPlayerController::sourceFrameLocationFailed,
            this, [finish](const QString &message) {
        finish(QStringLiteral("indexed wiring location error: ") + message);
    });
    connect(m_playerController, &VideoPlayerController::sourceFrameIdentityChanged,
            this, [this, state, finish](const QJsonObject &identity) {
        if ((state->phase == 54 || state->phase == 55) && identity.value(QStringLiteral("valid")).toBool()) {
            state->holdIdentities.append(identity);
            return;
        }
        if ((state->phase == 50 || state->phase == 51) && identity.value(QStringLiteral("valid")).toBool()) {
            if (!m_playerController->sourceFrameMatches(identity)) {
                finish(QStringLiteral("auto-pause identity was not actually submitted"));
                return;
            }
            if (!state->holdIdentities.isEmpty()) {
                const QJsonObject previous = state->holdIdentities.last().toObject();
                if (identity.value(QStringLiteral("file-id")) != previous.value(QStringLiteral("file-id"))
                    || identity.value(QStringLiteral("request-id")) == previous.value(QStringLiteral("request-id"))
                    || identity.value(QStringLiteral("source-ordinal")).toInteger(-1)
                    != previous.value(QStringLiteral("source-ordinal")).toInteger(-1)
                        + (state->holdKey == Qt::Key_D ? -1 : 1)) {
                    finish(QStringLiteral("auto-pause step was not adjacent to paused frame"));
                    return;
                }
            }
            state->holdIdentities.append(identity);
            return;
        }
        if ((state->phase != 45 && state->phase != 46)
            || !identity.value(QStringLiteral("valid")).toBool()) return;
        const int direction = state->holdKey == Qt::Key_D ? -1 : 1;
        const QJsonObject previous = state->holdIdentities.isEmpty()
            ? state->stepBefore : state->holdIdentities.last().toObject();
        if (!m_playerController->sourceFrameMatches(identity)
            || identity.value(QStringLiteral("file-id")) != previous.value(QStringLiteral("file-id"))
            || identity.value(QStringLiteral("request-id")) == previous.value(QStringLiteral("request-id"))
            || identity.value(QStringLiteral("source-ordinal")).toInteger(-1)
                != previous.value(QStringLiteral("source-ordinal")).toInteger(-1) + direction
            || (!state->holdIdentities.isEmpty()
                && state->holdClock.elapsed() < kFrameStepHoldThresholdMs)) {
            finish(QStringLiteral("held key skipped a source frame or repeated before threshold"));
            return;
        }
        state->holdIdentities.append(identity);
    });
    connect(m_playerController, &VideoPlayerController::sourceFrameImageFinished,
            this, [this, state, plan, finish](quint64, const QImage &image,
                                            const QJsonObject &, const QJsonObject &, int error) {
        if (state->phase != 7 && state->phase != 10 && state->phase != 13) return;
        if (error < 0 || image.isNull() || !m_pngEncoding) {
            finish(QStringLiteral("cannot exercise PNG pre-commit invalidation"));
            return;
        }
        if (state->phase == 7) {
            if (!m_cancelExportButton->isEnabled()) {
                finish(QStringLiteral("PNG cancel control is disabled"));
                return;
            }
            m_cancelExportButton->click();
            state->phase = 8;
        } else if (state->phase == 10) {
            playVideo();
            state->phase = 11;
        } else {
            if (!loadVideoFile(plan.value(QStringLiteral("replacement")).toString())) {
                finish(QStringLiteral("cannot replace media during PNG encoding"));
                return;
            }
            state->phase = 14;
        }
    });
    auto *backend = m_playerController->findChild<MpvPlaybackBackend *>();
    connect(timer, &QTimer::timeout, this, [this, state, plan, finish, reportPath, dialogMode, stepMode, backend]() {
        if (state->clock.elapsed() > 60000) {
            finish(QStringLiteral("indexed wiring timeout"));
            return;
        }
        const QJsonObject identity = m_playerController->confirmedSourceFrame();
        if (m_playerController->supportsPreciseFrameAccess()
            || (m_exportFrameButton->isEnabled() && !canRequestPreviewPng()
                && !m_playerController->sourceFrameMatches(identity))) {
            finish(QStringLiteral("PNG export enabled without confirmed identity"));
            return;
        }
        const QDir pngDirectory(plan.value(QStringLiteral("png_directory")).toString());
        const bool pngMode = !plan.value(QStringLiteral("png_directory")).toString().isEmpty();
        const bool exportIdle = !m_isExporting && !m_pngEncoding
            && !m_playerController->isSourceFrameImagePending();
        const auto validatePng = [this, state, pngDirectory](const QString &name) {
            const QString path = pngDirectory.filePath(name);
            const QImage png(path);
            const QJsonObject recorded = QJsonDocument::fromJson(
                png.text(QStringLiteral("VideoMagic.Identity")).toUtf8()).object();
            if (png.isNull() || recorded != state->identities.last().toObject()
                || png.text(QStringLiteral("VideoMagic.SourcePath")) != m_currentVideoPath
                || png.text(QStringLiteral("VideoMagic.UiFrame")).toLongLong() != m_currentUiFrameNumber) {
                return false;
            }
            state->pngChecks.append(QJsonObject{{QStringLiteral("kind"), QStringLiteral("saved")},
                {QStringLiteral("path"), path}, {QStringLiteral("identity"), recorded},
                {QStringLiteral("width"), png.width()}, {QStringLiteral("height"), png.height()}});
            return true;
        };
        const auto absentPng = [state, pngDirectory](const QString &name) {
            const QString path = pngDirectory.filePath(name);
            if (QFileInfo::exists(path)) return false;
            state->pngChecks.append(QJsonObject{{QStringLiteral("kind"), QStringLiteral("discarded")},
                {QStringLiteral("path"), path}});
            return true;
        };
        const bool ready = m_hasMedia && hasUsableFrameIndex() && m_frameNumberEdit->isEnabled();
        const qint64 target = plan.value((state->phase == 4 || state->phase == 5 || state->phase == 15)
            ? QStringLiteral("replacement_ui_frame") : QStringLiteral("ui_frame")).toInteger(-1);
        const auto locate = [this, target]() {
            m_frameNumberEdit->setText(QString::number(target));
            m_seekFrameButton->click();
        };
        if (stepMode && state->phase >= 40) {
            const QJsonArray steps = plan.value(QStringLiteral("steps")).toArray();
            if (state->stepIndex >= steps.size()) {
                finish(steps.isEmpty() ? QStringLiteral("empty indexed step plan") : QString());
                return;
            }
            const QJsonObject action = steps.at(state->stepIndex).toObject();
            const QString kind = action.value(QStringLiteral("kind")).toString();
            const auto record = [this, state, &kind]() {
                state->stepChecks.append(QJsonObject{{QStringLiteral("kind"), kind},
                    {QStringLiteral("identity"), m_playerController->confirmedSourceFrame()},
                    {QStringLiteral("ui_frame"), m_currentUiFrameNumber},
                    {QStringLiteral("previous_enabled"), m_previousFrameButton->isEnabled()},
                    {QStringLiteral("next_enabled"), m_nextFrameButton->isEnabled()},
                    {QStringLiteral("export_enabled"), m_exportFrameButton->isEnabled()}});
                ++state->stepIndex;
                state->phase = 40;
            };
            const auto key = [this](int value, bool repeated = false,
                                    Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
                QKeyEvent press(QEvent::KeyPress, value, modifiers, QString(), repeated);
                QKeyEvent release(QEvent::KeyRelease, value, modifiers);
                QWidget *receiver = QApplication::focusWidget();
                if (!receiver || (receiver != this && !isAncestorOf(receiver))) {
                    receiver = this;
                }
                QApplication::sendEvent(receiver, &press);
                if (!repeated) QApplication::sendEvent(receiver, &release);
            };
            const auto heldKey = [this, state](QEvent::Type type) {
                QKeyEvent event(type, state->holdKey, Qt::NoModifier);
                QWidget *receiver = QApplication::focusWidget();
                if (!receiver || (receiver != this && !isAncestorOf(receiver))) receiver = this;
                QApplication::sendEvent(receiver, &event);
            };
            const bool overlayToggle = kind == QStringLiteral("overlay-hide")
                || kind == QStringLiteral("overlay-show");
            const bool overlayIdle = kind == QStringLiteral("overlay-idle");
            const bool overlayDrag = kind == QStringLiteral("overlay-drag");
            const bool overlayMouse = kind == QStringLiteral("overlay-mouse");
            const bool overlayCursor = kind == QStringLiteral("overlay-cursor");
            const bool overlayEdit = kind == QStringLiteral("overlay-edit");
            const bool overlayWait = kind == QStringLiteral("overlay-wait-notice");
            const bool overlayAction = overlayToggle || overlayIdle || overlayDrag || overlayMouse
                || overlayCursor || overlayEdit || overlayWait;
            if (state->phase == 49) {
                if (state->holdClock.elapsed() < (overlayIdle || overlayDrag
                    ? kPlayerControlsIdleMs + 3 * kPlayerCursorSampleMs
                    : overlayWait ? kPlayerWaitNoticeDelayMs + 2 * kPlayerCursorSampleMs : 400)) return;
                if (overlayDrag) m_volumeSlider->setSliderDown(false);
                if (m_playerHeader->isVisible() != state->displayExpectedControls
                    || m_playerControls->isVisible() != state->displayExpectedControls) {
                    finish(QStringLiteral("playback controls visibility did not hold: expected=%1 actual=%2 cursor_moved=%3 focus=%4")
                        .arg(state->displayExpectedControls).arg(m_playerControlsVisible)
                        .arg(QCursor::pos() != m_playerCursorPosition)
                        .arg(QApplication::focusWidget() ? QApplication::focusWidget()->objectName() : QString()));
                    return;
                }
                const bool expectPng = state->displayExpectedControls;
                auto *transportButton = state->displayPlaying ? m_pauseButton : m_playButton;
                if (m_isFocusPlayback && state->displayExpectedControls
                    && (m_playerHeader->y() <= 0 || m_playerHeader->x() <= 0
                        || m_playerControls->width() > 1040
                        || qAbs(m_playerControls->geometry().center().x() - m_playerStage->rect().center().x()) > 1
                        || m_playerControls->geometry().bottom() >= m_playerStage->height() - 1
                        || m_videoFrame->geometry() != m_playerStage->rect())) {
                    finish(QStringLiteral("floating controls shifted the video or lost their insets"));
                    return;
                }
                if (state->displayExpectedControls && (transportButton->height() != transportButton->width()
                    || !m_playerControls->rect().contains(transportButton->geometry()))) {
                    finish(QStringLiteral("crystal transport clipped or distorted"));
                    return;
                }
                if (m_videoWidget->winId() != state->displayVideoWindow
                    || m_isFocusPlayback != state->displayExpectedFocus
                    || isFullScreen() != state->displayExpectedFullScreen
                    || m_headerFrame->isVisible() == m_isFocusPlayback
                    || m_toolsPanel->isVisible() == m_isFocusPlayback
                    || m_pathArea->isVisible() == m_isFocusPlayback
                    || m_playerPngButton->isVisible() != expectPng
                    || m_playerPngButton->isEnabled() != m_exportFrameButton->isEnabled()
                    || (m_isFrameSeekPending && !overlayWait)
                    || (state->displayPlaying
                        ? m_playbackState != PlaybackTypes::PlayingState
                            || !identity.isEmpty() || m_position < state->displayPosition
                        : m_playbackState != PlaybackTypes::PausedState
                            || identity != state->stepBefore
                            || !m_playerController->sourceFrameMatches(identity))) {
                    finish(QStringLiteral("display mode changed playback identity, native output or controls"));
                    return;
                }
                if (overlayAction && QRect(m_videoWidget->mapTo(this, QPoint()), m_videoWidget->size())
                    != state->displayVideoRect) {
                    finish(QStringLiteral("toggling playback controls changed video geometry"));
                    return;
                }
                if (m_playerWaitNotice->isVisible() != overlayWait
                    || (overlayWait && (m_playerWaitNotice->text() != state->expectedWaitText
                        || !m_playerStage->rect().contains(m_playerWaitNotice->geometry())))) {
                    finish(QStringLiteral("wait notice visibility, message or bounds were incorrect"));
                    return;
                }
                if ((kind == QStringLiteral("display-maximize") && !isMaximized())
                    || (kind == QStringLiteral("fullscreen-off")
                        && m_beforeFullScreenState.testFlag(Qt::WindowMaximized) && !isMaximized())) {
                    finish(QStringLiteral("display mode did not preserve maximized state"));
                    return;
                }
                if (!state->displayWasFocused && m_isFocusPlayback
                    && qint64(m_videoWidget->width()) * m_videoWidget->height()
                        <= qint64(state->displayVideoSize.width()) * state->displayVideoSize.height()) {
                    finish(QStringLiteral("focus mode did not enlarge the video surface"));
                    return;
                }
                const QRect content = centralWidget()->rect();
                for (QWidget *control : QList<QWidget *>{m_playButton, m_pauseButton,
                         m_previousFrameButton, m_nextFrameButton, m_frameNumberEdit,
                         m_volumeSlider, m_focusPlaybackButton, m_playbackFullScreenButton,
                         m_playerOpenButton, m_stopButton, m_muteButton, m_seekFrameButton}) {
                    if (control->toolTip().isEmpty()) {
                        finish(QStringLiteral("missing playback tooltip: %1").arg(control->objectName()));
                        return;
                    }
                    bool expected = state->displayExpectedControls;
                    if (control == m_playButton || control == m_pauseButton)
                        expected = expected && control == transportButton;
                    if (control->isVisible() != expected
                        || (control->isVisible() && !content.contains(
                            QRect(control->mapTo(centralWidget(), QPoint()), control->size())))) {
                        finish(QStringLiteral("display mode clipped a playback control"));
                        return;
                    }
                }
                const QString fullScreenLabel = isFullScreen() ? tr("退出全屏") : tr("全屏");
                if (m_playbackFullScreenButton->text() != fullScreenLabel
                    || m_playbackFullScreenButton->accessibleName() != fullScreenLabel
                    || m_playbackFullScreenButton->sizeHint().width() > m_playbackFullScreenButton->width()) {
                    finish(QStringLiteral("fullscreen control label or size did not match window state"));
                    return;
                }
                if (!m_isFocusPlayback && state->displayWasFocused && m_toolSplitterSizes.size() == 2) {
                    const QList<int> actual = m_contentSplitter->sizes();
                    const int total = actual.at(0) + actual.at(1);
                    const int previousTotal = m_toolSplitterSizes.at(0) + m_toolSplitterSizes.at(1);
                    const int leftMinimum = qMax(m_contentSplitter->widget(0)->minimumWidth(),
                        m_contentSplitter->widget(0)->minimumSizeHint().width());
                    const int rightMinimum = qMax(m_toolsPanel->minimumWidth(), m_toolsPanel->minimumSizeHint().width());
                    const int expectedLeft = qBound(leftMinimum,
                        qRound(double(total) * m_toolSplitterSizes.at(0) / previousTotal), total - rightMinimum);
                    if (qAbs(actual.at(0) - expectedLeft) > 4) {
                        finish(QStringLiteral("tool splitter proportion was not restored within size constraints"));
                        return;
                    }
                }
                const bool captureDesktop = plan.value(QStringLiteral("capture_desktop")).toBool(true);
                QString screenshot;
                int colorSamples = 0;
                bool nativeControlsHit = false;
#ifdef Q_OS_WIN
                if (overlayWait) {
                    const HWND noticeWindow = reinterpret_cast<HWND>(m_playerWaitNotice->winId());
                    constexpr LONG_PTR inputTransparent = WS_EX_LAYERED | WS_EX_TRANSPARENT;
                    if (!m_playerWaitNotice->testAttribute(Qt::WA_TransparentForMouseEvents)
                        || (GetWindowLongPtrW(noticeWindow, GWL_EXSTYLE) & inputTransparent) != inputTransparent) {
                        finish(QStringLiteral("wait notice can intercept mouse input"));
                        return;
                    }
                    if (captureDesktop) {
                        RECT client{};
                        GetClientRect(noticeWindow, &client);
                        POINT center{client.right / 2, client.bottom / 2};
                        if (!ClientToScreen(noticeWindow, &center) || WindowFromPoint(center) == noticeWindow) {
                            finish(QStringLiteral("desktop mouse hit did not pass through the wait notice"));
                            return;
                        }
                    }
                }
                if (m_isFocusPlayback && state->displayExpectedControls) {
                    const HWND stage = reinterpret_cast<HWND>(m_playerStage->effectiveWinId());
                    for (QWidget *control : QList<QWidget *>{m_playerOpenButton, transportButton,
                                                             m_volumeSlider, m_playbackFullScreenButton}) {
                        QWidget *panel = m_playerHeader->isAncestorOf(control) ? m_playerHeader : m_playerControls;
                        const HWND panelWindow = reinterpret_cast<HWND>(panel->winId());
                        const QPoint center = control->mapTo(m_playerStage, control->rect().center());
                        const qreal scale = m_playerStage->devicePixelRatioF();
                        const POINT nativePoint{qRound(center.x() * scale), qRound(center.y() * scale)};
                        if (ChildWindowFromPointEx(stage, nativePoint, CWP_SKIPINVISIBLE | CWP_SKIPDISABLED
                                | CWP_SKIPTRANSPARENT) != panelWindow) {
                            finish(QStringLiteral("native child window covers %1").arg(control->objectName()));
                            return;
                        }
                    }
                    nativeControlsHit = true;
                }
#endif
                if (captureDesktop) {
#ifdef Q_OS_WIN
                    const HWND testWindow = reinterpret_cast<HWND>(winId());
                    const bool topmostCapture = plan.value(QStringLiteral("visual_topmost")).toBool();
                    if (!topmostCapture && GetForegroundWindow() != testWindow) {
                        finish(QStringLiteral("desktop visual check requires the test window in the foreground"));
                        return;
                    }
                    const HDESK desktop = OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS);
                    wchar_t desktopName[64]{};
                    const bool interactiveDesktop = desktop
                        && GetUserObjectInformationW(desktop, UOI_NAME, desktopName, sizeof(desktopName), nullptr)
                        && QString::fromWCharArray(desktopName) == QStringLiteral("Default");
                    if (desktop) CloseDesktop(desktop);
                    RECT client{};
                    if (!interactiveDesktop || !GetClientRect(testWindow, &client)
                        || client.right <= 0 || client.bottom <= 0) {
                        finish(QStringLiteral("desktop visual check requires a visible interactive desktop"));
                        return;
                    }
                    for (int row = 0; row <= 8; ++row) {
                        for (int column = 0; column <= 12; ++column) {
                            POINT point{column * (client.right - 1) / 12, row * (client.bottom - 1) / 8};
                            if (!ClientToScreen(testWindow, &point)
                                || GetAncestor(WindowFromPoint(point), GA_ROOT) != testWindow) {
                                finish(QStringLiteral("desktop visual check found an obscured test window"));
                                return;
                            }
                        }
                    }
                    if (state->displayExpectedControls) {
                        for (QWidget *control : QList<QWidget *>{m_playerOpenButton, transportButton,
                                                                 m_volumeSlider, m_playbackFullScreenButton}) {
                            QWidget *panel = m_playerHeader->isAncestorOf(control) ? m_playerHeader : m_playerControls;
                            const HWND panelWindow = reinterpret_cast<HWND>(panel->winId());
                            const QPoint center = control->mapTo(panel, control->rect().center());
                            const qreal scale = panel->devicePixelRatioF();
                            POINT nativePoint{qRound(center.x() * scale), qRound(center.y() * scale)};
                            ClientToScreen(panelWindow, &nativePoint);
                            const HWND hit = WindowFromPoint(nativePoint);
                            if (hit != panelWindow && !IsChild(panelWindow, hit)) {
                                finish(QStringLiteral("native window covers %1").arg(control->objectName()));
                                return;
                            }
                        }
                    }
#endif
                    screenshot = QDir(QFileInfo(reportPath).absolutePath()).filePath(
                        QStringLiteral("display-%1-%2.png").arg(state->stepIndex).arg(kind));
                    const QPoint origin = mapToGlobal(QPoint());
                    const QPixmap pixels = screen()->grabWindow(0, origin.x(), origin.y(), width(), height());
                    if (pixels.isNull() || !pixels.save(screenshot)) {
                        finish(QStringLiteral("cannot capture display mode screenshot"));
                        return;
                    }
                    const QImage captured = pixels.toImage();
                    const QPoint videoOrigin = m_videoWidget->mapTo(this, QPoint());
                    const double scale = double(captured.width()) / width();
                    for (int row = 1; row < 8; ++row) {
                        for (int column = 1; column < 12; ++column) {
                            const int pixelX = qBound(0, qRound((videoOrigin.x()
                                + m_videoWidget->width() * column / 12.0) * scale), captured.width() - 1);
                            const int pixelY = qBound(0, qRound((videoOrigin.y()
                                + m_videoWidget->height() * row / 8.0) * scale), captured.height() - 1);
                            const QColor color = captured.pixelColor(pixelX, pixelY);
                            if (qMax(color.red(), qMax(color.green(), color.blue()))
                                - qMin(color.red(), qMin(color.green(), color.blue())) > 80) ++colorSamples;
                        }
                    }
                    if (colorSamples < 8) {
                        finish(QStringLiteral("test-pattern video is blank in display screenshot"));
                        return;
                    }
                }
                state->stepChecks.append(QJsonObject{{QStringLiteral("kind"), QStringLiteral("display-state")},
                    {QStringLiteral("focus"), m_isFocusPlayback},
                    {QStringLiteral("fullscreen"), isFullScreen()},
                    {QStringLiteral("controls_visible"), m_playerControls->isVisible()},
                    {QStringLiteral("simulated_wait"), overlayWait ? m_playerWaitNotice->text() : QString()},
                    {QStringLiteral("video_width"), m_videoWidget->width()},
                    {QStringLiteral("video_height"), m_videoWidget->height()},
                    {QStringLiteral("native_controls_hit"), nativeControlsHit},
                    {QStringLiteral("desktop_pixels_verified"), captureDesktop},
                    {QStringLiteral("desktop_mouse_isolated"), m_isolatingVisualInput},
                    {QStringLiteral("color_samples"), colorSamples},
                    {QStringLiteral("native_window"), QString::number(quintptr(m_videoWidget->winId()))},
                    {QStringLiteral("screenshot"), screenshot}});
                if (overlayWait) {
                    setPlayerControlsVisible(true);
                    if (m_playerWaitNotice->isVisible()) {
                        finish(QStringLiteral("wait notice duplicated the visible status area"));
                        return;
                    }
                    setPlayerControlsVisible(false);
                    m_isFrameSeekPending = false;
                    m_activeSeekUiFrameNumber = 0;
                    m_isBuildingFrameIndex = false;
                    m_lastIndexProgress = state->savedIndexProgress;
                    m_playerSourceIndexFrames = 0;
                    updatePlayerWaitNotice();
                    if (m_playerWaitNotice->isVisible() || m_playerWaitClock.isValid()) {
                        finish(QStringLiteral("wait notice survived the end of a request"));
                        return;
                    }
                }
                record();
                return;
            }
            if (state->phase == 48) {
                if (state->holdClock.elapsed() >= 200 && !state->redrawRestored) {
                    resize(state->redrawSize);
                    state->redrawRestored = true;
                }
                if (state->holdClock.elapsed() < 1000) return;
                if (m_isFrameSeekPending || identity != state->stepBefore
                    || !m_playerController->sourceFrameMatches(identity)) {
                    finish(QStringLiteral("paused redraw invalidated confirmed source identity"));
                    return;
                }
                record();
                return;
            }
            if (state->phase == 45) {
                if (state->holdClock.elapsed() > 8000) {
                    finish(QStringLiteral("held key did not continue after first confirmation"));
                    return;
                }
                if (m_queuedSeekUiFrameNumber != 0) {
                    finish(QStringLiteral("held key queued overlapping seeks"));
                    return;
                }
                if (state->holdIdentities.size() < action.value(QStringLiteral("frames")).toInt(4)
                    || m_isFrameSeekPending) return;
                if (action.value(QStringLiteral("index_boundary")).toBool()
                    && (m_isDKeyPressed || m_isFKeyPressed || m_isFrameStepContinuous
                        || m_frameStepHoldTimer->isActive())) {
                    finish(QStringLiteral("held key survived an unindexed boundary"));
                    return;
                }
                if (action.value(QStringLiteral("interrupt")).toString() == QStringLiteral("play")) {
                    state->phase = 47;
                    playVideo();
                } else if (action.value(QStringLiteral("interrupt")).toString() == QStringLiteral("focus")) {
                    state->phase = 47;
                    QEvent deactivate(QEvent::WindowDeactivate);
                    QApplication::sendEvent(this, &deactivate);
                } else {
                    heldKey(QEvent::KeyRelease);
                    state->phase = 46;
                }
                state->holdQuietClock.start();
                return;
            }
            if (state->phase == 46 || state->phase == 47) {
                if (m_isFrameSeekPending) return;
                if (state->phase == 46 && !m_playerController->sourceFrameMatches(identity)) return;
                if (state->holdQuietClock.elapsed() < 450) return;
                const int expectedFrames = action.value(QStringLiteral("release_pending")).toBool()
                    ? 1 : action.value(QStringLiteral("frames")).toInt(4);
                if (state->holdIdentities.size() != expectedFrames
                    || m_frameStepHoldTimer->isActive() || m_isFrameStepContinuous
                    || m_isDKeyPressed || m_isFKeyPressed || m_queuedSeekUiFrameNumber != 0
                    || (state->phase == 46 && identity != state->holdIdentities.last().toObject())) {
                    finish(QStringLiteral("held key continued after release or interruption"));
                    return;
                }
                state->stepChecks.append(QJsonObject{{QStringLiteral("kind"), QStringLiteral("hold-confirmations")},
                    {QStringLiteral("identities"), state->holdIdentities},
                    {QStringLiteral("elapsed_ms"), state->holdClock.elapsed()}});
                record();
                return;
            }
            if (state->phase == 41) {
                if (!m_playerController->sourceFrameMatches(identity) || m_isFrameSeekPending) return;
                if (action.value(QStringLiteral("check_appearance")).toBool()) {
                    const auto targetMs = qRound64(identity.value(QStringLiteral("media-pts")).toDouble() * 1000);
                    handlePositionChanged(targetMs + 1500);
                    if (m_position != targetMs || m_progressSlider->value() != sliderFromPosition(targetMs)
                        || m_stepPresentationActive || !m_stepButtonImages.isEmpty()) {
                        finish(QStringLiteral("late position displaced confirmed frame"));
                        return;
                    }
                }
                if (identity.value(QStringLiteral("source-ordinal")).toInteger(-1) != state->stepTarget
                    || (kind != QStringLiteral("seek")
                        && identity.value(QStringLiteral("file-id")) != state->stepBefore.value(QStringLiteral("file-id")))
                    || identity.value(QStringLiteral("request-id")) == state->stepBefore.value(QStringLiteral("request-id"))
                    || m_currentUiFrameNumber != state->stepTarget + 1
                    || !m_framePositionLabel->property("confirmed").toBool()
                    || m_playbackState != PlaybackTypes::PausedState || !m_exportFrameButton->isEnabled()
                    || m_frameStepHoldTimer->isActive() || m_isFrameStepContinuous) {
                    finish(QStringLiteral("indexed step confirmed wrong identity or control state"));
                    return;
                }
                record();
                return;
            }
            if (state->phase == 42) {
                if (!exportIdle) return;
                if (!validatePng(action.value(QStringLiteral("name")).toString())) {
                    finish(QStringLiteral("stepped PNG identity mismatch"));
                    return;
                }
                record();
                return;
            }
            if (state->phase == 43) {
                if (kind == QStringLiteral("pixel-points-cancel")) {
                    if (m_pixelPointDialog || m_pixelPointTicket) {
                        finish(QStringLiteral("a stale pixel-points request survived media replacement"));
                        return;
                    }
                    if (!exportIdle || m_playbackState != PlaybackTypes::PausedState
                        || !identity.value(QStringLiteral("valid")).toBool()) {
                        if (state->holdClock.elapsed() > 12000) {
                            finish(QStringLiteral("new paused frame did not arrive after pixel-points cancellation"));
                        }
                        return;
                    }
                }
                if (!ready || m_isFrameSeekPending) return;
                if (!m_playerController->sourceFrameMatches(identity)
                    || identity.value(QStringLiteral("file-id")) == state->stepBefore.value(QStringLiteral("file-id"))
                    || identity.value(QStringLiteral("source-ordinal")).toInteger(-1) != 0
                    || m_previousFrameButton->isEnabled() || !m_nextFrameButton->isEnabled()
                    || !m_exportFrameButton->isEnabled()
                    || (kind == QStringLiteral("open-replace")
                        && (m_isFocusPlayback != state->displayExpectedFocus
                            || isFullScreen() != state->displayExpectedFullScreen
                            || m_videoWidget->winId() != state->displayVideoWindow))) {
                    finish(QStringLiteral("replacement did not establish a new exact first frame"));
                    return;
                }
                record();
                return;
            }
            if (state->phase == 44) {
                if (m_playbackState != PlaybackTypes::PausedState) return;
                if (m_isFrameSeekPending) return;
                if (!m_playerController->sourceFrameMatches(identity) || !canUseFrameStepKeys()) {
                    finish(QStringLiteral("ordinary pause did not restore exact frame stepping"));
                    return;
                }
                record();
                return;
            }
            if (state->phase == 50 || state->phase == 51) {
                const QString interrupt = action.value(QStringLiteral("interrupt")).toString();
                const int steps = interrupt == QStringLiteral("focus") ? 0
                    : action.value(QStringLiteral("frames")).toInt(1);
                if (state->holdClock.elapsed() > 8000) {
                    if (steps > 1) heldKey(QEvent::KeyRelease);
                    finish(QStringLiteral("auto-pause did not confirm the requested number of steps"));
                    return;
                }
                if (state->deferredTimeIndex.isComplete) {
                    if (m_playbackState != PlaybackTypes::PausedState) return;
                    if (hasUsableFrameIndex() || !identity.isEmpty() || m_isFrameSeekPending
                        || m_pendingPausedStep == FrameStepDirection::None || m_exportFrameButton->isEnabled()) {
                        finish(QStringLiteral("auto-pause did not wait for the deferred time index"));
                        return;
                    }
                    if (interrupt == QStringLiteral("focus")) {
                        QEvent deactivate(QEvent::WindowDeactivate);
                        QApplication::sendEvent(this, &deactivate);
                    } else if (interrupt == QStringLiteral("play")) {
                        playVideo();
                        state->phase = 52;
                    }
                    if (!interrupt.isEmpty() && m_pendingPausedStep != FrameStepDirection::None) {
                        finish(QStringLiteral("interruption did not cancel the deferred frame step"));
                        return;
                    }
                    handleIndexSucceeded(std::exchange(state->deferredTimeIndex, FrameIndex{}));
                    return;
                }
                if (m_isFrameSeekPending || state->holdIdentities.size() < steps + 1) return;
                if (state->phase == 50) {
                    if (steps > 1) heldKey(QEvent::KeyRelease);
                    state->phase = 51;
                    state->holdQuietClock.start();
                    return;
                }
                if (state->holdQuietClock.elapsed() < 450) return;
                if (m_playbackState != PlaybackTypes::PausedState || !m_playerController->sourceFrameMatches(identity)
                    || m_pendingPausedStep != FrameStepDirection::None
                    || state->holdIdentities.size() != steps + 1
                    || m_frameStepHoldTimer->isActive() || m_isFrameStepContinuous
                    || m_isDKeyPressed || m_isFKeyPressed || m_queuedSeekUiFrameNumber != 0) {
                    finish(QStringLiteral("auto-pause did not finish with a confirmed paused step"));
                    return;
                }
                state->stepChecks.append(QJsonObject{{QStringLiteral("kind"), QStringLiteral("auto-pause-identities")},
                    {QStringLiteral("confirmations"), state->holdIdentities}});
                record();
                return;
            }
            if (state->phase == 52) {
                if (m_playbackState != PlaybackTypes::PlayingState || state->holdClock.elapsed() < 700) return;
                if (!identity.isEmpty() || m_isFrameSeekPending || m_pendingPausedStep != FrameStepDirection::None) {
                    finish(QStringLiteral("playing retained a deferred frame step"));
                    return;
                }
                record();
                return;
            }
            if (state->phase == 56) {
                const QString interrupt = action.value(QStringLiteral("interrupt")).toString();
                const QString path = pngDirectory.filePath(action.value(QStringLiteral("name")).toString());
                if (m_pendingPreviewPng || m_pngDialog || m_isExporting || m_pngEncoding
                    || m_playerController->isSourceFrameImagePending() || QFileInfo::exists(path)) {
                    finish(QStringLiteral("interrupted preview PNG request was retained"));
                    return;
                }
                const bool settled = interrupt == QStringLiteral("play")
                    ? m_playbackState == PlaybackTypes::PlayingState && identity.isEmpty()
                    : interrupt == QStringLiteral("replace")
                        ? m_currentVideoPath == QFileInfo(plan.value(QStringLiteral("replacement")).toString()).absoluteFilePath()
                            && m_playerController->sourceFrameMatches(identity)
                            && identity.value(QStringLiteral("file-id")) != state->stepBefore.value(QStringLiteral("file-id"))
                        : m_isTimePreview && !m_isFrameSeekPending && identity.isEmpty();
                if (state->holdClock.elapsed() > 10000) {
                    finish(QStringLiteral("preview PNG interruption did not settle"));
                    return;
                }
                if (!settled || state->holdClock.elapsed() < 750) return;
                state->stepChecks.append(QJsonObject{{QStringLiteral("kind"), QStringLiteral("preview-png-discarded")},
                    {QStringLiteral("interrupt"), interrupt}});
                record();
                return;
            }
            if (state->phase == 53 || state->phase == 54 || state->phase == 55) {
                const auto nearTarget = [state](const QJsonObject &frame) {
                    return frame.value(QStringLiteral("file-id")) == state->stepBefore.value(QStringLiteral("file-id"))
                        && frame.value(QStringLiteral("source-stream-index"))
                            == state->stepBefore.value(QStringLiteral("source-stream-index"))
                        && frame.value(QStringLiteral("media-pts")).isDouble()
                        && qAbs(frame.value(QStringLiteral("media-pts")).toDouble() * 1000 - state->previewTargetMs) < 90;
                };
                if (state->holdClock.elapsed() > 10000) {
                    finish(QStringLiteral("time preview or requested confirmation did not finish"));
                    return;
                }
                if (state->phase == 53) {
                    const QJsonObject preview = backend->indexedProperty("videomagic-paused-frame");
                    if (state->holdClock.elapsed() < 500 || !nearTarget(preview)) return;
                    const QJsonObject index = backend->indexedProperty("videomagic-source-index");
                    const qint64 frames = index.value(QStringLiteral("frames")).toInteger(-1);
                    if (!m_isTimePreview || m_isFrameSeekPending || m_currentUiFrameNumber != 0 || !identity.isEmpty()
                        || index.value(QStringLiteral("building")).toBool() || frames != state->previewPrefixFrames
                        || preview.value(QStringLiteral("packet-pos")).toInteger(-1) < 0
                        || m_framePositionLabel->property("confirmed").toBool()
                        || !m_framePositionLabel->text().startsWith(tr("未确认"))
                        || m_pngDialog || !canRequestPreviewPng()) {
                        finish(QStringLiteral("time preview built the source index or claimed a frame identity"));
                        return;
                    }
                    state->stepChecks.append(QJsonObject{{QStringLiteral("kind"), QStringLiteral("preview-frame")},
                        {QStringLiteral("submitted"), preview}, {QStringLiteral("source_index_frames"), frames}});
                } else if (state->phase == 54) {
                    if (state->holdIdentities.size() < 2 || m_isFrameSeekPending) return;
                    const QJsonObject base = state->holdIdentities.first().toObject();
                    const int direction = kind == QStringLiteral("preview-backward") ? -1 : 1;
                    if (state->holdIdentities.size() != 2 || !nearTarget(base) || m_isTimePreview
                        || identity != state->holdIdentities.last().toObject()
                        || identity.value(QStringLiteral("file-id")) != base.value(QStringLiteral("file-id"))
                        || identity.value(QStringLiteral("source-stream-index")) != base.value(QStringLiteral("source-stream-index"))
                        || identity.value(QStringLiteral("request-id")) == base.value(QStringLiteral("request-id"))
                        || m_pendingPausedStep != FrameStepDirection::None || m_pendingPreviewPng || m_pngDialog
                        || !m_playerController->sourceFrameMatches(identity)
                        || identity.value(QStringLiteral("source-ordinal")).toInteger(-1)
                            != base.value(QStringLiteral("source-ordinal")).toInteger(-1) + direction) {
                        finish(QStringLiteral("step after time preview did not use the newly displayed frame"));
                        return;
                    }
                    if (action.contains(QStringLiteral("first_position_ms"))) {
                        if (!state->holdQuietClock.isValid()) state->holdQuietClock.start();
                        if (state->holdQuietClock.elapsed() < 350) return;
                    }
                    state->stepChecks.append(QJsonObject{{QStringLiteral("kind"), QStringLiteral("preview-step-identities")},
                        {QStringLiteral("confirmations"), state->holdIdentities}});
                } else {
                    if (!m_pngDialog) return;
                    if (m_isTimePreview || m_isFrameSeekPending || !nearTarget(identity)
                        || state->holdIdentities.size() != 1 || identity != state->holdIdentities.first().toObject()
                        || m_pendingPausedStep != FrameStepDirection::None || m_pendingPreviewPng
                        || !m_playerController->sourceFrameMatches(identity) || m_pngExpected != identity) {
                        finish(QStringLiteral("preview save dialog opened without the newly confirmed frame"));
                        return;
                    }
                    const QString path = pngDirectory.filePath(action.value(QStringLiteral("name")).toString());
                    auto *filename = m_pngDialog->findChild<QLineEdit *>(QStringLiteral("fileNameEdit"));
                    if (!filename) {
                        finish(QStringLiteral("preview PNG dialog has no filename editor"));
                        return;
                    }
                    m_pngDialog->setDirectory(pngDirectory.absolutePath());
                    filename->setText(QFileInfo(path).fileName());
                    if (m_pngDialog->selectedFiles().value(0) != path) {
                        finish(QStringLiteral("preview PNG dialog did not select the verification path"));
                        return;
                    }
                    state->identities.append(identity);
                    static_cast<QDialog *>(m_pngDialog)->accept();
                    state->phase = 42;
                    return;
                }
                record();
                return;
            }
            if (kind == QStringLiteral("seek-before-index")) {
                if (state->phase == 40) {
                    state->deferredTimeIndex = std::exchange(m_frameIndex, FrameIndex{});
                    m_isBuildingFrameIndex = true;
                    stopVideo();
                    state->phase = 60;
                    return;
                }
                if (state->phase == 60) {
                    if (m_playbackState != PlaybackTypes::StoppedState || m_position != 0
                        || backend->m_activeSeekRequestId || !m_progressSlider->isEnabled()) return;
                    m_progressSlider->setSliderDown(true);
                    m_progressSlider->setValue(sliderFromPosition(action.value(QStringLiteral("position_ms")).toInteger()));
                    state->previewTargetMs = positionFromSlider(m_progressSlider->value());
                    m_progressSlider->setSliderDown(false);
                    state->holdClock.start();
                    state->phase = 61;
                    return;
                }
                if (state->holdClock.elapsed() < 800 || backend->m_activeSeekRequestId) return;
                const auto frame = backend->indexedProperty("videomagic-paused-frame");
                const double pts = frame.value(QStringLiteral("media-pts")).toDouble(-1) * 1000;
                const auto sliderMs = positionFromSlider(m_progressSlider->value());
                state->stepChecks.append(QJsonObject{{QStringLiteral("target_ms"), state->previewTargetMs},
                    {QStringLiteral("picture_ms"), pts}, {QStringLiteral("slider_ms"), sliderMs},
                    {QStringLiteral("position_ms"), m_position}});
                if (qAbs(pts - state->previewTargetMs) > 100 || qAbs(pts - m_position) > 100
                    || qAbs(pts - sliderMs) > 100 || m_playbackState != PlaybackTypes::PausedState
                    || !m_isTimePreview || m_isFrameSeekPending || !identity.isEmpty()) {
                    finish(QStringLiteral("pre-index preview and slider disagree"));
                    return;
                }
                handleIndexSucceeded(std::exchange(state->deferredTimeIndex, FrameIndex{}));
                record();
                return;
            }
            if (kind == QStringLiteral("time-preview") || kind == QStringLiteral("preview-forward")
                || kind == QStringLiteral("preview-backward")
                || kind == QStringLiteral("preview-png")) {
                if (m_isFrameSeekPending || m_playbackState != PlaybackTypes::PausedState) return;
                if (!backend || !m_progressSlider->isEnabled()) {
                    finish(QStringLiteral("time preview requires an enabled progress slider"));
                    return;
                }
                activateWindow();
                if (QApplication::activeWindow() != this) return;
                state->stepBefore = backend->indexedProperty("videomagic-paused-frame");
                if (state->stepBefore.isEmpty()) return;
                state->previewPrefixFrames = backend->indexedProperty("videomagic-source-index")
                    .value(QStringLiteral("frames")).toInteger(-1);
                state->holdIdentities = {};
                state->holdQuietClock.invalidate();
                const auto releaseSlider = [this](qint64 positionMs) {
                    m_progressSlider->setSliderDown(true);
                    m_progressSlider->setValue(sliderFromPosition(positionMs));
                    const qint64 targetMs = positionFromSlider(m_progressSlider->value());
                    m_progressSlider->setSliderDown(false);
                    return targetMs;
                };
                quint64 firstRequest = 0;
                qint64 firstTargetMs = 0;
                const QString firstAction = action.value(QStringLiteral("first_action")).toString();
                if (action.contains(QStringLiteral("first_position_ms"))) {
                    firstTargetMs = releaseSlider(action.value(QStringLiteral("first_position_ms")).toInteger());
                    firstRequest = backend->m_activeSeekRequestId;
                    if (firstRequest == 0 || backend->m_pendingSeek) {
                        finish(QStringLiteral("first time seek was not independently in flight"));
                        return;
                    }
                    if (firstAction == QStringLiteral("png")) {
                        m_exportFrameButton->click();
                        if (!m_pendingPreviewPng || m_pngDialog || m_isFrameSeekPending) {
                            finish(QStringLiteral("first preview PNG was not queued before supersession"));
                            return;
                        }
                    } else if (firstAction == QStringLiteral("forward")) {
                        key(Qt::Key_F);
                        if (m_pendingPausedStep != FrameStepDirection::Forward || m_isFrameSeekPending) {
                            finish(QStringLiteral("first preview step was not queued before supersession"));
                            return;
                        }
                    }
                }
                state->previewTargetMs = releaseSlider(action.value(QStringLiteral("position_ms")).toInteger());
                if (!m_isTimePreview || m_isFrameSeekPending || m_pendingPreviewPng || m_pngDialog
                    || m_pendingPausedStep != FrameStepDirection::None || !m_playerController->confirmedSourceFrame().isEmpty()) {
                    finish(QStringLiteral("slider release did not enter unconfirmed time preview"));
                    return;
                }
                if (firstRequest != 0) {
                    if (qAbs(firstTargetMs - state->previewTargetMs) <= 200
                        || backend->m_activeSeekRequestId != firstRequest
                        || backend->m_pendingSeek.value_or(-1) != state->previewTargetMs * 1000) {
                        finish(QStringLiteral("second time seek was not queued behind the first"));
                        return;
                    }
                    state->stepChecks.append(QJsonObject{{QStringLiteral("kind"), QStringLiteral("overlapping-time-seeks")},
                        {QStringLiteral("first_target_ms"), firstTargetMs},
                        {QStringLiteral("last_target_ms"), state->previewTargetMs},
                        {QStringLiteral("canceled_first_action"), firstAction}});
                }
                state->holdClock.start();
                if (kind == QStringLiteral("preview-forward") || kind == QStringLiteral("preview-backward")) {
                    state->phase = 54;
                    key(kind == QStringLiteral("preview-backward") ? Qt::Key_D : Qt::Key_F);
                    if (m_pendingPausedStep != FrameStepDirection::None
                        && (m_playerPngButton->isEnabled() || m_exportFrameButton->isEnabled())) {
                        finish(QStringLiteral("PNG controls remained enabled during queued preview step"));
                        return;
                    }
                } else if (kind == QStringLiteral("preview-png")) {
                    state->phase = 55;
                    m_exportFrameButton->click();
                    if (!m_pendingPreviewPng || m_pngDialog) {
                        finish(QStringLiteral("preview PNG was not deferred until source confirmation"));
                        return;
                    }
                    const QString interrupt = action.value(QStringLiteral("interrupt")).toString();
                    if (interrupt == QStringLiteral("play")) {
                        state->phase = 56;
                        playVideo();
                    } else if (interrupt == QStringLiteral("replace")) {
                        state->phase = 56;
                        if (!loadVideoFile(plan.value(QStringLiteral("replacement")).toString())) {
                            finish(QStringLiteral("media replacement during preview was rejected"));
                        }
                    } else if (interrupt == QStringLiteral("focus")) {
                        state->phase = 56;
                        QEvent deactivate(QEvent::WindowDeactivate);
                        QApplication::sendEvent(this, &deactivate);
                    }
                } else {
                    state->phase = 53;
                }
                return;
            }
            if (kind == QStringLiteral("auto-forward") || kind == QStringLiteral("auto-backward")) {
                activateWindow();
                m_stopButton->setFocus();
                if (QApplication::activeWindow() != this) return;
                if (action.value(QStringLiteral("stopped")).toBool()) stopVideo();
                else if (m_playbackState != PlaybackTypes::PlayingState || m_position < 200) return;
                if (action.value(QStringLiteral("wait_index")).toBool()) {
                    state->deferredTimeIndex = std::exchange(m_frameIndex, FrameIndex{});
                    m_isBuildingFrameIndex = true;
                    updateFrameDisplays();
                }
                state->holdIdentities = {};
                state->holdKey = kind == QStringLiteral("auto-backward") ? Qt::Key_D : Qt::Key_F;
                state->holdClock.start();
                state->phase = 50;
                if (action.value(QStringLiteral("button")).toBool()) {
                    (state->holdKey == Qt::Key_D ? m_previousFrameButton : m_nextFrameButton)->click();
                } else if (action.value(QStringLiteral("frames")).toInt(1) > 1) {
                    heldKey(QEvent::KeyPress);
                } else {
                    key(state->holdKey);
                    if (action.value(QStringLiteral("rapid")).toBool()) {
                        key(state->holdKey);
                        key(state->holdKey == Qt::Key_D ? Qt::Key_F : Qt::Key_D);
                        key(state->holdKey, true);
                    }
                }
                return;
            }
            if (kind == QStringLiteral("focus-on") || kind == QStringLiteral("focus-off")
                || kind == QStringLiteral("fullscreen-on") || kind == QStringLiteral("fullscreen-off")
                || kind == QStringLiteral("display-escape") || kind == QStringLiteral("focus-compact")
                || kind == QStringLiteral("display-maximize") || overlayAction) {
                if (m_isFrameSeekPending) return;
                const bool playing = action.value(QStringLiteral("playing")).toBool();
                if (playing ? m_playbackState != PlaybackTypes::PlayingState
                            : !m_playerController->sourceFrameMatches(identity)) return;
                activateWindow();
                m_stopButton->setFocus();
                if (QApplication::activeWindow() != this) return;
                state->stepBefore = identity;
                state->displayVideoWindow = m_videoWidget->winId();
                state->displayVideoSize = m_videoWidget->size();
                state->displayVideoRect = QRect(m_videoWidget->mapTo(this, QPoint()), m_videoWidget->size());
                state->displayWasFocused = m_isFocusPlayback;
                state->displayPlaying = playing;
                state->displayPosition = m_position;
                state->displayExpectedFocus = m_isFocusPlayback;
                state->displayExpectedFullScreen = isFullScreen();
                state->displayExpectedControls = kind != QStringLiteral("overlay-hide") && !overlayIdle && !overlayWait;
                if (overlayAction && !m_isFocusPlayback) {
                    finish(QStringLiteral("overlay test requires focus playback"));
                    return;
                }
                if (overlayWait) {
                    if (m_playerControlsVisible || m_isBuildingFrameIndex) {
                        finish(QStringLiteral("wait notice test requires hidden controls and a ready index"));
                        return;
                    }
                    state->savedIndexProgress = m_lastIndexProgress;
                    const QString mode = action.value(QStringLiteral("wait_kind")).toString();
                    m_isBuildingFrameIndex = mode == QStringLiteral("time-index");
                    m_isFrameSeekPending = !m_isBuildingFrameIndex;
                    m_activeSeekUiFrameNumber = mode == QStringLiteral("seek") ? 120 : 0;
                    m_playerSourceIndexFrames = m_isFrameSeekPending ? 48 : 0;
                    m_lastIndexProgress = m_isBuildingFrameIndex ? 100 : m_lastIndexProgress;
                    state->expectedWaitText = m_isBuildingFrameIndex ? tr("正在建立时间索引 · 已解析 100 帧")
                        : (m_activeSeekUiFrameNumber > 0 ? tr("正在定位第 120 帧 · 播放器已索引 48 帧")
                                                        : tr("正在确认暂停画面 · 播放器已索引 48 帧"));
                    updatePlayerWaitNotice();
                    if (m_playerWaitNotice->isVisible()) {
                        finish(QStringLiteral("wait notice flashed before the display delay"));
                        return;
                    }
                } else if (overlayToggle) {
                    if (m_playerControls->isVisible() == state->displayExpectedControls) {
                        finish(QStringLiteral("Tab test did not start with the opposite controls state"));
                        return;
                    }
                    key(Qt::Key_Tab);
                    if (action.value(QStringLiteral("repeat_state")).toBool()) {
                        handlePlaybackStateChanged(m_playbackState);
                    }
                    if (m_playerControlsVisible != state->displayExpectedControls) {
                        finish(QStringLiteral("Tab did not change controls at dispatch: focus=%1 active=%2")
                            .arg(QApplication::focusWidget() ? QApplication::focusWidget()->objectName() : QString())
                            .arg(QApplication::activeWindow() == this));
                        return;
                    }
                } else if (overlayIdle || overlayDrag) {
                    if (!m_playerControlsVisible) {
                        finish(QStringLiteral("idle overlay test requires visible controls at the start"));
                        return;
                    }
                    if (overlayDrag) m_volumeSlider->setSliderDown(true);
                } else if (overlayMouse || overlayCursor) {
                    if (m_playerControls->isVisible()) {
                        finish(QStringLiteral("mouse wake test requires hidden controls"));
                        return;
                    }
                    const QPoint center = m_videoWidget->rect().center();
                    if (overlayCursor) {
                        trackPlayerCursor(m_playerStage->mapToGlobal(QPoint(-1, -1)));
                        if (m_playerControls->isVisible()) {
                            finish(QStringLiteral("cursor outside video woke the controls"));
                            return;
                        }
                        trackPlayerCursor(m_videoWidget->mapToGlobal(center));
                    } else {
                        QMouseEvent move(QEvent::MouseMove, center, m_videoWidget->mapToGlobal(center),
                            Qt::NoButton, Qt::NoButton, Qt::NoModifier);
                        QApplication::sendEvent(m_videoWidget, &move);
                    }
                } else if (overlayEdit) {
                    m_frameNumberEdit->setFocus();
                    key(Qt::Key_Tab);
                    if (m_frameNumberEdit->hasFocus()) {
                        finish(QStringLiteral("Tab did not navigate from the frame editor"));
                        return;
                    }
                } else if (kind == QStringLiteral("focus-on") || kind == QStringLiteral("focus-off")) {
                    state->displayExpectedFocus = kind == QStringLiteral("focus-on");
                    m_focusPlaybackButton->click();
                    if (kind == QStringLiteral("focus-off")) state->displayExpectedFullScreen = false;
                } else if (kind == QStringLiteral("fullscreen-on")) {
                    state->displayExpectedFocus = true;
                    state->displayExpectedFullScreen = true;
                    m_playbackFullScreenButton->click();
                } else if (kind == QStringLiteral("fullscreen-off")) {
                    state->displayExpectedFocus = m_focusBeforeFullScreen;
                    state->displayExpectedFullScreen = false;
                    if (action.value(QStringLiteral("button")).toBool()) m_playbackFullScreenButton->click();
                    else key(Qt::Key_F11);
                } else if (kind == QStringLiteral("display-escape")) {
                    state->displayExpectedFocus = isFullScreen() ? m_focusBeforeFullScreen : false;
                    state->displayExpectedFullScreen = false;
                    key(Qt::Key_Escape);
                } else if (kind == QStringLiteral("display-maximize")) {
                    showMaximized();
                } else {
                    resize(920, 600);
                }
#ifdef Q_OS_WIN
                if (!overlayAction && plan.value(QStringLiteral("capture_desktop")).toBool(true)
                    && plan.value(QStringLiteral("visual_topmost")).toBool()
                    && !SetWindowPos(reinterpret_cast<HWND>(winId()), HWND_TOPMOST, 0, 0, 0, 0,
                        SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER)) {
                    finish(QStringLiteral("cannot make the visual test window visible without activation"));
                    return;
                }
#endif
                state->holdClock.start();
                state->phase = 49;
                return;
            }
            if (kind == QStringLiteral("open-cancel") || kind == QStringLiteral("open-replace")) {
                if (m_isFrameSeekPending || !m_playerController->sourceFrameMatches(identity)) return;
                const bool replacing = kind == QStringLiteral("open-replace");
                const QString originalPath = m_currentVideoPath;
                const QString replacement = QFileInfo(plan.value(QStringLiteral("replacement")).toString()).absoluteFilePath();
                const quint64 generation = m_mediaGeneration;
                state->stepBefore = identity;
                state->displayVideoWindow = m_videoWidget->winId();
                state->displayExpectedFocus = m_isFocusPlayback;
                state->displayExpectedFullScreen = isFullScreen();
                if (!m_isFocusPlayback || m_playerControls->isVisible() != replacing) {
                    finish(QStringLiteral("open test requires a visible button or a hidden Ctrl+O entry"));
                    return;
                }
                activateWindow();
                if (QApplication::activeWindow() != this) return;
                bool dialogProtected = false;
                QTimer respond;
                respond.setSingleShot(true);
                connect(&respond, &QTimer::timeout, this, [&, this] {
                    auto *dialog = qobject_cast<QFileDialog *>(QApplication::activeModalWidget());
                    if (!dialog || dialog->objectName() != QStringLiteral("openVideoDialog")) return;
                    QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
                    QKeyEvent step(QEvent::KeyPress, Qt::Key_F, Qt::NoModifier);
                    QApplication::sendEvent(dialog, &step);
                    dialogProtected = m_isChoosingVideo && m_mediaGeneration == generation
                        && m_playerController->sourceFrameMatches(identity)
                        && m_pendingPausedStep == FrameStepDirection::None;
                    if (replacing) {
                        dialog->selectFile(replacement);
                        static_cast<QDialog *>(dialog)->accept();
                    } else {
                        QApplication::sendEvent(dialog, &escape);
                    }
                    if (dialog->isVisible()) dialog->reject();
                });
                respond.start(0);
                if (replacing) m_playerOpenButton->click();
                else key(Qt::Key_O, false, Qt::ControlModifier);
                if (!dialogProtected || m_isChoosingVideo || m_isFocusPlayback != state->displayExpectedFocus
                    || isFullScreen() != state->displayExpectedFullScreen
                    || m_videoWidget->winId() != state->displayVideoWindow
                    || (replacing ? m_currentVideoPath != replacement || m_mediaGeneration == generation
                        : m_currentVideoPath != originalPath || m_mediaGeneration != generation
                            || !m_playerController->sourceFrameMatches(identity))) {
                    finish(QStringLiteral("open dialog did not preserve the expected media or display state"));
                    return;
                }
                if (replacing) state->phase = 43;
                else record();
                return;
            }
            if (kind == QStringLiteral("drop-replace")) {
                const QString path = plan.value(QStringLiteral("replacement")).toString();
                const auto generation = m_mediaGeneration;
                const auto simulate = [](QWidget *target, const QList<QUrl> &urls) {
                    QMimeData mime;
                    mime.setUrls(urls);
                    const QPoint point = target->rect().center();
                    const auto actions = Qt::CopyAction | Qt::MoveAction;
                    QDragEnterEvent enter(point, actions, &mime, Qt::LeftButton, Qt::NoModifier);
                    QApplication::sendEvent(target, &enter);
                    if (!enter.isAccepted()) return false;
                    QDropEvent drop(point, actions, &mime, Qt::LeftButton, Qt::NoModifier);
                    QApplication::sendEvent(target, &drop);
                    return drop.isAccepted() && drop.dropAction() == Qt::CopyAction;
                };
                const QUrl url = QUrl::fromLocalFile(path);
                if (simulate(this, {url, url}) || simulate(this, {QUrl("https://example.invalid/test.mp4")})
                    || simulate(m_videoWidget, {QUrl::fromLocalFile(path + ".txt")})
                    || simulate(this, {QUrl::fromLocalFile(path + ".missing.mp4")})
                    || generation != m_mediaGeneration || !m_playerController->sourceFrameMatches(identity)) {
                    finish(QStringLiteral("invalid drop replaced media or changed frame"));
                    return;
                }
                state->stepBefore = identity;
                if (!simulate(action.value(QStringLiteral("window")).toBool() ? this : m_videoWidget, {url})
                    || m_currentVideoPath != QFileInfo(path).absoluteFilePath() || m_mediaGeneration != generation + 1) {
                    finish(QStringLiteral("video drop did not load exactly once"));
                    return;
                }
                state->phase = 43;
                return;
            }
            if (kind == QStringLiteral("replace")) {
                state->stepBefore = identity;
                if (!loadVideoFile(plan.value(QStringLiteral("replacement")).toString())) {
                    finish(QStringLiteral("step plan cannot replace media"));
                    return;
                }
                state->phase = 43;
                return;
            }
            const bool checkPixelPoints = kind == QStringLiteral("pixel-points");
            const bool rejectPixelGrid = kind == QStringLiteral("pixel-points-reject");
            const bool cancelPixelPoints = kind == QStringLiteral("pixel-points-cancel");
            if (checkPixelPoints || rejectPixelGrid || cancelPixelPoints) {
                if (state->phase == 57 || state->phase == 58) {
                    if (!exportIdle) return;
                    if (cancelPixelPoints) {
                        if (m_pixelPointDialog || m_pixelPointTicket) {
                            finish(QStringLiteral("a stale pixel-points dialog opened after a seek"));
                            return;
                        }
                        if (m_isFrameSeekPending || !m_playerController->sourceFrameMatches(identity)) return;
                        if (m_currentUiFrameNumber != state->stepTarget || identity == state->stepBefore) {
                            finish(QStringLiteral("pixel-points cancellation did not confirm the new frame"));
                            return;
                        }
                        record();
                        return;
                    }
                    auto *dialog = m_pixelPointDialog;
                    if (!dialog || QApplication::activeModalWidget() != dialog
                        || identity != state->stepBefore || !m_playerController->sourceFrameMatches(identity)
                        || m_videoWidget->winId() != state->displayVideoWindow
                        || isFullScreen() != state->displayExpectedFullScreen) {
                        finish(QStringLiteral("pixel-points did not open the original frame: ") + m_statusLabel->text());
                        return;
                    }
                    const bool canvasFullScreen = action.value(QStringLiteral("canvas_fullscreen")).toBool();
                    if (canvasFullScreen && state->phase == 57) {
                        auto *fullScreenButton = dialog->findChild<QToolButton *>(QStringLiteral("pixelPointFullScreen"));
                        if (!fullScreenButton) {
                            finish(QStringLiteral("pixel-points fullscreen button is missing"));
                            return;
                        }
                        state->phase = 58;
                        fullScreenButton->click();
                        return;
                    }
                    if (canvasFullScreen && (!dialog->isFullScreen() || !dialog->screen()
                        || dialog->size() != dialog->screen()->geometry().size())) {
                        finish(QStringLiteral("pixel-points dialog did not fill the display"));
                        return;
                    }
                    auto *view = dialog->findChild<QGraphicsView *>(QStringLiteral("pixelPointView"));
                    auto *output = dialog->findChild<QPlainTextEdit *>(QStringLiteral("pixelPointOutput"));
                    const QSize expectedSize(action.value(QStringLiteral("width")).toInt(),
                        action.value(QStringLiteral("height")).toInt());
                    if (!view || !output || expectedSize.isEmpty()
                        || view->sceneRect().size().toSize() != expectedSize) {
                        finish(QStringLiteral("pixel-points canvas was not the expected source size"));
                        return;
                    }
                    const QSize half = expectedSize / 2;
                    const QPointF samples[] = {{0.5, 0.5}, {half.width() + 0.5, half.height() + 0.5}};
                    for (const QPointF &point : samples) {
                        const QPointF position = view->viewportTransform().map(point);
                        const QPointF global = view->viewport()->mapToGlobal(position);
                        QMouseEvent click(QEvent::MouseButtonPress, position, global,
                            Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
                        QApplication::sendEvent(view->viewport(), &click);
                    }
                    const QString expected = QStringLiteral("[\"0,0\",\"%1,%2\"]").arg(half.width()).arg(half.height());
                    if (output->toPlainText() != expected) {
                        finish(QStringLiteral("pixel-points returned incorrect source coordinates"));
                        return;
                    }
                    const QString screenshot = action.value(QStringLiteral("screenshot")).toString();
                    if (!screenshot.isEmpty() && !dialog->grab().save(screenshot)) {
                        finish(QStringLiteral("could not capture pixel-points dialog"));
                        return;
                    }
                    state->stepChecks.append(QJsonObject{{QStringLiteral("kind"), QStringLiteral("pixel-points-result")},
                        {QStringLiteral("width"), expectedSize.width()}, {QStringLiteral("height"), expectedSize.height()},
                        {QStringLiteral("coordinates"), QJsonDocument::fromJson(expected.toUtf8()).array()},
                        {QStringLiteral("canvas_fullscreen"), dialog->isFullScreen()},
                        {QStringLiteral("player_fullscreen"), isFullScreen()},
                        {QStringLiteral("screenshot"), screenshot}});
                    dialog->reject();
                    if (m_pixelPointDialog || !m_playerController->sourceFrameMatches(identity)
                        || isFullScreen() != state->displayExpectedFullScreen) {
                        finish(QStringLiteral("closing pixel-points changed the paused frame"));
                        return;
                    }
                    record();
                    return;
                }
                if (m_isFrameSeekPending || !m_playerController->sourceFrameMatches(identity)) return;
                activateWindow();
                if (QApplication::activeWindow() != this) return;
                if (!m_pixelPointButton->isEnabled()) {
                    finish(QStringLiteral("pixel-points button disabled for the confirmed frame"));
                    return;
                }
                state->stepBefore = identity;
                state->displayVideoWindow = m_videoWidget->winId();
                state->displayExpectedFullScreen = isFullScreen();
                m_pixelPointButton->click();
                if (rejectPixelGrid) {
                    if (m_pixelPointTicket || m_pixelPointDialog || m_playerController->isSourceFrameImagePending()
                        || !m_statusLabel->text().startsWith(tr("无法确认源像素网格"))) {
                        finish(QStringLiteral("pixel-points accepted a transformed pixel grid"));
                        return;
                    }
                    record();
                    return;
                }
                if (!m_pixelPointTicket || !m_playerController->isSourceFrameImagePending()
                    || m_exportFrameButton->isEnabled()) {
                    finish(QStringLiteral("pixel-points did not reserve the shared frame capture"));
                    return;
                }
                state->phase = 57;
                if (cancelPixelPoints) {
                    if (action.value(QStringLiteral("interrupt")).toString() == QStringLiteral("replace")) {
                        if (!loadVideoFile(plan.value(QStringLiteral("replacement")).toString())) {
                            finish(QStringLiteral("cannot replace media during pixel-points capture"));
                            return;
                        }
                        state->holdClock.start();
                        state->phase = 43;
                    } else {
                        state->stepTarget = m_currentUiFrameNumber + 1;
                        seekToUiFrame(state->stepTarget);
                        if (!m_isFrameSeekPending) finish(QStringLiteral("cannot seek during pixel-points capture"));
                    }
                }
                return;
            }
            if (kind == QStringLiteral("space-modal")) {
                if (m_playbackState != PlaybackTypes::PlayingState) return;
                bool protectedPlayback = false;
                QDialog dialog(this);
                dialog.installEventFilter(this);
                QTimer::singleShot(0, &dialog, [this, &dialog, &protectedPlayback]() {
                    QKeyEvent press(QEvent::KeyPress, Qt::Key_Space, Qt::NoModifier);
                    QKeyEvent release(QEvent::KeyRelease, Qt::Key_Space, Qt::NoModifier);
                    QApplication::sendEvent(&dialog, &press);
                    QApplication::sendEvent(&dialog, &release);
                    protectedPlayback = QApplication::activeModalWidget() == &dialog
                        && m_playbackState == PlaybackTypes::PlayingState;
                    dialog.accept();
                });
                dialog.exec();
                if (!protectedPlayback) {
                    finish(QStringLiteral("space affected playback during modal dialog"));
                    return;
                }
                record();
                return;
            }
            if (kind == QStringLiteral("play") || kind == QStringLiteral("play-waiting")
                || kind == QStringLiteral("space-play")) {
                if (kind == QStringLiteral("play-waiting")) {
                    seekToUiFrame(m_frameIndex.frameTimesUs.size());
                    if (!m_isFrameSeekPending || !m_playButton->isEnabled()) {
                        finish(QStringLiteral("ordinary playback blocked by index wait"));
                        return;
                    }
                    m_playButton->click();
                } else if (kind == QStringLiteral("space-play")) {
                    activateWindow();
                    if (QApplication::activeWindow() != this) return;
                    if (action.value(QStringLiteral("frame_editor_focus")).toBool()) {
                        m_frameNumberEdit->setFocus();
                    } else {
                        m_stopButton->setFocus();
                    }
                    key(Qt::Key_Space);
                    key(Qt::Key_Space, true);
                } else {
                    playVideo();
                }
                if (!m_playerController->confirmedSourceFrame().isEmpty()
                    || m_exportFrameButton->isEnabled()
                    || stepFrameByDirection(FrameStepDirection::Forward)) {
                    finish(QStringLiteral("playback retained exact step or save identity"));
                    return;
                }
                record();
                return;
            }
            if (kind == QStringLiteral("pause") || kind == QStringLiteral("space-pause")) {
                if (m_playbackState != PlaybackTypes::PlayingState) return;
                if (kind == QStringLiteral("space-pause")) {
                    activateWindow();
                    if (QApplication::activeWindow() != this) return;
                    if (action.value(QStringLiteral("frame_editor_focus")).toBool()) {
                        m_frameNumberEdit->setFocus();
                    } else {
                        m_stopButton->setFocus();
                    }
                    key(Qt::Key_Space);
                    key(Qt::Key_Space, true);
                } else {
                    pauseVideo();
                }
                state->phase = 44;
                return;
            }
            if (kind == QStringLiteral("save")) {
                state->identities.append(identity);
                if (!startIndexedPng(pngDirectory.filePath(action.value(QStringLiteral("name")).toString()),
                                     identity, false)) {
                    finish(QStringLiteral("cannot save stepped frame"));
                    return;
                }
                state->phase = 42;
                return;
            }
            if (kind != QStringLiteral("seek") && !m_playerController->sourceFrameMatches(identity)) {
                finish(QStringLiteral("step action lacks confirmed starting identity"));
                return;
            }
            activateWindow();
            if (action.value(QStringLiteral("frame_editor_focus")).toBool()) {
                m_frameNumberEdit->setFocus();
            } else {
                m_stopButton->setFocus();
            }
            if (QApplication::activeWindow() != this) return;
            if (kind == QStringLiteral("space-input")) {
                const QString originalText = m_transcodeOutputEdit->text();
                const PlaybackTypes::PlaybackState originalState = m_playbackState;
                m_transcodeOutputEdit->setReadOnly(false);
                m_transcodeOutputEdit->setText(QStringLiteral("ab"));
                m_transcodeOutputEdit->setCursorPosition(1);
                m_transcodeOutputEdit->setFocus();
                QKeyEvent press(QEvent::KeyPress, Qt::Key_Space, Qt::NoModifier, QStringLiteral(" "));
                QKeyEvent release(QEvent::KeyRelease, Qt::Key_Space, Qt::NoModifier);
                QApplication::sendEvent(m_transcodeOutputEdit, &press);
                QApplication::sendEvent(m_transcodeOutputEdit, &release);
                const bool accepted = m_transcodeOutputEdit->text() == QStringLiteral("a b")
                    && m_playbackState == originalState
                    && m_playerController->confirmedSourceFrame() == identity;
                m_transcodeOutputEdit->setText(originalText);
                m_transcodeOutputEdit->setReadOnly(true);
                m_stopButton->setFocus();
                if (!accepted) {
                    finish(QStringLiteral("space consumed editable input or toggled playback"));
                    return;
                }
                record();
                return;
            }
            if (kind == QStringLiteral("redraw")) {
                state->stepBefore = identity;
                state->redrawSize = size();
                state->redrawRestored = false;
                state->holdClock.start();
                state->phase = 48;
                resize(state->redrawSize + QSize(2, 2));
                return;
            }
            if (kind == QStringLiteral("hold-forward") || kind == QStringLiteral("hold-backward")) {
                state->stepBefore = identity;
                state->holdKey = kind == QStringLiteral("hold-backward") ? Qt::Key_D : Qt::Key_F;
                state->holdIdentities = {};
                state->holdClock.start();
                state->phase = 45;
                heldKey(QEvent::KeyPress);
                if (!m_isFrameSeekPending || !m_frameStepHoldTimer->isActive()
                    || m_isFrameStepContinuous || m_queuedSeekUiFrameNumber != 0) {
                    finish(QStringLiteral("held key did not immediately submit a single step"));
                    return;
                }
                if (action.value(QStringLiteral("release_pending")).toBool()) {
                    heldKey(QEvent::KeyRelease);
                    state->holdQuietClock.start();
                    state->phase = 46;
                }
                return;
            }
            if (kind == QStringLiteral("reject-back") || kind == QStringLiteral("reject-forward")) {
                const bool backward = kind == QStringLiteral("reject-back");
                QPushButton *button = backward ? m_previousFrameButton : m_nextFrameButton;
                if (button->isEnabled() || stepFrameByDirection(backward
                        ? FrameStepDirection::Backward : FrameStepDirection::Forward)) {
                    finish(QStringLiteral("boundary step was accepted"));
                    return;
                }
                button->click();
                key(backward ? Qt::Key_D : Qt::Key_F);
                if (m_isFrameSeekPending || m_playerController->confirmedSourceFrame() != identity
                    || m_frameStepHoldTimer->isActive()) {
                    finish(QStringLiteral("boundary key changed confirmed frame"));
                    return;
                }
                record();
                return;
            }
            state->stepBefore = identity;
            const qint64 ordinal = identity.value(QStringLiteral("source-ordinal")).toInteger(-1);
            const qint64 savedPosition = m_position;
            const bool checkAppearance = action.value(QStringLiteral("check_appearance")).toBool();
            const auto stepAppearance = [this] {
                QMap<QString, QImage> images;
                const QImage panel = m_playerControls->grab().toImage();
                const qreal scale = panel.devicePixelRatio();
                for (QWidget *widget : QList<QWidget *>{m_previousFrameButton, m_nextFrameButton,
                         m_progressSlider, m_pixelPointButton, m_playerPngButton, m_framePositionLabel,
                         m_statusLabel, m_exportFrameButton, m_sequenceStartEdit, m_exportAllButton}) {
                    if (!widget->isVisible()) continue;
                    if (widget->parentWidget() == m_playerControls) {
                        images.insert(widget->objectName(), panel.copy(QRect(widget->pos() * scale, widget->size() * scale)));
                    } else {
                        const auto surface = widget->parentWidget()->grab().toImage();
                        images.insert(widget->objectName(), surface.copy(QRect(widget->pos() * scale, widget->size() * scale)));
                    }
                }
                return images;
            };
            if (action.value(QStringLiteral("expand_export")).toBool() && !m_exportSection->isChecked()) {
                m_exportSection->click();
                return;
            }
            if (checkAppearance && m_exportSection->isChecked()
                && m_toolsPanel->widget()->height() < m_toolsPanel->widget()->minimumSizeHint().height()) return;
            if (checkAppearance && m_exportAllButton->isVisible()
                && m_sequenceEndEdit->geometry().intersects(m_exportAllButton->geometry())) {
                finish(QStringLiteral("expanded export controls overlap"));
                return;
            }
            const auto beforeStep = checkAppearance ? stepAppearance() : QMap<QString, QImage>();
            const auto beforeTime = m_timeLabel->text();
            const int beforeValue = m_progressSlider->value();
            m_position = 0;
            if (kind == QStringLiteral("seek")) {
                const qint64 uiFrame = action.value(QStringLiteral("ui_frame")).toInteger(-1) == -1
                    ? m_frameIndex.frameTimesUs.size()
                    : action.value(QStringLiteral("ui_frame")).toInteger();
                state->stepTarget = uiFrame - 1;
                m_frameNumberEdit->setText(QString::number(uiFrame));
                m_seekFrameButton->click();
            } else if (kind == QStringLiteral("next-button") || kind == QStringLiteral("previous-button")) {
                const bool backward = kind == QStringLiteral("previous-button");
                state->stepTarget = ordinal + (backward ? -1 : 1);
                (backward ? m_previousFrameButton : m_nextFrameButton)->click();
            } else if (kind == QStringLiteral("key-forward") || kind == QStringLiteral("key-backward")) {
                const bool backward = kind == QStringLiteral("key-backward");
                state->stepTarget = ordinal + (backward ? -1 : 1);
                key(backward ? Qt::Key_D : Qt::Key_F);
            } else if (kind == QStringLiteral("seek-deactivate")) {
                state->stepTarget = action.value(QStringLiteral("ui_frame")).toInteger(50) - 1;
                m_frameNumberEdit->setText(QString::number(state->stepTarget + 1));
                m_seekFrameButton->click();
                QEvent deactivate(QEvent::WindowDeactivate);
                QApplication::sendEvent(this, &deactivate);
            } else {
                finish(QStringLiteral("unknown indexed step action"));
                return;
            }
            m_position = savedPosition;
            if (checkAppearance) {
                handlePositionChanged(savedPosition + 1500);
                handlePositionChanged(qMax<qint64>(0, savedPosition - 1000));
                const auto during = stepAppearance();
                QStringList changed;
                for (auto it = beforeStep.cbegin(); it != beforeStep.cend(); ++it) {
                    if (it.value() != during.value(it.key())) changed.append(it.key());
                }
                if (beforeTime != m_timeLabel->text() || beforeValue != m_progressSlider->value())
                    changed.append(QStringLiteral("intermediate-position"));
                if (!changed.isEmpty() || m_progressSlider->isEnabled()
                    || m_playerPngButton->isEnabled() || m_pixelPointButton->isEnabled()) {
                    finish(QStringLiteral("step changed pixels: %1; active controls: %2 %3 %4")
                        .arg(changed.join(',')).arg(m_progressSlider->isEnabled())
                        .arg(m_playerPngButton->isEnabled()).arg(m_pixelPointButton->isEnabled()));
                    return;
                }
                if (action.value(QStringLiteral("expire_step")).toBool()) {
                    m_stepPresentationTimer->stop();
                    QMetaObject::invokeMethod(m_stepPresentationTimer, "timeout", Qt::DirectConnection);
                    handlePositionChanged(savedPosition + 2000);
                    auto delayed = stepAppearance();
                    delayed.remove(m_statusLabel->objectName());
                    auto expected = beforeStep;
                    expected.remove(m_statusLabel->objectName());
                    if (delayed != expected || beforeTime != m_timeLabel->text()
                        || (!m_statusLabel->text().startsWith(tr("正在确认第"))
                            && !m_statusLabel->text().startsWith(tr("等待第")))
                        || m_playerPngButton->isEnabled() || m_stepPresentationTimer->isActive()) {
                        finish(QStringLiteral("slow step did not expose the pending state"));
                        return;
                    }
                }
            }
            if (!m_isFrameSeekPending || m_activeSeekUiFrameNumber != state->stepTarget + 1
                || m_currentUiFrameNumber != 0 || m_previousFrameButton->isEnabled()
                || m_nextFrameButton->isEnabled() || m_exportFrameButton->isEnabled()
                || stepFrameByDirection(FrameStepDirection::Forward)) {
                finish(QStringLiteral("step submitted without gating pending identity"));
                return;
            }
            m_nextFrameButton->click();
            m_previousFrameButton->click();
            key(Qt::Key_F, true);
            key(Qt::Key_D);
            if (!m_isFrameSeekPending || m_activeSeekUiFrameNumber != state->stepTarget + 1
                || m_queuedSeekUiFrameNumber != 0 || m_frameStepHoldTimer->isActive()) {
                finish(QStringLiteral("busy repeated input changed pending target"));
                return;
            }
            state->phase = 41;
            return;
        }
        const auto openDialog = [this, state, finish]() {
            if (!m_exportFrameButton->isEnabled()) {
                finish(QStringLiteral("dialog export control is disabled"));
                return false;
            }
            m_exportFrameButton->click();
            if (!m_pngDialog || !m_pngDialog->testOption(QFileDialog::DontUseNativeDialog)
                || m_pngDialog->defaultSuffix() != QStringLiteral("png")
                || m_pngDialog->acceptMode() != QFileDialog::AcceptSave
                || m_exportFrameButton->isEnabled()) {
                finish(QStringLiteral("Qt PNG save dialog was not configured or gated"));
                return false;
            }
            state->dialogChecks.append(QStringLiteral("opened"));
            return true;
        };
        const auto selectDialogPath = [this, finish](const QString &path) {
            auto *nameEdit = m_pngDialog
                ? m_pngDialog->findChild<QLineEdit *>(QStringLiteral("fileNameEdit")) : nullptr;
            if (!nameEdit) {
                finish(QStringLiteral("Qt save dialog filename editor missing"));
                return false;
            }
            nameEdit->setFocus();
            nameEdit->selectAll();
            nameEdit->insert(path);
            const QString expectedPath = QFileInfo(path).suffix().isEmpty()
                ? path + QStringLiteral(".png") : path;
            const QStringList selected = m_pngDialog->selectedFiles();
            if (selected.size() != 1 || QDir::cleanPath(selected.first()).compare(
                    QDir::cleanPath(expectedPath), Qt::CaseInsensitive) != 0) {
                finish(QStringLiteral("Qt filename editor did not select expected PNG path"));
                return false;
            }
            return true;
        };
        if (dialogMode && state->phase >= 20) {
            if (state->phase == 20) {
                if (!m_pngDialog || !m_pngDialog->isVisible()
                    || !m_playerController->sourceFrameMatches(identity)) {
                    finish(QStringLiteral("opening save dialog invalidated confirmed frame"));
                    return;
                }
                auto *buttons = m_pngDialog->findChild<QDialogButtonBox *>();
                QPushButton *cancel = buttons ? buttons->button(QDialogButtonBox::Cancel) : nullptr;
                if (!cancel) {
                    finish(QStringLiteral("Qt save dialog Cancel control missing"));
                    return;
                }
                cancel->click();
                state->phase = 21;
            } else if (state->phase == 21) {
                if (m_pngDialog || m_isExporting || m_pngEncoding
                    || m_playerController->isSourceFrameImagePending()
                    || !m_exportFrameButton->isEnabled()
                    || !m_playerController->sourceFrameMatches(identity)) {
                    finish(QStringLiteral("dialog cancel did not preserve confirmed frame"));
                    return;
                }
                state->dialogChecks.append(QStringLiteral("cancel-preserved-identity"));
                if (openDialog()) state->phase = 22;
            } else if (state->phase == 22) {
                if (!m_pngDialog || !m_pngDialog->isVisible()) {
                    finish(QStringLiteral("save dialog disappeared before file selection"));
                    return;
                }
                const QString path = pngDirectory.filePath(QStringLiteral("dialog-selected"));
                if (!selectDialogPath(path)) return;
                auto *buttons = m_pngDialog->findChild<QDialogButtonBox *>();
                QPushButton *save = buttons ? buttons->button(QDialogButtonBox::Save) : nullptr;
                if (!save || !save->isEnabled()) {
                    finish(QStringLiteral("Qt save dialog Save control unavailable"));
                    return;
                }
                save->click();
                state->phase = 23;
            } else if (state->phase == 23 && exportIdle) {
                if (m_pngDialog || !validatePng(QStringLiteral("dialog-selected.png"))) {
                    finish(QStringLiteral("dialog selected path or PNG identity mismatch"));
                    return;
                }
                state->dialogChecks.append(QStringLiteral("save-added-png-suffix"));
                if (openDialog()) state->phase = 24;
            } else if (state->phase == 24) {
                if (!m_pngDialog || !m_pngDialog->isVisible()) {
                    finish(QStringLiteral("dialog unavailable before playback invalidation"));
                    return;
                }
                if (!selectDialogPath(pngDirectory.filePath(QStringLiteral("dialog-played.png")))) return;
                playVideo();
                state->phase = 25;
            } else if (state->phase == 25) {
                if (m_pngDialog || !identity.isEmpty() || !m_pngExpected.isEmpty()
                    || m_isExporting || m_exportFrameButton->isEnabled()
                    || QFileInfo::exists(pngDirectory.filePath(QStringLiteral("dialog-played.png")))) {
                    finish(QStringLiteral("playback retained save-dialog state or wrote output"));
                    return;
                }
                state->dialogChecks.append(QStringLiteral("play-closed-dialog-without-write"));
                locate();
                state->phase = 26;
            } else if (state->phase == 26 && m_playerController->sourceFrameMatches(identity)
                       && !m_isFrameSeekPending) {
                if (openDialog()) state->phase = 27;
            } else if (state->phase == 27) {
                if (!m_pngDialog || !m_pngDialog->isVisible()) {
                    finish(QStringLiteral("dialog unavailable before media replacement"));
                    return;
                }
                if (!selectDialogPath(pngDirectory.filePath(QStringLiteral("dialog-replaced.png")))) return;
                if (!loadVideoFile(plan.value(QStringLiteral("replacement")).toString())) {
                    finish(QStringLiteral("dialog replacement media load rejected"));
                    return;
                }
                state->phase = 28;
            } else if (state->phase == 28 && ready) {
                if (m_pngDialog || !identity.isEmpty() || !m_pngExpected.isEmpty()
                    || m_isExporting || m_exportFrameButton->isEnabled()
                    || QFileInfo::exists(pngDirectory.filePath(QStringLiteral("dialog-replaced.png")))) {
                    finish(QStringLiteral("replacement retained save-dialog state or wrote output"));
                    return;
                }
                state->dialogChecks.append(QStringLiteral("replacement-closed-dialog-without-write"));
                finish(QString());
            }
            return;
        }
        if ((state->phase == 0 || state->phase == 4) && ready) {
            if (state->phase == 0 && plan.value(QStringLiteral("initial_pause")).toBool()) {
                if (m_isFrameSeekPending || !m_playerController->sourceFrameMatches(identity)) return;
            } else {
                locate();
            }
            ++state->phase;
        } else if ((state->phase == 1 || state->phase == 3 || state->phase == 5)
                   && identity.value(QStringLiteral("valid")).toBool()
                   && !m_isFrameSeekPending) {
            if (identity.value(QStringLiteral("source-ordinal")).toInteger(-1) != target - 1
                || m_currentUiFrameNumber != target
                || (state->phase == 5
                    && identity.value(QStringLiteral("file-id")).toInteger() == state->originalFile)) {
                finish(QStringLiteral("UI frame conversion or file binding mismatch"));
                return;
            }
            state->identities.append(identity);
            if (stepMode) {
                state->phase = 40;
                return;
            }
            if (dialogMode) {
                state->originalFile = identity.value(QStringLiteral("file-id")).toInteger();
                if (openDialog()) state->phase = 20;
                return;
            }
            if (state->phase == 1) {
                state->originalFile = identity.value(QStringLiteral("file-id")).toInteger();
                if (!m_playerController->locateIndexedSourceFrame(0)) {
                    finish(QStringLiteral("cannot submit cancellable source-frame request"));
                    return;
                }
                resetFrameSeekRequest();
                state->phase = 2;
            } else if (state->phase == 3) {
                if (pngMode) {
                    if (!startIndexedPng(pngDirectory.filePath(QStringLiteral("cfr.png")), identity, false)) {
                        finish(QStringLiteral("cannot submit CFR PNG"));
                        return;
                    }
                    state->phase = 6;
                    return;
                }
                if (!loadVideoFile(plan.value(QStringLiteral("replacement")).toString())) {
                    finish(QStringLiteral("cannot load replacement"));
                    return;
                }
                if (!m_playerController->confirmedSourceFrame().isEmpty()) {
                    finish(QStringLiteral("replacement retained old identity"));
                    return;
                }
                state->phase = 4;
            } else {
                if (pngMode) {
                    if (!startIndexedPng(pngDirectory.filePath(QStringLiteral("vfr.png")), identity, false)) {
                        finish(QStringLiteral("cannot submit VFR PNG"));
                        return;
                    }
                    state->phase = 15;
                    return;
                }
                finish(QString());
            }
        } else if (state->phase == 2) {
            if (!identity.isEmpty() || m_currentUiFrameNumber != 0) {
                finish(QStringLiteral("cancelled source-frame identity returned"));
                return;
            }
            if (++state->invalidSamples == 8) {
                locate();
                state->phase = 3;
            }
        } else if (state->phase == 6 && exportIdle) {
            if (!validatePng(QStringLiteral("cfr.png"))
                || startIndexedPng(pngDirectory.filePath(QStringLiteral("cfr.png")), identity, false)) {
                finish(QStringLiteral("CFR PNG identity or overwrite protection failed"));
                return;
            }
            state->pngChecks.append(QJsonObject{{QStringLiteral("kind"), QStringLiteral("overwrite-rejected")}});
            if (!startIndexedPng(pngDirectory.filePath(QStringLiteral("early-cancel.png")), identity, false)) {
                finish(QStringLiteral("cannot submit early-cancel PNG"));
                return;
            }
            m_cancelExportButton->click();
            state->phase = 16;
        } else if (state->phase == 16 && exportIdle) {
            if (!absentPng(QStringLiteral("early-cancel.png"))
                || !startIndexedPng(pngDirectory.filePath(QStringLiteral("cancelled.png")), identity, false)) {
                finish(QStringLiteral("early cancellation failed"));
                return;
            }
            state->phase = 7;
        } else if (state->phase == 8 && exportIdle) {
            if (!absentPng(QStringLiteral("cancelled.png"))) {
                finish(QStringLiteral("cancelled PNG was written"));
                return;
            }
            locate();
            state->phase = 9;
        } else if ((state->phase == 9 || state->phase == 12)
                   && m_playerController->sourceFrameMatches(identity) && !m_isFrameSeekPending) {
            const QString name = state->phase == 9 ? QStringLiteral("played.png") : QStringLiteral("replaced.png");
            if (!startIndexedPng(pngDirectory.filePath(name), identity, false)) {
                finish(QStringLiteral("cannot submit invalidated PNG"));
                return;
            }
            state->phase = state->phase == 9 ? 10 : 13;
        } else if (state->phase == 11 && exportIdle) {
            if (!absentPng(QStringLiteral("played.png")) || !identity.isEmpty()
                || m_exportFrameButton->isEnabled()) {
                finish(QStringLiteral("playback retained old PNG identity"));
                return;
            }
            pauseVideo();
            locate();
            state->phase = 12;
        } else if (state->phase == 14 && exportIdle && ready) {
            if (!absentPng(QStringLiteral("replaced.png")) || !identity.isEmpty()) {
                finish(QStringLiteral("replacement retained old PNG identity"));
                return;
            }
            state->phase = 4;
        } else if (state->phase == 15 && exportIdle) {
            finish(validatePng(QStringLiteral("vfr.png")) ? QString()
                : QStringLiteral("VFR PNG metadata mismatch"));
        }
    });
    QTimer::singleShot(0, this, [this, plan, timer, finish]() {
        m_playerController->setMuted(true);
        if (plan.value(QStringLiteral("ui_frame")).toInteger() < 1
            || plan.value(QStringLiteral("replacement_ui_frame")).toInteger() < 1
            || !loadVideoFile(plan.value(QStringLiteral("source")).toString())) {
            finish(QStringLiteral("invalid wiring plan"));
            return;
        }
        timer->start();
    });
#endif
}

#ifdef VIDEOMAGIC_LIBMPV_INDEXED
void MainWindow::setupPixelPointTool()
{
    connect(m_playerController, &VideoPlayerController::sourceFrameImageFinished,
            this, [this](quint64 ticket, const QImage &image, const QJsonObject &expected,
                         const QJsonObject &after, int error) {
        if (!m_pixelPointTicket || ticket != m_pixelPointTicket) return;
        m_pixelPointTicket = 0;
        if (m_isChoosingVideo || QApplication::activeModalWidget() || QApplication::activePopupWidget()
            || error < 0 || image.isNull() || expected != after || hasIndexedFileChanged()
            || !m_playerController->sourceFrameMatches(expected)) {
            setStatusText(tr("当前画面已变化，未打开标点窗口。"));
        } else if (image.size() != m_pixelPointSourceSize
                   || m_playerController->sourceFramePixelSize() != m_pixelPointSourceSize) {
            setStatusText(tr("抓帧像素与源视频不一致，无法标点。"));
        } else {
            const qint64 frameNumber = expected.value(QStringLiteral("source-ordinal")).toInteger() + 1;
            auto *dialog = new PixelPointDialog(image, frameNumber, this);
            dialog->setAttribute(Qt::WA_DeleteOnClose);
            m_pixelPointDialog = dialog;
            connect(dialog, &QDialog::finished, this, [this] {
                m_pixelPointDialog = nullptr;
                updateExportControls();
            });
            dialog->open();
        }
        updateExportControls();
    });
}

void MainWindow::openPixelPointTool()
{
    updateExportControls();
    if (!m_pixelPointButton->isEnabled() || hasIndexedFileChanged()) return;
    m_pixelPointSourceSize = m_playerController->sourceFramePixelSize();
    if (m_pixelPointSourceSize.isEmpty()) {
        setStatusText(tr("无法确认源像素网格，不支持旋转、裁剪或非方形像素的画面。"));
        return;
    }
    m_pixelPointTicket = m_playerController->requestSourceFrameImage(m_playerController->confirmedSourceFrame());
    if (!m_pixelPointTicket) setStatusText(tr("无法读取当前帧，请在暂停后重试。"));
    updateExportControls();
}
#endif

void MainWindow::setupIndexedPngExport()
{
#ifdef VIDEOMAGIC_LIBMPV_INDEXED
    m_pngEncoder = new QFutureWatcher<QByteArray>(this);
    connect(m_pngEncoder, &QFutureWatcher<QByteArray>::finished,
            this, &MainWindow::finishIndexedPng);
    connect(m_playerController, &VideoPlayerController::sourceFrameIdentityChanged,
            this, [this](const QJsonObject &identity) {
        if (!m_pngExpected.isEmpty() && identity != m_pngExpected) cancelIndexedPng();
    });
    connect(m_playerController, &VideoPlayerController::sourceFrameImageFinished,
            this, [this](quint64 ticket, const QImage &image, const QJsonObject &expected,
                         const QJsonObject &after, int error) {
        if (!m_pngTicket || ticket != m_pngTicket) {
            const quint64 generation = std::exchange(m_pausedRestoreGenerationAfterCapture, 0);
            if (generation != 0 && generation == m_mediaGeneration) restorePausedSourceFrame();
            updateExportControls();
            return;
        }
        m_pngTicket = 0;
        if (error < 0 || image.isNull() || expected != m_pngExpected || after != expected
            || !m_playerController->sourceFrameMatches(expected)) {
            cancelIndexedPng();
            setExportStatus(tr("截图已失效，未保存。"));
            return;
        }
        m_pngEncoding = true;
        m_pngEncodeEpoch = m_pngEpoch;
        const QString sourcePath = m_activeExportVideoPath;
        setExportStatus(tr("正在编码 PNG…"));
        m_pngEncoder->setFuture(QtConcurrent::run([image, expected, sourcePath]() {
            QImage tagged = image;
            tagged.setText(QStringLiteral("VideoMagic.Identity"),
                QString::fromUtf8(QJsonDocument(expected).toJson(QJsonDocument::Compact)));
            tagged.setText(QStringLiteral("VideoMagic.SourcePath"), sourcePath);
            tagged.setText(QStringLiteral("VideoMagic.UiFrame"),
                QString::number(expected.value(QStringLiteral("source-ordinal")).toInteger() + 1));
            QByteArray bytes;
            QBuffer buffer(&bytes);
            if (!buffer.open(QIODevice::WriteOnly) || !tagged.save(&buffer, "PNG")) {
                return QByteArray();
            }
            return bytes;
        }));
        updateExportControls();
    });
#endif
}

void MainWindow::exportIndexedPng()
{
#ifdef VIDEOMAGIC_LIBMPV_INDEXED
    updateExportControls();
    if (!m_exportFrameButton->isEnabled() || m_pngDialog) return;
    if (canRequestPreviewPng()) {
        m_pendingPreviewPng = true;
        restorePausedSourceFrame();
        if (m_pendingPreviewPng && !m_isFrameSeekPending) setStatusText(tr("等待确认画面后保存 PNG"));
        updateExportControls();
        return;
    }
    const QJsonObject expected = m_playerController->confirmedSourceFrame();
    if (!m_playerController->sourceFrameMatches(expected) || hasIndexedFileChanged()) return;
    m_pngExpected = expected;
    auto *dialog = new QFileDialog(this);
#ifdef VIDEOMAGIC_PLAYBACK_DIAGNOSTICS
    if (QCoreApplication::arguments().contains(QStringLiteral("--verify-png-dialog"))) {
        dialog->setOption(QFileDialog::DontUseNativeDialog);
    }
#endif
    dialog->setWindowTitle(tr("保存已确认帧"));
    dialog->setDirectory(QFileInfo(defaultExportPath(m_currentUiFrameNumber)).absolutePath());
    dialog->selectFile(defaultExportPath(m_currentUiFrameNumber));
    dialog->setNameFilter(tr("PNG 图片 (*.png)"));
    m_pngDialog = dialog;
    dialog->setAcceptMode(QFileDialog::AcceptSave);
    dialog->setFileMode(QFileDialog::AnyFile);
    dialog->setDefaultSuffix(QStringLiteral("png"));
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    connect(dialog, &QFileDialog::accepted, this, [this, dialog, expected]() {
        const QStringList files = dialog->selectedFiles();
        m_pngDialog = nullptr;
        m_pngExpected = {};
        if (!files.isEmpty()) {
            const QString path = files.first();
            startIndexedPng(path, expected, QFileInfo::exists(path));
        }
        updateExportControls();
    });
    connect(dialog, &QFileDialog::rejected, this, [this]() {
        m_pngDialog = nullptr;
        m_pngExpected = {};
        updateExportControls();
    });
    dialog->open();
    updateExportControls();
#endif
}

bool MainWindow::startIndexedPng(const QString &outputPath, const QJsonObject &expected,
                                 bool replaceAllowed)
{
#ifdef VIDEOMAGIC_LIBMPV_INDEXED
    updateExportControls();
    const QFileInfo target(outputPath);
    if (!m_exportFrameButton->isEnabled() || m_pngEncoding || m_pngDialog
        || target.suffix().compare(QStringLiteral("png"), Qt::CaseInsensitive) != 0
        || target.absoluteFilePath().compare(m_currentVideoPath, Qt::CaseInsensitive) == 0
        || !QFileInfo(target.absolutePath()).isDir()
        || (target.exists() && (!replaceAllowed || !target.isFile()))
        || hasIndexedFileChanged() || !m_playerController->sourceFrameMatches(expected)) {
        setExportStatus(tr("无法保存：帧已失效或 PNG 路径不可用。"));
        return false;
    }
    const quint64 ticket = m_playerController->requestSourceFrameImage(expected);
    if (!ticket) {
        setExportStatus(tr("截图请求被拒绝。"));
        return false;
    }
    ++m_pngEpoch;
    m_pngTicket = ticket;
    m_pngExpected = expected;
    m_pngReplaceAllowed = replaceAllowed;
    m_pngMediaGeneration = m_mediaGeneration;
    m_activeExportVideoPath = m_currentVideoPath;
    m_activeExportOutputPath = target.absoluteFilePath();
    m_activeExportUiFrameNumber = m_currentUiFrameNumber;
    m_isExporting = true;
    m_isCancelingExport = false;
    m_exportPathLabel->setText(QStringLiteral("—"));
    m_exportPathLabel->setToolTip(QString());
    setExportStatus(tr("正在读取已确认帧…"));
    updatePlaybackControls();
    return true;
#else
    Q_UNUSED(outputPath);
    Q_UNUSED(expected);
    Q_UNUSED(replaceAllowed);
    return false;
#endif
}

void MainWindow::cancelIndexedPng()
{
#ifdef VIDEOMAGIC_LIBMPV_INDEXED
    ++m_pngEpoch;
    m_playerController->cancelSourceFrameImage();
    m_pngTicket = 0;
    m_pngExpected = {};
    if (m_pngDialog) {
        QFileDialog *dialog = m_pngDialog;
        m_pngDialog = nullptr;
        dialog->reject();
    }
    if (m_isExporting) {
        clearActiveExportTask();
        setExportStatus(tr("截图已取消，未保存。"));
    }
    updatePlaybackControls();
#endif
}

void MainWindow::finishIndexedPng()
{
#ifdef VIDEOMAGIC_LIBMPV_INDEXED
    m_pngEncoding = false;
    if (m_pngEncodeEpoch != m_pngEpoch) {
        updatePlaybackControls();
        return;
    }
    if (m_pngExpected.isEmpty() || m_pngMediaGeneration != m_mediaGeneration
        || m_activeExportVideoPath != m_currentVideoPath || hasIndexedFileChanged()
        || !m_playerController->sourceFrameMatches(m_pngExpected)) {
        cancelIndexedPng();
        setExportStatus(tr("截图已失效，未保存。"));
        return;
    }
    const QByteArray bytes = m_pngEncoder->result();
    QSaveFile output(m_activeExportOutputPath);
    output.setDirectWriteFallback(false);
    const bool targetAllowed = m_pngReplaceAllowed || !QFileInfo::exists(m_activeExportOutputPath);
    const bool saved = targetAllowed && !bytes.isEmpty() && output.open(QIODevice::WriteOnly)
        && output.write(bytes) == bytes.size() && output.commit();
    const QString videoPath = m_activeExportVideoPath;
    const QString outputPath = m_activeExportOutputPath;
    const qint64 uiFrame = m_activeExportUiFrameNumber;
    m_pngExpected = {};
    if (saved) {
        handleExportSucceeded(videoPath, uiFrame, outputPath);
    } else {
        handleExportFailed(videoPath, uiFrame, tr("PNG 编码或原子保存失败。"));
    }
    updatePlaybackControls();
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
    connect(m_playerOpenButton, &QPushButton::clicked, this, &MainWindow::openVideo);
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
    connect(m_playerController, &VideoPlayerController::sourceFrameIdentityChanged,
        this, [this](const QJsonObject &identity) {
        if (!m_playerController->supportsIndexedFrameLocation()) {
            return;
        }
        if (identity.value(QStringLiteral("valid")).toBool()) {
            const qint64 ordinal = identity.value(QStringLiteral("source-ordinal")).toInteger(-1);
            if (!m_isFrameSeekPending || !isValidUiFrameNumber(toUiFrameNumber(ordinal), m_frameIndex)
                || !m_playerController->sourceFrameMatches(identity)
                || (m_activeSeekUiFrameNumber != 0
                    && toUiFrameNumber(ordinal) != m_activeSeekUiFrameNumber)) {
                return;
            }
            endStepPresentation();
            const double pts = identity.value(QStringLiteral("media-pts")).toDouble(-1);
            m_useConfirmedPosition = pts >= 0 && pts < double(std::numeric_limits<qint64>::max()) / 1000.0;
            if (m_useConfirmedPosition && !m_isSeeking) {
                m_position = qRound64(pts * 1000.0);
                m_progressSlider->setValue(sliderFromPosition(m_position));
                updateTimeLabel(m_position);
            }
            m_isFrameSeekPending = false;
            m_activeSeekUiFrameNumber = 0;
            m_queuedSeekUiFrameNumber = 0;
            m_isTimePreview = false;
            updateCurrentFrameFromInternalIndex(ordinal);
            setStatusText(tr("已确认第%1帧").arg(toUiFrameNumber(ordinal)));
        } else {
            const bool interrupted = m_isFrameSeekPending;
            m_useConfirmedPosition = false;
            if (interrupted) endStepPresentation();
            m_isFrameSeekPending = false;
            m_activeSeekUiFrameNumber = 0;
            m_queuedSeekUiFrameNumber = 0;
            updateCurrentFrameFromInternalIndex(-1);
            if (interrupted) {
                m_pendingPreviewPng = false;
                setStatusText(tr("源帧确认已中断"));
            }
        }
        updatePlaybackControls();
        if (identity.value(QStringLiteral("valid")).toBool()) {
            if (m_pendingPreviewPng) {
                QTimer::singleShot(0, this, [this, identity]() {
                    if (!m_pendingPreviewPng) return;
                    m_pendingPreviewPng = false;
                    if (!QApplication::activeModalWidget() && !QApplication::activePopupWidget()
                        && m_playerController->sourceFrameMatches(identity)) {
                        exportIndexedPng();
                    } else {
                        updateExportControls();
                    }
                });
            } else if (m_pendingPausedStep != FrameStepDirection::None)
                QTimer::singleShot(0, this, &MainWindow::resumePendingFrameStep);
            else scheduleHeldFrameStep();
        }
    });
    connect(m_playerController, &VideoPlayerController::timeSeekCommandsDrained, this, [this] {
        if (m_isTimePreview && (m_pendingPausedStep != FrameStepDirection::None || m_pendingPreviewPng)) {
            restorePausedSourceFrame();
        }
    });
    connect(m_playerController, &VideoPlayerController::sourceFrameLocationFailed,
        this, [this](const QString &message) {
        resetFrameSeekRequest();
        updateCurrentFrameFromInternalIndex(-1);
        setStatusText(message);
        updatePlaybackControls();
    });
    connect(m_playerController, &VideoPlayerController::sourceFrameIndexProgress,
        this, [this](qint64 frames) {
        if (m_isFrameSeekPending) {
            m_playerSourceIndexFrames = frames;
            clearFrameStepKeyState();
            if (m_stepPresentationTimer->isActive()) return;
            setStatusText(m_activeSeekUiFrameNumber > 0
                ? tr("等待第%1帧：播放器已索引%2 / %3")
                    .arg(m_activeSeekUiFrameNumber).arg(frames).arg(totalFrameText())
                : tr("正在索引暂停画面：%1 / %2")
                    .arg(frames).arg(totalFrameText()));
        }
    });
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
#ifndef VIDEOMAGIC_USE_LIBMPV
    auto *videoWidget = qobject_cast<QVideoWidget *>(m_videoWidget);
    QVideoSink *videoSink = videoWidget ? videoWidget->videoSink() : nullptr;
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
    #endif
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
    cancelIndexedPng();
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
    updatePlayerWaitNotice();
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
    if (m_playerController->supportsIndexedFrameLocation()) {
        const QJsonObject identity = m_playerController->confirmedSourceFrame();
        return m_playerController->sourceFrameMatches(identity)
            ? identity.value(QStringLiteral("source-ordinal")).toInteger(-1) : -1;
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

void MainWindow::restorePausedSourceFrame()
{
    if (!m_playerController->supportsIndexedFrameLocation()
        || (m_isTimePreview && m_pendingPausedStep == FrameStepDirection::None && !m_pendingPreviewPng)
        || !m_hasMedia || !hasUsableFrameIndex() || m_isBuildingFrameIndex
        || m_playbackState == PlaybackTypes::PlayingState
        || m_mediaStatus == PlaybackTypes::EndOfMedia
        || m_isFrameSeekPending || m_isSeeking || m_isExporting
        || m_frameExportService->isRunning()
        || m_isSequenceExporting || m_frameSequenceExportService->isRunning()
        || m_isCreatingSequenceVideo || m_frameSequenceVideoService->isRunning()
        || m_isTranscoding || m_videoTranscodeService->isRunning()
        || m_playerController->sourceFrameMatches(m_playerController->confirmedSourceFrame())) {
        return;
    }
#ifdef VIDEOMAGIC_LIBMPV_INDEXED
    if (m_playerController->isSourceFrameImagePending()) {
        m_pausedRestoreGenerationAfterCapture = m_mediaGeneration;
        return;
    }
#endif
    if (hasIndexedFileChanged()) {
        invalidateChangedFrameIndex();
        return;
    }
    if (!m_playerController->locatePausedSourceFrame()) {
        return;
    }
    m_isFrameSeekPending = true;
    m_activeSeekUiFrameNumber = 0;
    m_queuedSeekUiFrameNumber = 0;
    m_playerSourceIndexFrames = 0;
    setStatusText(tr("正在确认暂停画面"));
    updatePlaybackControls();
}

bool MainWindow::canRequestPreviewPng() const
{
#ifdef VIDEOMAGIC_LIBMPV_INDEXED
    return m_isTimePreview && m_playbackState != PlaybackTypes::PlayingState
        && m_mediaStatus != PlaybackTypes::EndOfMedia && m_pendingPausedStep == FrameStepDirection::None
        && m_hasIndexedFileInfo && !m_pngEncoding && !m_pngDialog && canPrepareFrameStep();
#else
    return false;
#endif
}

bool MainWindow::canPrepareFrameStep() const
{
    const bool canAcquireFrame = hasUsableFrameIndex() || m_isBuildingFrameIndex
        || (m_playerController->supportsNativeFrameStep()
            && !m_playerController->supportsIndexedFrameLocation());
    return m_hasMedia && canAcquireFrame && !m_pendingPreviewPng
        && !m_isFrameSeekPending && !m_isSeeking
        && m_mediaStatus != PlaybackTypes::LoadingMedia
        && m_mediaStatus != PlaybackTypes::InvalidMedia
        && !m_isExporting && !m_isCancelingExport && !m_frameExportService->isRunning()
        && !m_playerController->isSourceFrameImagePending()
        && !m_isSequenceExporting && !m_frameSequenceExportService->isRunning()
        && !m_isCreatingSequenceVideo && !m_frameSequenceVideoService->isRunning()
        && !m_isTranscoding && !m_videoTranscodeService->isRunning();
}

void MainWindow::requestFrameStep(FrameStepDirection direction)
{
    if (direction == FrameStepDirection::None || m_pendingPausedStep != FrameStepDirection::None) return;
    if (m_playbackState == PlaybackTypes::PausedState && canUseFrameStepKeys()) {
        stepFrameByDirection(direction);
        return;
    }
    if (!canPrepareFrameStep()) return;
    m_pendingPausedStep = direction;
    if (m_isTimePreview) updateExportControls();
    m_playerController->pause();
    if (m_playbackState == PlaybackTypes::PausedState) restorePausedSourceFrame();
    if (!hasUsableFrameIndex() && m_isBuildingFrameIndex) {
        setStatusText(tr("等待帧索引就绪后逐帧"));
    }
    QTimer::singleShot(0, this, &MainWindow::resumePendingFrameStep);
}

void MainWindow::resumePendingFrameStep()
{
    if (m_pendingPausedStep == FrameStepDirection::None
        || m_playbackState != PlaybackTypes::PausedState || !canUseFrameStepKeys()) return;
    const FrameStepDirection direction = m_pendingPausedStep;
    m_pendingPausedStep = FrameStepDirection::None;
    stepFrameByDirection(direction);
}

void MainWindow::beginStepPresentation()
{
    // Render each surface once at its original pixel origin. Grabbing individual
    // buttons adds a background and changes text alignment at fractional DPI.
    QHash<QWidget *, QPixmap> surfaces;
    const QList<QWidget *> controls{m_previousFrameButton, m_nextFrameButton,
        m_playerPngButton, m_exportFrameButton, m_sequenceStartEdit, m_sequenceEndEdit,
        m_setSequenceStartButton, m_setSequenceEndButton, m_exportRangeButton, m_exportAllButton,
#ifdef VIDEOMAGIC_LIBMPV_INDEXED
        m_pixelPointButton,
#endif
    };
    for (auto *control : controls) {
        if (!control->isVisible() || !control->isEnabled()) continue;
        auto *surface = control->parentWidget();
        if (!surfaces.contains(surface)) surfaces.insert(surface, surface->grab());
        const bool suppressBackground = surface != m_playerControls && !control->testAttribute(Qt::WA_NoSystemBackground);
        m_stepButtonImages.insert(control, {surfaces.value(surface), control->geometry(), suppressBackground});
        if (suppressBackground) control->setAttribute(Qt::WA_NoSystemBackground);
    }
    m_stepPresentationActive = true;
    static_cast<AuroraTimeline *>(m_progressSlider)->setStepping(m_progressSlider->isEnabled());
    m_stepPresentationTimer->start(kPlayerWaitNoticeDelayMs);
}

void MainWindow::endStepPresentation()
{
    if (!m_stepPresentationActive) return;
    m_stepPresentationActive = false;
    m_stepPresentationTimer->stop();
    for (auto it = m_stepButtonImages.cbegin(); it != m_stepButtonImages.cend(); ++it) {
        if (it->restoreBackground) it.key()->setAttribute(Qt::WA_NoSystemBackground, false);
        it.key()->update();
    }
    m_stepButtonImages.clear();
    static_cast<AuroraTimeline *>(m_progressSlider)->setStepping(false);
}

bool MainWindow::stepFrameByDirection(FrameStepDirection direction)
{
    const bool indexed = m_playerController->supportsIndexedFrameLocation();
    if (!indexed && m_playerController->supportsNativeFrameStep()) {
        if (!canUseFrameStepKeys() || direction == FrameStepDirection::None) {
            return false;
        }
        const bool accepted = m_playerController->stepFrame(
            direction == FrameStepDirection::Backward ? -1 : 1);
        if (!accepted) {
            setStatusText(tr("播放器尚未就绪，请稍后重试逐帧"));
        }
        return accepted;
    }
    if (!m_hasMedia || !hasUsableFrameIndex()
        || (indexed && !canUseFrameStepKeys())) {
        return false;
    }
    if (indexed && hasIndexedFileChanged()) {
        invalidateChangedFrameIndex();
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

    // The backend can invalidate the old identity synchronously inside locate().
    if (indexed && m_playbackState == PlaybackTypes::PausedState && !m_isTimePreview
        && m_currentUiFrameNumber > 0) beginStepPresentation();
    seekToUiFrame(targetUiFrameNumber,
                  indexed && isFrameStepDirectionHeld(direction));
    if (!m_isFrameSeekPending && m_stepPresentationActive) {
        endStepPresentation();
        updateCurrentFrame(m_position);
    }
    return m_isFrameSeekPending
        && (m_activeSeekUiFrameNumber == targetUiFrameNumber
            || m_queuedSeekUiFrameNumber == targetUiFrameNumber);
}

void MainWindow::seekToUiFrame(qint64 uiFrameNumber, bool keepFrameStepKeys)
{
    if (m_playerController->supportsIndexedFrameLocation()) {
        if (!m_hasMedia || !hasUsableFrameIndex()
            || !isValidUiFrameNumber(uiFrameNumber, m_frameIndex)
            || m_isSequenceExporting || m_frameSequenceExportService->isRunning()
            || m_isCreatingSequenceVideo || m_frameSequenceVideoService->isRunning()
            || m_isTranscoding || m_videoTranscodeService->isRunning()) {
            return;
        }
        if (m_isFrameSeekPending && m_stepPresentationActive) {
            endStepPresentation();
            updateCurrentFrameFromInternalIndex(-1);
        }
        if (!keepFrameStepKeys) {
            clearFrameStepKeyState();
        }
        m_pendingPreviewPng = false;
        m_pendingPausedStep = FrameStepDirection::None;
        if (!m_playerController->locateIndexedSourceFrame(toInternalFrameIndex(uiFrameNumber))) {
            clearFrameStepKeyState();
            setStatusText(tr("源帧定位请求被拒绝"));
            return;
        }
        m_isFrameSeekPending = true;
        m_activeSeekUiFrameNumber = uiFrameNumber;
        m_queuedSeekUiFrameNumber = 0;
        m_playerSourceIndexFrames = 0;
        if (m_stepPresentationTimer->isActive()) updatePlayerWaitNotice();
        else
            setStatusText(tr("正在确认第%1帧").arg(uiFrameNumber));
        updatePlaybackControls();
        return;
    }
    if (!m_playerController->supportsPreciseFrameAccess()
        || !m_hasMedia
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
    if (!m_playerController->supportsPreciseFrameAccess()
        || !m_hasMedia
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
    m_playerSourceIndexFrames = 0;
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
    if (m_playbackState == PlaybackTypes::PlayingState) {
#ifndef NDEBUG
        ++m_frameSeekPauseRequestCount;
#endif
        m_playbackState = PlaybackTypes::PausedState;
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
    m_useConfirmedPosition = false;
    if (m_stepPresentationActive) {
        endStepPresentation();
        updateCurrentFrameFromInternalIndex(-1);
        setStatusText(tr("源帧确认已中断"));
    }
    m_pendingPausedStep = FrameStepDirection::None;
    m_pendingPreviewPng = false;
#ifdef VIDEOMAGIC_LIBMPV_INDEXED
    m_pixelPointTicket = 0;
    m_pausedRestoreGenerationAfterCapture = 0;
#endif
    m_playerController->cancelIndexedSourceFrame();
    m_frameSeekTimeoutTimer->stop();
    clearFrameSeekDeliveryState();
    m_isFrameSeekPending = false;
    m_activeSeekUiFrameNumber = 0;
    m_queuedSeekUiFrameNumber = 0;
    clearFrameStepKeyState();
    updatePlayerWaitNotice();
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
        m_playbackState = PlaybackTypes::PausedState;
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
    if (m_playerController->supportsIndexedFrameLocation()
        && (!hasUsableFrameIndex() || m_isFrameSeekPending
            || m_playerController->isSourceFrameImagePending()
            || !m_playerController->sourceFrameMatches(m_playerController->confirmedSourceFrame()))) {
        return false;
    }
    return m_hasMedia
        && (m_playerController->supportsNativeFrameStep() || hasUsableFrameIndex())
        && (m_playerController->supportsNativeFrameStep() || !m_isBuildingFrameIndex)
        && !m_isSeeking
        && m_mediaStatus != PlaybackTypes::NoMedia
        && m_mediaStatus != PlaybackTypes::LoadingMedia
        && m_mediaStatus != PlaybackTypes::InvalidMedia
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
        && (m_playerController->supportsNativeFrameStep()
            || m_frameNumberEdit->isEnabled());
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
    if (!canUseFrameStepKeys() && !canPrepareFrameStep()) {
        clearFrameStepKeyState();
        return;
    }

    if (m_playerController->supportsIndexedFrameLocation()
        || !m_playerController->supportsNativeFrameStep()) {
        m_frameStepHoldTimer->start(kFrameStepHoldThresholdMs);
    }

    logPlaybackDiagnostic(
        QStringLiteral("FRAME_STEP_KEY_PRESS direction=%1 current_ui=%2")
            .arg(direction == FrameStepDirection::Backward
                     ? QStringLiteral("backward")
                     : QStringLiteral("forward"))
            .arg(m_currentUiFrameNumber));
    requestFrameStep(direction);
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
        if (m_playerController->supportsIndexedFrameLocation()
            || !m_playerController->supportsNativeFrameStep()) {
            m_frameStepHoldTimer->start(kFrameStepHoldThresholdMs);
        }
    }

    logPlaybackDiagnostic(
        QStringLiteral("FRAME_STEP_KEY_RELEASE current_ui=%1")
            .arg(m_currentUiFrameNumber));
}

void MainWindow::requestHeldFrameStep()
{
    if (!isFrameStepDirectionHeld(m_frameStepDirection)) {
#ifdef VIDEOMAGIC_PLAYBACK_DIAGNOSTICS
        qInfo() << "HOLD_TRACE_REJECT reason=not_held";
#endif
        clearFrameStepKeyState();
        return;
    }
    if (m_playerController->supportsIndexedFrameLocation() && m_isFrameSeekPending) {
        return;
    }
    if (!canUseFrameStepKeys()) {
#ifdef VIDEOMAGIC_PLAYBACK_DIAGNOSTICS
        qInfo().noquote() << "HOLD_TRACE_REJECT reason=not_allowed"
            << "active=" << (QApplication::activeWindow() == this)
            << "pending=" << m_isFrameSeekPending << "seeking=" << m_isSeeking
            << "identity=" << QString::fromUtf8(QJsonDocument(
                m_playerController->confirmedSourceFrame()).toJson(QJsonDocument::Compact))
            << playbackDiagnosticTaskState();
#endif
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
#ifdef VIDEOMAGIC_PLAYBACK_DIAGNOSTICS
        qInfo() << "HOLD_TRACE_REJECT reason=step_refused"
            << "ui_frame=" << m_currentUiFrameNumber;
#endif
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
    const int interval = m_playerController->supportsIndexedFrameLocation()
        ? kIndexedFrameStepRepeatIntervalMs : 0;
    QTimer::singleShot(interval, this, [this]() {
        if (!m_isFrameStepContinuous) {
            return;
        }
        requestHeldFrameStep();
    });
}

void MainWindow::clearFrameStepKeyState()
{
#ifdef VIDEOMAGIC_PLAYBACK_DIAGNOSTICS
    if (m_isDKeyPressed || m_isFKeyPressed || m_isFrameStepContinuous) {
        qInfo() << "HOLD_TRACE_CLEAR d=" << m_isDKeyPressed << "f=" << m_isFKeyPressed
            << "continuous=" << m_isFrameStepContinuous
            << "pending=" << m_isFrameSeekPending << "seeking=" << m_isSeeking;
    }
#endif
    if (m_isDKeyPressed || m_isFKeyPressed) {
        logPlaybackDiagnostic(QStringLiteral("FRAME_STEP_HOLD_CLEAR pending=%1 seeking=%2 continuous=%3 allowed=%4")
            .arg(m_isFrameSeekPending).arg(m_isSeeking).arg(m_isFrameStepContinuous).arg(canUseFrameStepKeys()));
    }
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
    if (m_playerController->supportsIndexedFrameLocation()) {
        const QJsonObject identity = m_playerController->confirmedSourceFrame();
        updateCurrentFrameFromInternalIndex(identity.value(QStringLiteral("valid")).toBool()
            ? identity.value(QStringLiteral("source-ordinal")).toInteger(-1) : -1);
        return;
    }
    qint64 internalFrameIndex = -1;
    if (m_playerController->supportsPreciseFrameAccess()
        && hasUsableFrameIndex()) {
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
    QString currentFrameText = m_isTimePreview ? tr("未确认") : QStringLiteral("—");
    const qint64 uiFrameNumber = toUiFrameNumber(internalFrameIndex);
    if (isValidUiFrameNumber(uiFrameNumber, m_frameIndex)) {
        m_currentUiFrameNumber = uiFrameNumber;
        currentFrameText = QString::number(uiFrameNumber);
    } else {
        m_currentUiFrameNumber = 0;
    }

    if (!m_stepPresentationActive)
        m_framePositionLabel->setText(tr("%1 / %2").arg(currentFrameText, totalFrameText()));
    updateFrameControls();
}

void MainWindow::updateFrameControls()
{
    const bool canSeekByFrame = m_hasMedia
        && (m_playerController->supportsPreciseFrameAccess()
            || m_playerController->supportsIndexedFrameLocation())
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
    const bool canStepNatively = m_playerController->supportsNativeFrameStep()
        && !m_playerController->supportsIndexedFrameLocation()
        && canUseFrameStepKeys();
    const bool canStepByFrame = canSeekByFrame
        && (!m_playerController->supportsIndexedFrameLocation() || canUseFrameStepKeys());
    const bool canConfirmBeforeStep = canPrepareFrameStep()
        && (m_playbackState != PlaybackTypes::PausedState || m_isTimePreview);
    m_previousFrameButton->setEnabled(
        canStepNatively || (canStepByFrame && internalFrameIndex > 0)
        || canConfirmBeforeStep);
    m_nextFrameButton->setEnabled(
        canStepNatively || (canStepByFrame
        && internalFrameIndex >= 0
        && internalFrameIndex < lastInternalFrameIndex)
        || canConfirmBeforeStep);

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
    const auto identity = m_playerController->confirmedSourceFrame();
    const bool indexedFrame = m_playerController->supportsIndexedFrameLocation()
        && m_playerController->sourceFrameMatches(identity);
    const bool hasValidCurrentFrame = (m_playerController->supportsPreciseFrameAccess() || indexedFrame)
        && hasUsableFrameIndex()
        && isValidUiFrameNumber(m_currentUiFrameNumber, m_frameIndex);
    const bool confirmed = indexedFrame && hasValidCurrentFrame && !m_isTimePreview
        && !m_isSeeking && !m_isFrameSeekPending && m_playbackState == PlaybackTypes::PausedState
        && identity.value(QStringLiteral("source-ordinal")).toInteger(-1) == toInternalFrameIndex(m_currentUiFrameNumber);
    if (!m_stepPresentationActive && m_framePositionLabel->property("confirmed").toBool() != confirmed) {
        m_framePositionLabel->setProperty("confirmed", confirmed);
        m_framePositionLabel->setToolTip(confirmed ? tr("已确认源帧 · 当前帧 / 总帧数") : tr("当前帧 / 总帧数"));
        m_framePositionLabel->style()->unpolish(m_framePositionLabel);
        m_framePositionLabel->style()->polish(m_framePositionLabel);
        m_framePositionLabel->update();
    }
    if (!m_stepPresentationActive)
        m_exportFrameLabel->setText(hasValidCurrentFrame ? QString::number(m_currentUiFrameNumber) : QStringLiteral("—"));

    const bool canExport = m_hasMedia
        && hasValidCurrentFrame
        && m_hasIndexedFileInfo
        && !m_isSeeking
        && !m_isFrameSeekPending
        && !m_isExporting
        && !m_frameExportService->isRunning()
        && !m_isSequenceExporting
        && !m_frameSequenceExportService->isRunning()
        && !m_isCreatingSequenceVideo
        && !m_frameSequenceVideoService->isRunning()
        && !m_isTranscoding
        && !m_videoTranscodeService->isRunning();
    bool pngBusy = m_playerController->isSourceFrameImagePending();
#ifdef VIDEOMAGIC_LIBMPV_INDEXED
    pngBusy = pngBusy || m_pngEncoding || m_pngDialog;
    m_pixelPointButton->setEnabled(canExport && indexedFrame && !m_isTimePreview
        && m_playbackState == PlaybackTypes::PausedState && !pngBusy
        && !m_pendingPreviewPng && !m_pixelPointDialog);
#endif
    const bool canSavePng = !pngBusy && !m_pendingPreviewPng && (canExport || canRequestPreviewPng());
    m_exportFrameButton->setEnabled(canSavePng);
    m_playerPngButton->setEnabled(canSavePng);
    m_playerPngButton->setToolTip(m_isTimePreview ? tr("确认当前画面后保存 PNG") : tr("保存当前帧PNG"));
    m_cancelExportButton->setEnabled(
        m_isExporting
        && !m_isCancelingExport
        && (m_frameExportService->isRunning()
            || m_playerController->supportsIndexedFrameLocation()));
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
    m_exportSection->setBusy(m_isExporting || m_frameExportService->isRunning()
        || m_isSequenceExporting || m_frameSequenceExportService->isRunning());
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

    m_sequenceSection->setBusy(isVideoTaskActive);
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

    m_transcodeSection->setBusy(isTranscodeTaskActive);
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
    if (m_playbackState == PlaybackTypes::PlayingState) {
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
#if !defined(NDEBUG) && !defined(VIDEOMAGIC_USE_LIBMPV)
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
    m_mediaStatus = PlaybackTypes::LoadedMedia;
    m_playbackState = PlaybackTypes::PausedState;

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
    m_playbackState = PlaybackTypes::PlayingState;
    sendKey(m_nextFrameButton, QEvent::KeyPress, Qt::Key_F);
    QApplication::processEvents();
    playingPauseValid = playingPauseValid
        && m_isFrameSeekPending
        && m_activeSeekUiFrameNumber == 101
        && m_frameSeekPauseRequestCount == 1
        && m_playbackState == PlaybackTypes::PausedState
        && m_isFrameSeekDecodePulse
        && m_isFrameSeekAudioSuppressed;
    handlePlaybackStateChanged(PlaybackTypes::PlayingState);
    const bool pulseStateHiddenValid =
        m_playbackState == PlaybackTypes::PausedState;
    const bool audioStateUnchanged =
        m_volumeSlider->value() == volumeBeforePlayingSeek
        && m_muteButton->isChecked() == mutedBeforePlayingSeek;
    sendKey(m_nextFrameButton, QEvent::KeyRelease, Qt::Key_F);
    playingPauseValid = playingPauseValid
        && completeActiveSeek()
        && m_playbackState == PlaybackTypes::PausedState;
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
    const bool taskLockValid = !m_playerOpenButton->isEnabled()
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
    m_exportSection->setChecked(true);
    m_sequenceSection->setChecked(true);
    QApplication::processEvents();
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

    m_isTranscodeUiVerificationPending = false;
    resize(minimumSize());
    QApplication::processEvents();
    auto *card = findChild<QFrame *>(QStringLiteral("videoTranscodeCard"));
    bool sectionsValid = card && card->isHidden() && m_resolutionLabel->isVisible()
        && !m_containerFormatLabel->isVisible();
    m_transcodeSection->click();
    QApplication::processEvents();
    sectionsValid = sectionsValid && card && card->isVisible()
        && card->width() <= m_toolsPanel->viewport()->width();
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
        comboBox->setFocus();
        QApplication::processEvents();
        comboBox->showPopup();
        // The animated popup may not expose its view in the first event loop turn.
        QElapsedTimer wait;
        wait.start();
        do {
            QEventLoop loop;
            QTimer::singleShot(16, &loop, &QEventLoop::quit);
            loop.exec();
        } while (!comboBox->view()->isVisible() && wait.elapsed() < 750);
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
        if (!isVisible) qWarning() << "Popup not visible:" << comboBox->objectName();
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
    m_transcodeSection->click();
    sectionsValid = sectionsValid && !m_transcodeFormatCombo->isVisible();
    m_transcodeSection->click();
    QApplication::processEvents();
    sectionsValid = sectionsValid && m_transcodeFormatCombo->isVisible()
        && m_transcodeFormatCombo->currentIndex() == 1;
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
    m_transcodeSection->click();
    sectionsValid = sectionsValid && !m_transcodeSection->isEnabled()
        && m_cancelTranscodeButton->isVisible();
    const bool taskLockValid = !m_playerOpenButton->isEnabled()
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
    m_exportSection->click();
    sectionsValid = sectionsValid && !m_exportSection->isEnabled() && m_cancelExportButton->isVisible();
    const bool singleExportLockValid = !m_startTranscodeButton->isEnabled();
    m_isExporting = false;
    m_isSequenceExporting = true;
    updatePlaybackControls();
    const bool sequenceExportLockValid = !m_startTranscodeButton->isEnabled();
    m_isSequenceExporting = false;
    m_isCreatingSequenceVideo = true;
    updatePlaybackControls();
    m_sequenceSection->click();
    sectionsValid = sectionsValid && !m_sequenceSection->isEnabled()
        && m_cancelSequenceVideoButton->isVisible();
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
        && sectionsValid && m_transcodeSection->isEnabled()
        && m_exportSection->isEnabled() && m_sequenceSection->isEnabled()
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
           << "AURORA_SECTIONS_VALID=" << (sectionsValid ? "true" : "false") << '\n'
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
    m_playerOpenButton->setEnabled(!isSequenceVideoActive && !isTranscodeActive);
    m_playButton->setEnabled(
        m_hasMedia
        && m_playbackState != PlaybackTypes::PlayingState
        && (!m_isFrameSeekPending || m_playerController->supportsIndexedFrameLocation())
        && !isSequenceExportActive
        && !isSequenceVideoActive
        && !isTranscodeActive);
    m_pauseButton->setEnabled(
        m_hasMedia
        && m_playbackState == PlaybackTypes::PlayingState
        && !isSequenceVideoActive
        && !isTranscodeActive);
    const bool playing = m_playbackState == PlaybackTypes::PlayingState;
    m_playButton->setVisible(!playing);
    m_pauseButton->setVisible(playing);
    m_stopButton->setEnabled(
        m_hasMedia
        && m_playbackState != PlaybackTypes::StoppedState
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
    updatePlayerWaitNotice();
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
        && m_playbackState == PlaybackTypes::PlayingState) {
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
        && m_playbackState == PlaybackTypes::PlayingState) {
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
