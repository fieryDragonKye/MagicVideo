#include <QApplication>
#include <QCoreApplication>
#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QMutex>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTextStream>
#include <QTimer>
#include <QUuid>

#include <cstdio>
#include <functional>
#include <limits>

#include "media/MediaProbeService.h"
#include "ui/MainWindow.h"

namespace {
class SessionLog
{
public:
    void start()
    {
        const QString name = QStringLiteral("session-%1-%2.log")
            .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss-zzz")))
            .arg(QCoreApplication::applicationPid());
        const QStringList directories{
            QCoreApplication::applicationDirPath() + QStringLiteral("/logs"),
            QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)
                + QStringLiteral("/logs")};
        for (const QString &directory : directories) {
            if (!QDir().mkpath(directory)) continue;
            m_file.setFileName(QDir(directory).filePath(name));
            if (m_file.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::NewOnly)) break;
        }
        if (!m_file.isOpen()) {
            qWarning("SESSION_LOG_UNAVAILABLE");
            return;
        }
        s_active = this;
        m_previous = qInstallMessageHandler(&SessionLog::write);
        qInfo().noquote() << "SESSION_START exe=" << QCoreApplication::applicationFilePath()
            << "qt=" << qVersion() << "log=" << m_file.fileName();
    }

    ~SessionLog()
    {
        if (s_active == this) {
            qInfo("SESSION_END");
            qInstallMessageHandler(m_previous);
            s_active = nullptr;
        }
    }

private:
    static void write(QtMsgType type, const QMessageLogContext &context, const QString &message)
    {
        SessionLog *logger = s_active;
        if (!logger) return;
        const char *level = type == QtDebugMsg ? "DEBUG" : type == QtInfoMsg ? "INFO"
            : type == QtWarningMsg ? "WARN" : type == QtCriticalMsg ? "ERROR" : "FATAL";
        const QByteArray line = QStringLiteral("%1 [%2] %3\n")
            .arg(QDateTime::currentDateTime().toString(Qt::ISODateWithMs),
                 QString::fromLatin1(level), message.left(16384).simplified()).toUtf8();
        {
            QMutexLocker<QMutex> lock(&logger->m_mutex);
            if (logger->m_file.size() < 4 * 1024 * 1024) {
                logger->m_file.write(line);
                logger->m_file.flush();
            } else if (!logger->m_limitReached) {
                logger->m_file.write("SESSION_LOG_SIZE_LIMIT_REACHED\n");
                logger->m_file.flush();
                logger->m_limitReached = true;
            }
        }
        if (logger->m_previous) {
            logger->m_previous(type, context, message);
        } else {
            std::fwrite(line.constData(), 1, static_cast<size_t>(line.size()), stderr);
            std::fflush(stderr);
        }
    }

    inline static SessionLog *s_active = nullptr;
    QFile m_file;
    QMutex m_mutex;
    QtMessageHandler m_previous = nullptr;
    bool m_limitReached = false;
};
}

#if defined(VIDEOMAGIC_PLAYBACK_DIAGNOSTICS) && !defined(VIDEOMAGIC_USE_LIBMPV)
#include <QAudioOutput>
#include <QElapsedTimer>
#include <QHBoxLayout>
#include <QLabel>
#include <QMediaPlayer>
#include <QPushButton>
#include <QUrl>
#include <QVBoxLayout>
#include <QVideoSink>
#include <QVideoWidget>
#include <QWidget>

namespace
{
QString minimalPlaybackStateText(PlaybackTypes::PlaybackState state)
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

QString minimalMediaStatusText(PlaybackTypes::MediaStatus status)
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

QString minimalPositionText(qint64 positionMs)
{
    const qint64 totalSeconds = qMax<qint64>(0, positionMs) / 1000;
    return QStringLiteral("Position: %1:%2")
        .arg(totalSeconds / 60, 2, 10, QLatin1Char('0'))
        .arg(totalSeconds % 60, 2, 10, QLatin1Char('0'));
}

int runMinimalPlayback(QApplication &application, const QString &videoPath)
{
    const QFileInfo videoFile(videoPath);
    if (!videoFile.exists() || !videoFile.isFile() || !videoFile.isReadable()) {
        QTextStream errorOutput(stderr);
        errorOutput << "MINIMAL_PLAYBACK_RESULT=failure\n"
                    << "ERROR=Video file is missing or unreadable.\n";
        errorOutput.flush();
        return 2;
    }

    QWidget window;
    window.setWindowTitle(QStringLiteral(
        "VideoMagic Minimal Playback Diagnostic"));
    window.resize(960, 600);

    auto *mainLayout = new QVBoxLayout(&window);
    auto *videoWidget = new QVideoWidget(&window);
    auto *positionLabel = new QLabel(minimalPositionText(0), &window);
    auto *buttonLayout = new QHBoxLayout;
    auto *playButton = new QPushButton(QStringLiteral("Play"), &window);
    auto *pauseButton = new QPushButton(QStringLiteral("Pause"), &window);
    buttonLayout->addWidget(playButton);
    buttonLayout->addWidget(pauseButton);
    buttonLayout->addStretch();
    mainLayout->addWidget(videoWidget, 1);
    mainLayout->addWidget(positionLabel);
    mainLayout->addLayout(buttonLayout);

    auto *player = new QMediaPlayer(&window);
    auto *audioOutput = new QAudioOutput(&window);
    player->setAudioOutput(audioOutput);
    player->setVideoOutput(videoWidget);

    QElapsedTimer diagnosticClock;
    diagnosticClock.start();
    qint64 lastPositionSignalNs = -1;
    qint64 lastVideoFrameNs = -1;
    qint64 lastDisplayedSecond = -1;
    float lastLoggedBufferProgress = -1.0F;
    PlaybackTypes::PlaybackState playbackState = PlaybackTypes::StoppedState;

    const auto logEvent = [&diagnosticClock](const QString &eventText) {
        const double elapsedMs = static_cast<double>(
            diagnosticClock.nsecsElapsed()) / 1000000.0;
        QTextStream output(stderr);
        output << QStringLiteral("[MinimalPlayback +%1ms] %2")
                      .arg(elapsedMs, 0, 'f', 3)
                      .arg(eventText)
               << '\n';
        output.flush();
    };

    QObject::connect(playButton, &QPushButton::clicked,
                     player, &PlaybackTypes::play);
    QObject::connect(pauseButton, &QPushButton::clicked,
                     player, &PlaybackTypes::pause);
    QObject::connect(player, &PlaybackTypes::playbackStateChanged,
                     &window,
                     [&](PlaybackTypes::PlaybackState state) {
        playbackState = state;
        if (state == PlaybackTypes::PlayingState) {
            lastPositionSignalNs = -1;
            lastVideoFrameNs = -1;
        }
        logEvent(QStringLiteral("PLAYBACK_STATE state=%1")
                     .arg(minimalPlaybackStateText(state)));
    });
    QObject::connect(player, &PlaybackTypes::mediaStatusChanged,
                     &window,
                     [&](PlaybackTypes::MediaStatus status) {
        logEvent(QStringLiteral("MEDIA_STATUS status=%1")
                     .arg(minimalMediaStatusText(status)));
    });
    QObject::connect(player, &PlaybackTypes::errorOccurred,
                     &window,
                     [&](PlaybackTypes::Error error, const QString &message) {
        logEvent(QStringLiteral("MEDIA_ERROR code=%1 message=%2")
                     .arg(static_cast<int>(error))
                     .arg(message));
    });
    QObject::connect(player, &PlaybackTypes::bufferProgressChanged,
                     &window,
                     [&](float progress) {
        const float boundedProgress = qBound(0.0F, progress, 1.0F);
        const float change = lastLoggedBufferProgress < 0.0F
            ? 1.0F
            : qAbs(boundedProgress - lastLoggedBufferProgress);
        const bool isBoundary = qFuzzyIsNull(boundedProgress)
            || qFuzzyCompare(boundedProgress, 1.0F);
        if (lastLoggedBufferProgress < 0.0F
            || change >= 0.1F
            || (isBoundary
                && !qFuzzyCompare(boundedProgress + 1.0F,
                                  lastLoggedBufferProgress + 1.0F))) {
            lastLoggedBufferProgress = boundedProgress;
            logEvent(QStringLiteral("BUFFER_PROGRESS value=%1")
                         .arg(boundedProgress, 0, 'f', 2));
        }
    });
    QObject::connect(player, &PlaybackTypes::positionChanged,
                     &window,
                     [&](qint64 position) {
        const qint64 nowNs = diagnosticClock.nsecsElapsed();
        if (lastPositionSignalNs >= 0
            && playbackState == PlaybackTypes::PlayingState) {
            const double intervalMs = static_cast<double>(
                nowNs - lastPositionSignalNs) / 1000000.0;
            if (intervalMs > 250.0) {
                logEvent(QStringLiteral(
                    "POSITION_GAP interval_ms=%1 position_ms=%2")
                             .arg(intervalMs, 0, 'f', 3)
                             .arg(position));
            }
        }
        lastPositionSignalNs = nowNs;

        const qint64 displayedSecond = qMax<qint64>(0, position) / 1000;
        if (displayedSecond != lastDisplayedSecond) {
            lastDisplayedSecond = displayedSecond;
            positionLabel->setText(minimalPositionText(position));
        }
    });
    QObject::connect(videoWidget->videoSink(),
                     &QVideoSink::videoFrameChanged,
                     &window,
                     [&]() {
        const qint64 nowNs = diagnosticClock.nsecsElapsed();
        if (lastVideoFrameNs >= 0
            && playbackState == PlaybackTypes::PlayingState) {
            const double intervalMs = static_cast<double>(
                nowNs - lastVideoFrameNs) / 1000000.0;
            if (intervalMs > 150.0) {
                logEvent(QStringLiteral(
                    "VIDEO_FRAME_GAP interval_ms=%1")
                             .arg(intervalMs, 0, 'f', 3));
            }
        }
        lastVideoFrameNs = nowNs;
    });

    logEvent(QStringLiteral("SOURCE path=%1 services=none")
                 .arg(videoFile.absoluteFilePath()));
    player->setSource(QUrl::fromLocalFile(videoFile.absoluteFilePath()));
    window.show();
    QTimer::singleShot(0, player, &PlaybackTypes::play);
    return application.exec();
}
}
#endif

#ifndef NDEBUG
#include "export/FrameExportService.h"
#include "export/FrameSequenceExportService.h"
#include "export/FrameSequenceVideoService.h"
#include "frame/FrameIndexService.h"
#include "player/VideoPlayerController.h"
#include "transcode/VideoTranscodeService.h"

namespace
{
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

QString frameCountSourceText(FrameCountSource source)
{
    switch (source) {
    case FrameCountSource::Reported:
        return QStringLiteral("reported");
    case FrameCountSource::Estimated:
        return QStringLiteral("estimated");
    case FrameCountSource::Scanned:
        return QStringLiteral("scanned");
    case FrameCountSource::Unknown:
        return QStringLiteral("unknown");
    }

    return QStringLiteral("unknown");
}

void printMediaInfo(const MediaInfo &mediaInfo)
{
    QTextStream output(stdout);
    output << "MEDIA_PROBE_RESULT=success\n"
           << "FILE_PATH=" << mediaInfo.filePath << '\n'
           << "CONTAINER_FORMAT=" << mediaInfo.containerFormat << '\n'
           << "VIDEO_CODEC=" << mediaInfo.videoCodec << '\n'
           << "AUDIO_CODEC=" << mediaInfo.audioCodec << '\n'
           << "WIDTH=" << mediaInfo.width << '\n'
           << "HEIGHT=" << mediaInfo.height << '\n'
           << "AVERAGE_FPS=" << QString::number(mediaInfo.averageFps, 'g', 12) << '\n'
           << "REFERENCE_FPS=" << QString::number(mediaInfo.referenceFps, 'g', 12) << '\n'
           << "DURATION_MS=" << mediaInfo.durationMs << '\n'
           << "OVERALL_BIT_RATE=" << mediaInfo.overallBitRate << '\n'
           << "VIDEO_BIT_RATE=" << mediaInfo.videoBitRate << '\n'
           << "AUDIO_BIT_RATE=" << mediaInfo.audioBitRate << '\n'
           << "FRAME_COUNT=" << mediaInfo.frameCount << '\n'
           << "FRAME_COUNT_SOURCE="
           << frameCountSourceText(mediaInfo.frameCountSource) << '\n';
    output.flush();
}

int runMediaProbeVerification(QApplication &application,
                              const QString &videoPath)
{
    MediaProbeService probeService(runtimeFfprobePath());

    QObject::connect(&probeService, &MediaProbeService::probeSucceeded,
                     &application, [&application](const MediaInfo &mediaInfo) {
        printMediaInfo(mediaInfo);
        application.exit(0);
    });
    QObject::connect(&probeService, &MediaProbeService::probeFailed,
                     &application,
                     [&application](const QString &, const QString &message) {
        QTextStream errorOutput(stderr);
        errorOutput << "MEDIA_PROBE_RESULT=failure\n"
                    << "ERROR=" << message << '\n';
        errorOutput.flush();
        application.exit(1);
    });
    QObject::connect(&probeService, &MediaProbeService::probeCanceled,
                     &application, [&application](const QString &) {
        application.exit(2);
    });

    QTimer::singleShot(0, &probeService, [&probeService, videoPath]() {
        probeService.probe(videoPath);
    });
    return application.exec();
}

bool validateFrameIndex(const FrameIndex &frameIndex, QString *errorMessage)
{
    if (!frameIndex.isComplete || frameIndex.frameTimesUs.isEmpty()) {
        *errorMessage = QStringLiteral("Frame index is incomplete or empty.");
        return false;
    }

    if (frameIndex.frameTimesUs.constFirst() != 0) {
        *errorMessage = QStringLiteral("The first normalized timestamp is not zero.");
        return false;
    }

    if (frameIndex.playbackOffsetUs != 0) {
        *errorMessage = QStringLiteral("The initial playback offset is not zero.");
        return false;
    }

    for (qsizetype index = 1; index < frameIndex.frameTimesUs.size(); ++index) {
        if (frameIndex.frameTimesUs.at(index)
            <= frameIndex.frameTimesUs.at(index - 1)) {
            *errorMessage = QStringLiteral(
                "Normalized timestamps are not strictly increasing.");
            return false;
        }
    }

    const qint64 frameCount = frameIndex.frameTimesUs.size();
    const qint64 lastInternalFrameIndex = frameCount - 1;
    if (toUiFrameNumber(0) != 1
        || toInternalFrameIndex(1) != 0
        || toUiFrameNumber(lastInternalFrameIndex) != frameCount
        || toInternalFrameIndex(frameCount) != lastInternalFrameIndex
        || !isValidUiFrameNumber(1, frameIndex)
        || !isValidUiFrameNumber(frameCount, frameIndex)
        || isValidUiFrameNumber(0, frameIndex)
        || isValidUiFrameNumber(-1, frameIndex)
        || isValidUiFrameNumber(frameCount + 1, frameIndex)) {
        *errorMessage = QStringLiteral("Frame number conversion validation failed.");
        return false;
    }

    const FrameIndex emptyIndex;
    if (isValidUiFrameNumber(1, emptyIndex)
        || frameTimeUsAtUiFrame(emptyIndex, 1) != -1
        || frameTimeMsAtUiFrame(emptyIndex, 1) != -1
        || findInternalFrameAtTime(emptyIndex, 0) != -1) {
        *errorMessage = QStringLiteral(
            "An empty index accepted a UI frame number or playback time.");
        return false;
    }

    if (findInternalFrameAtTime(frameIndex, -1) != 0
        || findInternalFrameAtTime(frameIndex, 0) != 0
        || findInternalFrameAtTime(frameIndex,
                                   frameIndex.frameTimesUs.constLast())
            != lastInternalFrameIndex) {
        *errorMessage = QStringLiteral("Frame-time boundary mapping failed.");
        return false;
    }

    if (frameIndex.frameTimesUs.constLast()
            < std::numeric_limits<qint64>::max()
        && findInternalFrameAtTime(
               frameIndex, frameIndex.frameTimesUs.constLast() + 1)
            != lastInternalFrameIndex) {
        *errorMessage = QStringLiteral("End-of-media frame clamping failed.");
        return false;
    }

    for (qsizetype index = 0; index < frameIndex.frameTimesUs.size(); ++index) {
        const qint64 uiFrameNumber = toUiFrameNumber(index);
        const qint64 frameTimeUs = frameIndex.frameTimesUs.at(index);
        const qint64 expectedFrameTimeMs = frameTimeUs / 1000
            + (frameTimeUs % 1000 > 0 ? 1 : 0);
        if (frameTimeUsAtUiFrame(frameIndex, uiFrameNumber) != frameTimeUs
            || frameTimeMsAtUiFrame(frameIndex, uiFrameNumber)
                != expectedFrameTimeMs) {
            *errorMessage = QStringLiteral(
                "UI frame-to-time conversion validation failed.");
            return false;
        }

        if (findInternalFrameAtTime(frameIndex,
                                    frameTimeUs)
            != index) {
            *errorMessage = QStringLiteral(
                "An exact frame timestamp mapped to the wrong frame.");
            return false;
        }

        if (index + 1 >= frameIndex.frameTimesUs.size()) {
            continue;
        }

        const qint64 currentTimeUs = frameIndex.frameTimesUs.at(index);
        const qint64 nextTimeUs = frameIndex.frameTimesUs.at(index + 1);
        if (nextTimeUs - currentTimeUs > 1
            && findInternalFrameAtTime(frameIndex, nextTimeUs - 1)
                != index) {
            *errorMessage = QStringLiteral(
                "A time between frames did not map to the preceding frame.");
            return false;
        }
    }

    if (frameCount == 250
        && frameIndex.frameTimesUs.size() > 99
        && frameIndex.frameTimesUs.at(1) == 40000
        && frameIndex.frameTimesUs.at(99) == 3960000
        && (frameTimeUsAtUiFrame(frameIndex, 1) != 0
            || frameTimeUsAtUiFrame(frameIndex, 2) != 40000
            || frameTimeUsAtUiFrame(frameIndex, 100) != 3960000
            || frameTimeUsAtUiFrame(frameIndex, 250) != 9960000
            || findInternalFrameAtTime(frameIndex, 40000) != 1
            || findInternalFrameAtTime(frameIndex, 3960000) != 99
            || findInternalFrameAtTime(frameIndex, 39999) != 0)) {
        *errorMessage = QStringLiteral("CFR sample mapping validation failed.");
        return false;
    }

    if (frameTimeUsAtUiFrame(frameIndex, 0) != -1
        || frameTimeUsAtUiFrame(frameIndex, -1) != -1
        || frameTimeUsAtUiFrame(frameIndex, frameCount + 1) != -1
        || frameTimeMsAtUiFrame(frameIndex, 0) != -1
        || frameTimeMsAtUiFrame(frameIndex, frameCount + 1) != -1) {
        *errorMessage = QStringLiteral(
            "An invalid UI frame number produced a frame time.");
        return false;
    }

    return true;
}

void printFrameConversion(QTextStream &output,
                          const FrameIndex &frameIndex,
                          qint64 uiFrameNumber)
{
    if (!isValidUiFrameNumber(uiFrameNumber, frameIndex)) {
        return;
    }

    output << "FRAME_CONVERSION ui=" << uiFrameNumber
           << " internal=" << toInternalFrameIndex(uiFrameNumber)
           << " time_us="
           << frameTimeUsAtUiFrame(frameIndex, uiFrameNumber)
           << " time_ms="
           << frameTimeMsAtUiFrame(frameIndex, uiFrameNumber) << '\n';
}

void printFrameIndex(const FrameIndex &frameIndex)
{
    qint64 minimumIntervalUs = 0;
    qint64 maximumIntervalUs = 0;
    if (frameIndex.frameTimesUs.size() > 1) {
        minimumIntervalUs = std::numeric_limits<qint64>::max();
        for (qsizetype index = 1; index < frameIndex.frameTimesUs.size(); ++index) {
            const qint64 intervalUs = frameIndex.frameTimesUs.at(index)
                - frameIndex.frameTimesUs.at(index - 1);
            minimumIntervalUs = qMin(minimumIntervalUs, intervalUs);
            maximumIntervalUs = qMax(maximumIntervalUs, intervalUs);
        }
    }

    const qint64 frameCount = frameIndex.frameTimesUs.size();
    QTextStream output(stdout);
    output << "FRAME_INDEX_RESULT=success\n"
           << "FILE_PATH=" << frameIndex.filePath << '\n'
           << "FRAME_COUNT=" << frameCount << '\n'
           << "SOURCE_FIRST_FRAME_TIME_US="
           << frameIndex.sourceFirstFrameTimeUs << '\n'
           << "FIRST_FRAME_TIME_US="
           << frameIndex.frameTimesUs.constFirst() << '\n'
           << "LAST_FRAME_TIME_US="
           << frameIndex.frameTimesUs.constLast() << '\n'
           << "MIN_FRAME_INTERVAL_US=" << minimumIntervalUs << '\n'
           << "MAX_FRAME_INTERVAL_US=" << maximumIntervalUs << '\n'
           << "MEDIA_DURATION_US=" << frameIndex.mediaDurationUs << '\n'
           << "PLAYBACK_OFFSET_US=" << frameIndex.playbackOffsetUs << '\n'
           << "IS_COMPLETE=" << (frameIndex.isComplete ? 1 : 0) << '\n'
           << "UI_FIRST_TO_INTERNAL=" << toInternalFrameIndex(1) << '\n'
           << "UI_LAST_FRAME_NUMBER=" << frameCount << '\n'
           << "UI_LAST_TO_INTERNAL="
           << toInternalFrameIndex(frameCount) << '\n'
           << "FRAME_NUMBER_VALIDATION=success\n"
           << "FRAME_TIME_MAPPING_VALIDATION=success\n"
           << "FRAME_TO_TIME_VALIDATION=success\n";

    printFrameConversion(output, frameIndex, 1);
    if (frameCount == 250) {
        printFrameConversion(output, frameIndex, 2);
        printFrameConversion(output, frameIndex, 100);
    } else if (frameCount == 180) {
        printFrameConversion(output, frameIndex, 60);
        printFrameConversion(output, frameIndex, 61);
    } else {
        printFrameConversion(output, frameIndex, (frameCount + 1) / 2);
    }
    printFrameConversion(output, frameIndex, frameCount);
    output.flush();
}

int runFrameIndexVerification(QApplication &application,
                              const QString &videoPath)
{
    FrameIndexService indexService(runtimeFfprobePath());

    QObject::connect(&indexService, &FrameIndexService::indexSucceeded,
                     &application,
                     [&application](const FrameIndex &frameIndex) {
        QString validationError;
        if (!validateFrameIndex(frameIndex, &validationError)) {
            QTextStream errorOutput(stderr);
            errorOutput << "FRAME_INDEX_RESULT=failure\n"
                        << "ERROR=" << validationError << '\n';
            errorOutput.flush();
            application.exit(3);
            return;
        }

        printFrameIndex(frameIndex);
        application.exit(0);
    });
    QObject::connect(&indexService, &FrameIndexService::indexFailed,
                     &application,
                     [&application](const QString &, const QString &message) {
        QTextStream errorOutput(stderr);
        errorOutput << "FRAME_INDEX_RESULT=failure\n"
                    << "ERROR=" << message << '\n';
        errorOutput.flush();
        application.exit(1);
    });
    QObject::connect(&indexService, &FrameIndexService::indexCanceled,
                     &application, [&application](const QString &) {
        application.exit(2);
    });

    QTimer::singleShot(0, &indexService, [&indexService, videoPath]() {
        indexService.buildIndex(videoPath);
    });
    return application.exec();
}

struct FrameSeekVerificationState
{
    FrameIndex frameIndex;
    QVector<qint64> targetUiFrames;
    qsizetype targetIndex = 0;
    qint64 actualPositionMs = 0;
    bool isIndexReady = false;
    bool isMediaReady = false;
    bool isStarted = false;
    bool isFinished = false;
    int mismatchCount = 0;
};

QVector<qint64> frameSeekTargets(const FrameIndex &frameIndex)
{
    const qint64 frameCount = frameIndex.frameTimesUs.size();
    if (frameCount == 250) {
        return {1, 2, 100, 250};
    }

    if (frameCount == 180) {
        return {1, 60, 61, 180};
    }

    if (frameCount == 200) {
        return {1, 100, 200};
    }

    return {1, (frameCount + 1) / 2, frameCount};
}

int runFrameSeekVerification(QApplication &application,
                             const QString &videoPath)
{
    FrameIndexService indexService(runtimeFfprobePath());
    VideoPlayerController playerController;
    QTimer verificationTimeout;
    FrameSeekVerificationState state;

    verificationTimeout.setSingleShot(true);

    const auto finishWithError = [&](int exitCode, const QString &message) {
        if (state.isFinished) {
            return;
        }

        state.isFinished = true;
        verificationTimeout.stop();
        indexService.cancel();
        QTextStream errorOutput(stderr);
        errorOutput << "FRAME_SEEK_RESULT=failure\n"
                    << "ERROR=" << message << '\n';
        errorOutput.flush();
        application.exit(exitCode);
    };

    std::function<void()> runNextTarget;
    std::function<void()> startWhenReady;

    runNextTarget = [&]() {
        if (state.isFinished) {
            return;
        }

        if (state.targetIndex >= state.targetUiFrames.size()) {
            state.isFinished = true;
            verificationTimeout.stop();
            QTextStream output(stdout);
            output << "FRAME_SEEK_RESULT=success\n"
                   << "MISMATCH_COUNT=" << state.mismatchCount << '\n';
            output.flush();
            application.exit(0);
            return;
        }

        const qint64 targetUiFrame =
            state.targetUiFrames.at(state.targetIndex);
        if (!isValidUiFrameNumber(targetUiFrame, state.frameIndex)) {
            finishWithError(3, QStringLiteral("Invalid Debug seek target."));
            return;
        }

        const qint64 targetInternalFrame =
            toInternalFrameIndex(targetUiFrame);
        const qint64 targetTimeUs = frameTimeUsAtUiFrame(
            state.frameIndex, targetUiFrame);
        const qint64 targetTimeMs = frameTimeMsAtUiFrame(
            state.frameIndex, targetUiFrame);

        playerController.pause();
        playerController.setPosition(targetTimeMs);

        QTimer::singleShot(800, &application, [&, targetUiFrame,
                                               targetInternalFrame,
                                               targetTimeUs,
                                               targetTimeMs]() {
            if (state.isFinished) {
                return;
            }

            const qint64 safePositionMs = qBound<qint64>(
                0,
                state.actualPositionMs,
                std::numeric_limits<qint64>::max() / 1000);
            const qint64 mappedInternalFrame = findInternalFrameAtTime(
                state.frameIndex, safePositionMs * 1000);
            const qint64 mappedUiFrame = toUiFrameNumber(
                mappedInternalFrame);
            const qint64 deltaMs = state.actualPositionMs - targetTimeMs;
            const bool isMatch = mappedUiFrame == targetUiFrame;
            if (!isMatch) {
                ++state.mismatchCount;
            }

            QTextStream output(stdout);
            output << "FRAME_SEEK_SAMPLE"
                   << " target_ui=" << targetUiFrame
                   << " target_internal=" << targetInternalFrame
                   << " target_us=" << targetTimeUs
                   << " target_ms=" << targetTimeMs
                   << " actual_ms=" << state.actualPositionMs
                   << " delta_ms=" << deltaMs
                   << " mapped_ui=" << mappedUiFrame
                   << " match=" << (isMatch ? 1 : 0) << '\n';
            output.flush();

            ++state.targetIndex;
            runNextTarget();
        });
    };

    startWhenReady = [&]() {
        if (state.isFinished
            || state.isStarted
            || !state.isIndexReady
            || !state.isMediaReady) {
            return;
        }

        state.isStarted = true;
        state.targetUiFrames = frameSeekTargets(state.frameIndex);
        QTimer::singleShot(0, &application, [&runNextTarget]() {
            runNextTarget();
        });
    };

    QObject::connect(&indexService, &FrameIndexService::indexSucceeded,
                     &application,
                     [&](const FrameIndex &frameIndex) {
        QString validationError;
        if (!validateFrameIndex(frameIndex, &validationError)) {
            finishWithError(3, validationError);
            return;
        }

        state.frameIndex = frameIndex;
        state.isIndexReady = true;
        startWhenReady();
    });
    QObject::connect(&indexService, &FrameIndexService::indexFailed,
                     &application,
                     [&](const QString &, const QString &message) {
        finishWithError(1, message);
    });
    QObject::connect(&indexService, &FrameIndexService::indexCanceled,
                     &application, [&](const QString &) {
        finishWithError(2, QStringLiteral("Frame index was canceled."));
    });
    QObject::connect(&playerController,
                     &VideoPlayerController::positionChanged,
                     &application, [&](qint64 position) {
        state.actualPositionMs = qMax<qint64>(0, position);
    });
    QObject::connect(&playerController,
                     &VideoPlayerController::mediaStatusChanged,
                     &application, [&](PlaybackTypes::MediaStatus status) {
        if (status == PlaybackTypes::LoadedMedia
            || status == PlaybackTypes::BufferingMedia
            || status == PlaybackTypes::BufferedMedia) {
            state.isMediaReady = true;
            startWhenReady();
        } else if (status == PlaybackTypes::InvalidMedia) {
            finishWithError(1, QStringLiteral("QMediaPlayer rejected the media."));
        }
    });
    QObject::connect(&playerController,
                     &VideoPlayerController::errorOccurred,
                     &application,
                     [&](PlaybackTypes::Error, const QString &message) {
        finishWithError(1, message.isEmpty()
                               ? QStringLiteral("QMediaPlayer reported an error.")
                               : message);
    });
    QObject::connect(&verificationTimeout, &QTimer::timeout,
                     &application, [&]() {
        finishWithError(1, QStringLiteral(
            "Frame seek verification timed out."));
    });

    verificationTimeout.start(30000);
    QTimer::singleShot(0, &application, [&]() {
        playerController.loadVideo(videoPath);
        indexService.buildIndex(videoPath);
    });
    return application.exec();
}

bool validateFrameExportFailures(const FrameIndex &frameIndex,
                                 const QString &outputPath)
{
    FrameExportService validationService(runtimeFfmpegPath());
    int failureCount = 0;
    bool didUnexpectedlyStart = false;
    QObject::connect(&validationService,
                     &FrameExportService::exportStarted,
                     &validationService,
                     [&](const QString &, qint64, const QString &) {
        didUnexpectedlyStart = true;
    });
    QObject::connect(&validationService,
                     &FrameExportService::exportFailed,
                     &validationService,
                     [&](const QString &, qint64, const QString &message) {
        if (!message.isEmpty()) {
            ++failureCount;
        }
    });

    const QFileInfo outputFile(outputPath);
    const QDir outputDirectory(outputFile.absolutePath());
    const QString validationBase = outputDirectory.filePath(
        QStringLiteral("frame-export-validation"));

    FrameIndex incompleteIndex = frameIndex;
    incompleteIndex.isComplete = false;
    validationService.exportFrame(incompleteIndex,
                                  1,
                                  validationBase + QStringLiteral(".png"));

    FrameIndex missingInputIndex = frameIndex;
    missingInputIndex.filePath = outputDirectory.filePath(
        QStringLiteral("missing-%1.mp4")
            .arg(QUuid::createUuid().toString(QUuid::WithoutBraces)));
    validationService.exportFrame(missingInputIndex,
                                  1,
                                  validationBase + QStringLiteral(".png"));

    validationService.exportFrame(frameIndex,
                                  1,
                                  validationBase + QStringLiteral(".bmp"));
    validationService.exportFrame(frameIndex,
                                  1,
                                  validationBase);
    validationService.exportFrame(frameIndex,
                                  0,
                                  validationBase + QStringLiteral(".png"));
    validationService.exportFrame(frameIndex,
                                  -1,
                                  validationBase + QStringLiteral(".png"));
    validationService.exportFrame(
        frameIndex,
        static_cast<qint64>(frameIndex.frameTimesUs.size()) + 1,
        validationBase + QStringLiteral(".png"));

    return failureCount == 7
        && !didUnexpectedlyStart
        && !validationService.isRunning();
}

int runFrameExportVerification(QApplication &application,
                               const QString &videoPath,
                               qint64 uiFrameNumber,
                               const QString &outputPath)
{
    FrameIndexService indexService(runtimeFfprobePath());
    FrameExportService exportService(runtimeFfmpegPath());
    qint64 internalFrameIndex = -1;
    bool validationChecksPassed = false;

    QObject::connect(&indexService, &FrameIndexService::indexSucceeded,
                     &application,
                     [&](const FrameIndex &frameIndex) {
        validationChecksPassed = validateFrameExportFailures(frameIndex,
                                                              outputPath);
        if (!validationChecksPassed) {
            QTextStream errorOutput(stderr);
            errorOutput << "FRAME_EXPORT_RESULT=failure\n"
                        << "ERROR=Frame export validation checks failed.\n";
            errorOutput.flush();
            application.exit(3);
            return;
        }

        internalFrameIndex = isValidUiFrameNumber(uiFrameNumber, frameIndex)
            ? toInternalFrameIndex(uiFrameNumber)
            : -1;
        exportService.exportFrame(frameIndex, uiFrameNumber, outputPath);
    });
    QObject::connect(&indexService, &FrameIndexService::indexFailed,
                     &application,
                     [&](const QString &, const QString &message) {
        QTextStream errorOutput(stderr);
        errorOutput << "FRAME_EXPORT_RESULT=failure\n"
                    << "ERROR=Frame index failed: " << message << '\n';
        errorOutput.flush();
        application.exit(1);
    });
    QObject::connect(&indexService, &FrameIndexService::indexCanceled,
                     &application, [&](const QString &) {
        application.exit(2);
    });
    QObject::connect(&exportService, &FrameExportService::exportProgress,
                     &application,
                     [](qint64 frameNumber, qint64 outputFrameCount) {
        QTextStream output(stdout);
        output << "FRAME_EXPORT_PROGRESS ui=" << frameNumber
               << " output_frames=" << outputFrameCount << '\n';
        output.flush();
    });
    QObject::connect(&exportService, &FrameExportService::exportSucceeded,
                     &application,
                     [&](const QString &inputPath,
                         qint64 frameNumber,
                         const QString &finalOutputPath) {
        const QFileInfo outputFile(finalOutputPath);
        QTextStream output(stdout);
        output << "FRAME_EXPORT_RESULT=success\n"
               << "UI_FRAME_NUMBER=" << frameNumber << '\n'
               << "INTERNAL_FRAME_INDEX=" << internalFrameIndex << '\n'
               << "INPUT_PATH=" << inputPath << '\n'
               << "OUTPUT_PATH=" << finalOutputPath << '\n'
               << "OUTPUT_SIZE=" << outputFile.size() << '\n'
               << "FFMPEG_EXIT_CODE=0\n"
               << "FFMPEG_EXIT_STATUS=normal\n"
               << "VALIDATION_FAILURE_CHECKS="
               << (validationChecksPassed ? "success" : "failure") << '\n';
        output.flush();
        application.exit(outputFile.size() > 0 ? 0 : 3);
    });
    QObject::connect(&exportService, &FrameExportService::exportFailed,
                     &application,
                     [&](const QString &inputPath,
                         qint64 frameNumber,
                         const QString &message) {
        QTextStream errorOutput(stderr);
        errorOutput << "FRAME_EXPORT_RESULT=failure\n"
                    << "UI_FRAME_NUMBER=" << frameNumber << '\n'
                    << "INTERNAL_FRAME_INDEX=" << internalFrameIndex << '\n'
                    << "INPUT_PATH=" << inputPath << '\n'
                    << "ERROR=" << message << '\n';
        errorOutput.flush();
        application.exit(1);
    });
    QObject::connect(&exportService, &FrameExportService::exportCanceled,
                     &application,
                     [&](const QString &, qint64) {
        application.exit(2);
    });

    QTimer::singleShot(0, &indexService, [&]() {
        indexService.buildIndex(videoPath);
    });
    return application.exec();
}

struct SequenceOutputSummary
{
    qint64 pngCount = 0;
    qint64 csvDataRows = 0;
    qint64 firstSourceTimeUs = 0;
    qint64 firstSequenceTimeUs = 0;
    qint64 firstDurationUs = 0;
    qint64 lastSourceTimeUs = 0;
    qint64 lastSequenceTimeUs = 0;
    qint64 lastDurationUs = 0;
    QString firstFileName;
    QString lastFileName;
    QSize imageSize;
};

struct SequenceFailureValidation
{
    int failureCount = 0;
    bool isPassed = false;
    bool isUnwritableCheckExecuted = false;
};

QString sequenceFrameFileName(qint64 uiFrameNumber)
{
    return QStringLiteral("frame_%1.png")
        .arg(uiFrameNumber, 6, 10, QLatin1Char('0'));
}

bool checkedSequenceAdd(qint64 left, qint64 right, qint64 *result)
{
    if ((right > 0
         && left > std::numeric_limits<qint64>::max() - right)
        || (right < 0
            && left < std::numeric_limits<qint64>::min() - right)) {
        return false;
    }

    *result = left + right;
    return true;
}

bool checkedSequenceSubtract(qint64 left,
                             qint64 right,
                             qint64 *result)
{
    if ((right > 0
         && left < std::numeric_limits<qint64>::min() + right)
        || (right < 0
            && left > std::numeric_limits<qint64>::max() + right)) {
        return false;
    }

    *result = left - right;
    return true;
}

bool expectedFrameDurationUs(const FrameIndex &frameIndex,
                             qint64 internalFrame,
                             qint64 *durationUs)
{
    const qint64 frameCount = static_cast<qint64>(
        frameIndex.frameTimesUs.size());
    const qint64 frameTime = frameIndex.frameTimesUs.at(
        static_cast<qsizetype>(internalFrame));
    if (internalFrame + 1 < frameCount) {
        return checkedSequenceSubtract(
                   frameIndex.frameTimesUs.at(
                       static_cast<qsizetype>(internalFrame + 1)),
                   frameTime,
                   durationUs)
            && *durationUs > 0;
    }

    if (frameIndex.mediaDurationUs > frameTime) {
        return checkedSequenceSubtract(frameIndex.mediaDurationUs,
                                       frameTime,
                                       durationUs)
            && *durationUs > 0;
    }

    if (internalFrame <= 0) {
        return false;
    }

    return checkedSequenceSubtract(
               frameTime,
               frameIndex.frameTimesUs.at(
                   static_cast<qsizetype>(internalFrame - 1)),
               durationUs)
        && *durationUs > 0;
}

bool validateSequenceOutput(const FrameIndex &frameIndex,
                            qint64 startUiFrame,
                            qint64 endUiFrame,
                            const QString &outputDirectory,
                            SequenceOutputSummary *summary,
                            QString *errorMessage)
{
    const QDir directory(outputDirectory);
    if (!directory.exists()) {
        *errorMessage = QStringLiteral("Final output directory is missing.");
        return false;
    }

    const qint64 startInternalFrame = toInternalFrameIndex(startUiFrame);
    const qint64 endInternalFrame = toInternalFrameIndex(endUiFrame);
    const qint64 expectedCount = endUiFrame - startUiFrame + 1;
    const QStringList pngFiles = directory.entryList(
        {QStringLiteral("frame_*.png")}, QDir::Files, QDir::Name);
    if (pngFiles.size() != expectedCount) {
        *errorMessage = QStringLiteral("Unexpected PNG count.");
        return false;
    }

    QSize expectedImageSize;
    for (qint64 offset = 0; offset < expectedCount; ++offset) {
        const qint64 internalFrame = startInternalFrame + offset;
        const qint64 uiFrame = toUiFrameNumber(internalFrame);
        const QString expectedFileName = sequenceFrameFileName(uiFrame);
        if (pngFiles.at(static_cast<qsizetype>(offset))
            != expectedFileName) {
            *errorMessage = QStringLiteral("PNG file names are not continuous.");
            return false;
        }

        const QString framePath = directory.filePath(expectedFileName);
        const QFileInfo frameFile(framePath);
        QImageReader imageReader(framePath);
        const QSize imageSize = imageReader.size();
        if (!frameFile.exists()
            || frameFile.size() <= 0
            || !imageSize.isValid()) {
            *errorMessage = QStringLiteral("PNG validation failed.");
            return false;
        }

        if (!expectedImageSize.isValid()) {
            expectedImageSize = imageSize;
        } else if (imageSize != expectedImageSize) {
            *errorMessage = QStringLiteral("PNG dimensions are inconsistent.");
            return false;
        }
    }

    QFile csvFile(directory.filePath(QStringLiteral("frame_index.csv")));
    if (!csvFile.open(QIODevice::ReadOnly | QIODevice::Text)) {
        *errorMessage = QStringLiteral("frame_index.csv is missing.");
        return false;
    }

    const QStringList csvLines = QString::fromUtf8(csvFile.readAll())
                                     .split(QLatin1Char('\n'),
                                            Qt::SkipEmptyParts);
    const QString expectedHeader = QStringLiteral(
        "ui_frame,internal_index,source_time_us,sequence_time_us,duration_us,file_name");
    if (csvLines.isEmpty()
        || csvLines.first() != expectedHeader
        || csvLines.size() != expectedCount + 1) {
        *errorMessage = QStringLiteral("CSV row count or header is invalid.");
        return false;
    }

    const qint64 firstFrameTime = frameIndex.frameTimesUs.at(
        static_cast<qsizetype>(startInternalFrame));
    for (qint64 offset = 0; offset < expectedCount; ++offset) {
        const qint64 internalFrame = startInternalFrame + offset;
        const qint64 uiFrame = toUiFrameNumber(internalFrame);
        const qint64 normalizedTime = frameIndex.frameTimesUs.at(
            static_cast<qsizetype>(internalFrame));
        qint64 sourceTime = 0;
        qint64 sequenceTime = 0;
        qint64 durationUs = 0;
        if (!checkedSequenceAdd(frameIndex.sourceFirstFrameTimeUs,
                                normalizedTime,
                                &sourceTime)
            || !checkedSequenceSubtract(normalizedTime,
                                        firstFrameTime,
                                        &sequenceTime)
            || !expectedFrameDurationUs(frameIndex,
                                        internalFrame,
                                        &durationUs)) {
            *errorMessage = QStringLiteral(
                "Expected CSV timing calculation failed.");
            return false;
        }

        const QStringList values = csvLines.at(
            static_cast<qsizetype>(offset + 1)).split(QLatin1Char(','));
        if (values.size() != 6
            || values.at(0).toLongLong() != uiFrame
            || values.at(1).toLongLong() != internalFrame
            || values.at(2).toLongLong() != sourceTime
            || values.at(3).toLongLong() != sequenceTime
            || values.at(4).toLongLong() != durationUs
            || values.at(4).toLongLong() <= 0
            || values.at(5) != sequenceFrameFileName(uiFrame)) {
            *errorMessage = QStringLiteral("CSV content does not match FrameIndex.");
            return false;
        }

        if (offset == 0) {
            summary->firstSourceTimeUs = sourceTime;
            summary->firstSequenceTimeUs = sequenceTime;
            summary->firstDurationUs = durationUs;
        }
        if (offset == expectedCount - 1) {
            summary->lastSourceTimeUs = sourceTime;
            summary->lastSequenceTimeUs = sequenceTime;
            summary->lastDurationUs = durationUs;
        }
    }

    summary->pngCount = pngFiles.size();
    summary->csvDataRows = csvLines.size() - 1;
    summary->firstFileName = sequenceFrameFileName(startUiFrame);
    summary->lastFileName = sequenceFrameFileName(endUiFrame);
    summary->imageSize = expectedImageSize;
    return endInternalFrame >= startInternalFrame;
}

SequenceFailureValidation validateFrameSequenceExportFailures(
    const FrameIndex &frameIndex,
    const QString &outputDirectory)
{
    SequenceFailureValidation result;
    const QFileInfo requestedOutput(outputDirectory);
    const QDir requestedParent(requestedOutput.absolutePath());
    QTemporaryDir validationRoot(requestedParent.filePath(
        QStringLiteral(".videomagic-sequence-validation-XXXXXX")));
    if (!validationRoot.isValid()) {
        return result;
    }

    FrameSequenceExportService validationService(runtimeFfmpegPath());
    bool didUnexpectedlyStart = false;
    QObject::connect(
        &validationService,
        &FrameSequenceExportService::exportStarted,
        &validationService,
        [&](const QString &, qint64, qint64, const QString &) {
            didUnexpectedlyStart = true;
        });
    QObject::connect(
        &validationService,
        &FrameSequenceExportService::exportFailed,
        &validationService,
        [&](const QString &, qint64, qint64, const QString &message) {
            if (!message.isEmpty()) {
                ++result.failureCount;
            }
        });

    const QDir rootDirectory(validationRoot.path());
    QStringList outputsThatMustNotExist;
    const auto verifyFailure = [&](const FrameIndex &testIndex,
                                   qint64 startFrame,
                                   qint64 endFrame,
                                   const QString &directoryPath) {
        outputsThatMustNotExist.append(directoryPath);
        validationService.exportRange(testIndex,
                                      startFrame,
                                      endFrame,
                                      directoryPath);
    };

    FrameIndex incompleteIndex = frameIndex;
    incompleteIndex.isComplete = false;
    verifyFailure(incompleteIndex,
                  1,
                  1,
                  rootDirectory.filePath(QStringLiteral("incomplete")));

    FrameIndex missingInputIndex = frameIndex;
    missingInputIndex.filePath = rootDirectory.filePath(
        QStringLiteral("missing-input.mp4"));
    verifyFailure(missingInputIndex,
                  1,
                  1,
                  rootDirectory.filePath(QStringLiteral("missing-input")));

    verifyFailure(frameIndex,
                  0,
                  1,
                  rootDirectory.filePath(QStringLiteral("start-zero")));
    verifyFailure(
        frameIndex,
        1,
        static_cast<qint64>(frameIndex.frameTimesUs.size()) + 1,
        rootDirectory.filePath(QStringLiteral("end-too-large")));
    verifyFailure(frameIndex,
                  2,
                  1,
                  rootDirectory.filePath(QStringLiteral("reversed")));
    verifyFailure(frameIndex,
                  1,
                  1,
                  rootDirectory.filePath(
                      QStringLiteral("missing-parent/output")));

    const QString nonemptyPath = rootDirectory.filePath(
        QStringLiteral("nonempty"));
    rootDirectory.mkdir(QStringLiteral("nonempty"));
    QFile markerFile(QDir(nonemptyPath).filePath(QStringLiteral("keep.txt")));
    if (markerFile.open(QIODevice::WriteOnly | QIODevice::Text)) {
        markerFile.write("keep\n");
        markerFile.close();
    }
    validationService.exportRange(frameIndex, 1, 1, nonemptyPath);

    const QString unwritablePath = rootDirectory.filePath(
        QStringLiteral("unwritable"));
    rootDirectory.mkdir(QStringLiteral("unwritable"));
    const QFileDevice::Permissions originalPermissions = QFile::permissions(
        unwritablePath);
    QFile::setPermissions(unwritablePath,
                          QFileDevice::ReadOwner | QFileDevice::ExeOwner);
    if (!QFileInfo(unwritablePath).isWritable()) {
        result.isUnwritableCheckExecuted = true;
        validationService.exportRange(frameIndex, 1, 1, unwritablePath);
    }
    QFile::setPermissions(unwritablePath, originalPermissions);

    bool noUnexpectedOutput = true;
    for (const QString &path : outputsThatMustNotExist) {
        if (QFileInfo::exists(path)) {
            noUnexpectedOutput = false;
            break;
        }
    }
    const bool noTemporaryDirectory = rootDirectory.entryList(
        {QStringLiteral(".videomagic-sequence-*")},
        QDir::Dirs | QDir::NoDotAndDotDot).isEmpty();
    const int expectedFailureCount = result.isUnwritableCheckExecuted ? 8 : 7;
    result.isPassed = result.failureCount == expectedFailureCount
        && !didUnexpectedlyStart
        && !validationService.isRunning()
        && noUnexpectedOutput
        && noTemporaryDirectory
        && markerFile.exists();
    return result;
}

int runFrameSequenceExportVerification(QApplication &application,
                                       const QString &videoPath,
                                       qint64 startUiFrame,
                                       qint64 endUiFrame,
                                       const QString &outputDirectory)
{
    FrameIndexService indexService(runtimeFfprobePath());
    FrameSequenceExportService exportService(runtimeFfmpegPath());
    QTimer verificationTimeout;
    verificationTimeout.setSingleShot(true);
    FrameIndex verifiedFrameIndex;
    qint64 startInternalFrame = -1;
    qint64 endInternalFrame = -1;
    SequenceFailureValidation failureValidation;

    const auto finishWithError = [&](int exitCode,
                                     const QString &message) {
        verificationTimeout.stop();
        indexService.cancel();
        exportService.cancel();
        QTextStream errorOutput(stderr);
        errorOutput << "FRAME_SEQUENCE_EXPORT_RESULT=failure\n"
                    << "START_UI_FRAME=" << startUiFrame << '\n'
                    << "END_UI_FRAME=" << endUiFrame << '\n'
                    << "ERROR=" << message << '\n';
        errorOutput.flush();
        application.exit(exitCode);
    };

    QObject::connect(
        &indexService,
        &FrameIndexService::indexSucceeded,
        &application,
        [&](const FrameIndex &frameIndex) {
            failureValidation = validateFrameSequenceExportFailures(
                frameIndex, outputDirectory);
            if (!failureValidation.isPassed) {
                finishWithError(3,
                                QStringLiteral(
                                    "Sequence export validation checks failed."));
                return;
            }

            verifiedFrameIndex = frameIndex;
            startInternalFrame = isValidUiFrameNumber(startUiFrame, frameIndex)
                ? toInternalFrameIndex(startUiFrame)
                : -1;
            endInternalFrame = isValidUiFrameNumber(endUiFrame, frameIndex)
                ? toInternalFrameIndex(endUiFrame)
                : -1;
            exportService.exportRange(frameIndex,
                                      startUiFrame,
                                      endUiFrame,
                                      outputDirectory);
        });
    QObject::connect(
        &indexService,
        &FrameIndexService::indexFailed,
        &application,
        [&](const QString &, const QString &message) {
            finishWithError(1,
                            QStringLiteral("Frame index failed: ") + message);
        });
    QObject::connect(
        &indexService,
        &FrameIndexService::indexCanceled,
        &application,
        [&](const QString &) {
            finishWithError(2,
                            QStringLiteral("Frame index was canceled."));
        });
    QObject::connect(
        &exportService,
        &FrameSequenceExportService::exportProgress,
        &application,
        [](qint64 exportedCount,
           qint64 totalCount,
           qint64 currentUiFrame) {
            QTextStream output(stdout);
            output << "FRAME_SEQUENCE_EXPORT_PROGRESS="
                   << exportedCount << '/' << totalCount
                   << " CURRENT_UI_FRAME=" << currentUiFrame << '\n';
            output.flush();
        });
    QObject::connect(
        &exportService,
        &FrameSequenceExportService::exportSucceeded,
        &application,
        [&](const QString &inputPath,
            qint64 returnedStartUiFrame,
            qint64 returnedEndUiFrame,
            const QString &finalOutputDirectory) {
            SequenceOutputSummary summary;
            QString validationError;
            const bool outputIsValid = validateSequenceOutput(
                verifiedFrameIndex,
                returnedStartUiFrame,
                returnedEndUiFrame,
                finalOutputDirectory,
                &summary,
                &validationError);
            verificationTimeout.stop();
            QTextStream output(stdout);
            output << "FRAME_SEQUENCE_EXPORT_RESULT="
                   << (outputIsValid ? "success" : "failure") << '\n'
                   << "INPUT_PATH=" << inputPath << '\n'
                   << "OUTPUT_DIRECTORY=" << finalOutputDirectory << '\n'
                   << "START_UI_FRAME=" << returnedStartUiFrame << '\n'
                   << "END_UI_FRAME=" << returnedEndUiFrame << '\n'
                   << "START_INTERNAL_FRAME=" << startInternalFrame << '\n'
                   << "END_INTERNAL_FRAME=" << endInternalFrame << '\n'
                   << "EXPECTED_COUNT="
                   << returnedEndUiFrame - returnedStartUiFrame + 1 << '\n'
                   << "ACTUAL_PNG_COUNT=" << summary.pngCount << '\n'
                   << "CSV_DATA_ROWS=" << summary.csvDataRows << '\n'
                   << "FIRST_SOURCE_TIME_US="
                   << summary.firstSourceTimeUs << '\n'
                   << "FIRST_SEQUENCE_TIME_US="
                   << summary.firstSequenceTimeUs << '\n'
                   << "FIRST_DURATION_US="
                   << summary.firstDurationUs << '\n'
                   << "LAST_SOURCE_TIME_US="
                   << summary.lastSourceTimeUs << '\n'
                   << "LAST_SEQUENCE_TIME_US="
                   << summary.lastSequenceTimeUs << '\n'
                   << "LAST_DURATION_US="
                   << summary.lastDurationUs << '\n'
                   << "FIRST_FILE=" << summary.firstFileName << '\n'
                   << "LAST_FILE=" << summary.lastFileName << '\n'
                   << "WIDTH=" << summary.imageSize.width() << '\n'
                   << "HEIGHT=" << summary.imageSize.height() << '\n'
                   << "FFMPEG_EXIT_CODE=0\n"
                   << "FFMPEG_EXIT_STATUS=normal\n"
                   << "VALIDATION_FAILURE_COUNT="
                   << failureValidation.failureCount << '\n'
                   << "UNWRITABLE_CHECK_EXECUTED="
                   << (failureValidation.isUnwritableCheckExecuted
                           ? "true" : "false") << '\n';
            if (!outputIsValid) {
                output << "ERROR=" << validationError << '\n';
            }
            output.flush();
            application.exit(outputIsValid ? 0 : 3);
        });
    QObject::connect(
        &exportService,
        &FrameSequenceExportService::exportFailed,
        &application,
        [&](const QString &, qint64, qint64, const QString &message) {
            finishWithError(1, message);
        });
    QObject::connect(
        &exportService,
        &FrameSequenceExportService::exportCanceled,
        &application,
        [&](const QString &, qint64, qint64) {
            finishWithError(2, QStringLiteral("Sequence export was canceled."));
        });
    QObject::connect(&verificationTimeout,
                     &QTimer::timeout,
                     &application,
                     [&]() {
        finishWithError(1,
                        QStringLiteral(
                            "Sequence export verification timed out."));
    });

    verificationTimeout.start(180000);
    QTimer::singleShot(0, &indexService, [&]() {
        indexService.buildIndex(videoPath);
    });
    return application.exec();
}

enum class SequenceVideoVerificationMode
{
    Normal,
    Cancel,
    Supersede
};

int runFrameSequenceVideoVerification(
    QApplication &application,
    const QString &sequenceDirectory,
    const QString &outputFilePath,
    SequenceVideoVerificationMode mode,
    const QString &replacementSequenceDirectory = QString(),
    const QString &replacementOutputFilePath = QString(),
    const QString &ffmpegPathOverride = QString(),
    const QString &ffprobePathOverride = QString())
{
    FrameSequenceVideoService service(
        ffmpegPathOverride.isEmpty()
            ? runtimeFfmpegPath()
            : ffmpegPathOverride,
        ffprobePathOverride.isEmpty()
            ? runtimeFfprobePath()
            : ffprobePathOverride);
    QTimer verificationTimeout;
    verificationTimeout.setSingleShot(true);
    bool didRequestStopOrReplacement = false;
    bool isFinished = false;

    const auto finish = [&](int exitCode,
                            const QString &result,
                            const QString &message = QString()) {
        if (isFinished) {
            return;
        }
        isFinished = true;
        verificationTimeout.stop();
        QTextStream output(exitCode == 0 ? stdout : stderr);
        output << "FRAME_SEQUENCE_VIDEO_RESULT=" << result << '\n';
        if (!message.isEmpty()) {
            output << "ERROR=" << message << '\n';
        }
        output.flush();
        application.exit(exitCode);
    };

    QObject::connect(
        &service,
        &FrameSequenceVideoService::videoCreationStarted,
        &application,
        [&](const QString &inputDirectory,
            const QString &outputPath,
            qint64 totalFrames,
            qint64 totalDurationUs) {
            QTextStream output(stdout);
            output << "FRAME_SEQUENCE_VIDEO_STARTED=1\n"
                   << "SEQUENCE_DIRECTORY=" << inputDirectory << '\n'
                   << "OUTPUT_FILE=" << outputPath << '\n'
                   << "EXPECTED_FRAME_COUNT=" << totalFrames << '\n'
                   << "EXPECTED_DURATION_US=" << totalDurationUs << '\n';
            output.flush();

            if (didRequestStopOrReplacement) {
                return;
            }
            if (mode == SequenceVideoVerificationMode::Cancel) {
                didRequestStopOrReplacement = true;
                QTimer::singleShot(0, &service, [&service]() {
                    service.cancel();
                });
            } else if (mode
                       == SequenceVideoVerificationMode::Supersede) {
                didRequestStopOrReplacement = true;
                QTimer::singleShot(
                    0,
                    &service,
                    [&service,
                     replacementSequenceDirectory,
                     replacementOutputFilePath]() {
                    service.createVideo(replacementSequenceDirectory,
                                        replacementOutputFilePath);
                });
            }
        });
    QObject::connect(
        &service,
        &FrameSequenceVideoService::videoCreationProgress,
        &application,
        [](qint64 encodedFrames,
           qint64 totalFrames,
           qint64 outputTimeUs,
           qint64 totalDurationUs) {
            QTextStream output(stdout);
            output << "FRAME_SEQUENCE_VIDEO_PROGRESS="
                   << encodedFrames << '/' << totalFrames
                   << " OUTPUT_TIME_US=" << outputTimeUs
                   << " TOTAL_DURATION_US=" << totalDurationUs << '\n';
            output.flush();
        });
    QObject::connect(
        &service,
        &FrameSequenceVideoService::videoCreationSucceeded,
        &application,
        [&](const QString &inputDirectory,
            const QString &outputPath,
            qint64 totalFrames,
            qint64 expectedDurationUs,
            qint64 actualDurationUs) {
            if (mode == SequenceVideoVerificationMode::Cancel) {
                finish(3,
                       QStringLiteral("unexpected-success"),
                       QStringLiteral("Canceled task unexpectedly succeeded."));
                return;
            }
            if (mode == SequenceVideoVerificationMode::Supersede
                && QFileInfo(outputPath).absoluteFilePath()
                    != QFileInfo(replacementOutputFilePath)
                           .absoluteFilePath()) {
                finish(3,
                       QStringLiteral("unexpected-old-success"),
                       QStringLiteral("Superseded task updated the result."));
                return;
            }

            QTextStream output(stdout);
            output << "SEQUENCE_DIRECTORY=" << inputDirectory << '\n'
                   << "OUTPUT_FILE=" << outputPath << '\n'
                   << "ACTUAL_FRAME_COUNT=" << totalFrames << '\n'
                   << "EXPECTED_DURATION_US=" << expectedDurationUs << '\n'
                   << "ACTUAL_DURATION_US=" << actualDurationUs << '\n';
            output.flush();
            finish(0, QStringLiteral("success"));
        });
    QObject::connect(
        &service,
        &FrameSequenceVideoService::videoCreationFailed,
        &application,
        [&](const QString &,
            const QString &,
            const QString &message) {
            finish(1, QStringLiteral("failure"), message);
        });
    QObject::connect(
        &service,
        &FrameSequenceVideoService::videoCreationCanceled,
        &application,
        [&](const QString &, const QString &) {
            if (mode == SequenceVideoVerificationMode::Cancel) {
                finish(0, QStringLiteral("canceled-as-expected"));
            } else {
                finish(2,
                       QStringLiteral("unexpected-cancel"),
                       QStringLiteral("Video creation was canceled."));
            }
        });
    QObject::connect(&verificationTimeout,
                     &QTimer::timeout,
                     &application,
                     [&]() {
        service.cancel();
        finish(4,
               QStringLiteral("timeout"),
               QStringLiteral("Video verification timed out."));
    });

    verificationTimeout.start(300000);
    QTimer::singleShot(0, &service, [&]() {
        service.createVideo(sequenceDirectory, outputFilePath);
    });
    return application.exec();
}

enum class TranscodeVerificationMode
{
    Normal,
    Cancel,
    Supersede
};

bool parseTranscodeFrameRate(const QString &text, double *frameRate)
{
    const QString normalized = text.trimmed().toLower();
    if (normalized == QStringLiteral("nan")) {
        *frameRate = std::numeric_limits<double>::quiet_NaN();
        return true;
    }
    if (normalized == QStringLiteral("inf")
        || normalized == QStringLiteral("infinity")) {
        *frameRate = std::numeric_limits<double>::infinity();
        return true;
    }

    bool isValid = false;
    const double parsedFrameRate = text.toDouble(&isValid);
    if (!isValid) {
        return false;
    }
    *frameRate = parsedFrameRate;
    return true;
}

bool readTranscodeRequest(const QStringList &arguments,
                          int firstArgumentIndex,
                          VideoTranscodeRequest *request)
{
    if (firstArgumentIndex + 4 >= arguments.size()) {
        return false;
    }

    bool isWidthValid = false;
    bool isHeightValid = false;
    request->inputFilePath = arguments.at(firstArgumentIndex);
    request->outputFilePath = arguments.at(firstArgumentIndex + 1);
    request->targetWidth = arguments.at(firstArgumentIndex + 2).toInt(
        &isWidthValid);
    request->targetHeight = arguments.at(firstArgumentIndex + 3).toInt(
        &isHeightValid);
    return isWidthValid
        && isHeightValid
        && parseTranscodeFrameRate(arguments.at(firstArgumentIndex + 4),
                                   &request->targetFrameRate);
}

int runVideoTranscodeVerification(
    QApplication &application,
    const VideoTranscodeRequest &request,
    TranscodeVerificationMode mode,
    const VideoTranscodeRequest &replacementRequest = {},
    const QString &ffmpegPathOverride = QString(),
    const QString &ffprobePathOverride = QString())
{
    VideoTranscodeService service(
        ffmpegPathOverride.isEmpty()
            ? runtimeFfmpegPath()
            : ffmpegPathOverride,
        ffprobePathOverride.isEmpty()
            ? runtimeFfprobePath()
            : ffprobePathOverride);
    QTimer verificationTimeout;
    verificationTimeout.setSingleShot(true);
    bool didRequestStopOrReplacement = false;
    bool isFinished = false;

    const auto finish = [&](int exitCode,
                            const QString &result,
                            const QString &message = QString()) {
        if (isFinished) {
            return;
        }
        isFinished = true;
        verificationTimeout.stop();
        QTextStream output(exitCode == 0 ? stdout : stderr);
        output << "VIDEO_TRANSCODE_RESULT=" << result << '\n';
        if (!message.isEmpty()) {
            output << "ERROR=" << message << '\n';
        }
        output.flush();
        application.exit(exitCode);
    };

    QObject::connect(
        &service,
        &VideoTranscodeService::transcodeStarted,
        &application,
        [&](const VideoTranscodeRequest &startedRequest,
            qint64 totalDurationUs,
            bool isUpscaling) {
            QTextStream output(stdout);
            output << "VIDEO_TRANSCODE_STARTED=1\n"
                   << "INPUT_FILE=" << startedRequest.inputFilePath << '\n'
                   << "OUTPUT_FILE=" << startedRequest.outputFilePath << '\n'
                   << "TOTAL_DURATION_US=" << totalDurationUs << '\n'
                   << "IS_UPSCALING="
                   << (isUpscaling ? "true" : "false") << '\n';
            output.flush();

            if (didRequestStopOrReplacement) {
                return;
            }
            if (mode == TranscodeVerificationMode::Cancel) {
                didRequestStopOrReplacement = true;
                QTimer::singleShot(0, &service, [&service]() {
                    service.cancel();
                });
            } else if (mode == TranscodeVerificationMode::Supersede) {
                didRequestStopOrReplacement = true;
                QTimer::singleShot(
                    0,
                    &service,
                    [&service, replacementRequest]() {
                    service.transcode(replacementRequest);
                });
            }
        });
    QObject::connect(
        &service,
        &VideoTranscodeService::transcodeProgress,
        &application,
        [](qint64 processedFrames,
           qint64 outputTimeUs,
           qint64 totalDurationUs) {
            QTextStream output(stdout);
            output << "VIDEO_TRANSCODE_PROGRESS_FRAME=" << processedFrames
                   << " OUTPUT_TIME_US=" << outputTimeUs
                   << " TOTAL_DURATION_US=" << totalDurationUs << '\n';
            output.flush();
        });
    QObject::connect(
        &service,
        &VideoTranscodeService::transcodeSucceeded,
        &application,
        [&](const VideoTranscodeRequest &finishedRequest,
            const VideoTranscodeResult &result) {
            if (mode == TranscodeVerificationMode::Cancel) {
                finish(3,
                       QStringLiteral("unexpected-success"),
                       QStringLiteral("Canceled transcode unexpectedly succeeded."));
                return;
            }
            if (mode == TranscodeVerificationMode::Supersede
                && QString::compare(
                       QDir::cleanPath(
                           QFileInfo(finishedRequest.outputFilePath)
                               .absoluteFilePath()),
                       QDir::cleanPath(
                           QFileInfo(replacementRequest.outputFilePath)
                               .absoluteFilePath()),
                       Qt::CaseInsensitive) != 0) {
                finish(3,
                       QStringLiteral("unexpected-old-success"),
                       QStringLiteral("Superseded transcode updated the result."));
                return;
            }

            QTextStream output(stdout);
            output << "INPUT_FILE=" << result.inputFilePath << '\n'
                   << "OUTPUT_FILE=" << result.outputFilePath << '\n'
                   << "CONTAINER=" << result.containerFormat << '\n'
                   << "INPUT_SIZE=" << result.inputWidth << 'x'
                   << result.inputHeight << '\n'
                   << "OUTPUT_SIZE=" << result.outputWidth << 'x'
                   << result.outputHeight << '\n'
                   << "OUTPUT_FRAME_RATE="
                   << QString::number(result.outputFrameRate, 'g', 12)
                   << '\n'
                   << "INPUT_DURATION_US=" << result.inputDurationUs << '\n'
                   << "OUTPUT_DURATION_US=" << result.outputDurationUs << '\n'
                   << "VIDEO_DURATION_US=" << result.videoDurationUs << '\n'
                   << "AUDIO_DURATION_US=" << result.audioDurationUs << '\n'
                   << "OUTPUT_FRAME_COUNT=" << result.outputFrameCount << '\n'
                   << "INPUT_HAS_AUDIO="
                   << (result.inputHasAudio ? "true" : "false") << '\n'
                   << "OUTPUT_HAS_AUDIO="
                   << (result.outputHasAudio ? "true" : "false") << '\n'
                   << "IS_UPSCALING="
                   << (result.isUpscaling ? "true" : "false") << '\n'
                   << "INPUT_LIKELY_VFR="
                   << (result.inputLikelyVfr ? "true" : "false") << '\n'
                   << "OUTPUT_LIKELY_VFR="
                   << (result.outputLikelyVfr ? "true" : "false") << '\n';
            output.flush();
            finish(0, QStringLiteral("success"));
        });
    QObject::connect(
        &service,
        &VideoTranscodeService::transcodeFailed,
        &application,
        [&](const VideoTranscodeRequest &, const QString &message) {
            finish(1, QStringLiteral("failure"), message);
        });
    QObject::connect(
        &service,
        &VideoTranscodeService::transcodeCanceled,
        &application,
        [&](const VideoTranscodeRequest &) {
            if (mode == TranscodeVerificationMode::Cancel) {
                finish(0, QStringLiteral("canceled-as-expected"));
            } else {
                finish(2,
                       QStringLiteral("unexpected-cancel"),
                       QStringLiteral("Transcode was canceled."));
            }
        });
    QObject::connect(&verificationTimeout,
                     &QTimer::timeout,
                     &application,
                     [&]() {
        service.cancel();
        finish(4,
               QStringLiteral("timeout"),
               QStringLiteral("Transcode verification timed out."));
    });

    verificationTimeout.start(300000);
    QTimer::singleShot(0, &service, [&service, request]() {
        service.transcode(request);
    });
    return application.exec();
}
}
#endif

int main(int argc, char *argv[])
{
    SessionLog sessionLog;
    QApplication application(argc, argv);
    sessionLog.start();
    const QStringList arguments = application.arguments();

#if defined(VIDEOMAGIC_PLAYBACK_DIAGNOSTICS) && !defined(VIDEOMAGIC_USE_LIBMPV)
    const int minimalPlaybackIndex = arguments.indexOf(
        QStringLiteral("--minimal-playback"));
    if (minimalPlaybackIndex >= 0) {
        if (minimalPlaybackIndex + 1 >= arguments.size()) {
            QTextStream errorOutput(stderr);
            errorOutput << "Usage: --minimal-playback <video path>\n";
            errorOutput.flush();
            return 2;
        }
        return runMinimalPlayback(application,
                                  arguments.at(minimalPlaybackIndex + 1));
    }
#endif

#ifndef NDEBUG
    const int verifyProbeIndex = arguments.indexOf(
        QStringLiteral("--verify-media-probe"));
    if (verifyProbeIndex >= 0) {
        if (verifyProbeIndex + 1 >= arguments.size()) {
            QTextStream errorOutput(stderr);
            errorOutput << "Missing video path for --verify-media-probe.\n";
            errorOutput.flush();
            return 2;
        }
        return runMediaProbeVerification(application,
                                         arguments.at(verifyProbeIndex + 1));
    }

    const int verifyFrameIndex = arguments.indexOf(
        QStringLiteral("--verify-frame-index"));
    if (verifyFrameIndex >= 0) {
        if (verifyFrameIndex + 1 >= arguments.size()) {
            QTextStream errorOutput(stderr);
            errorOutput << "Missing video path for --verify-frame-index.\n";
            errorOutput.flush();
            return 2;
        }
        return runFrameIndexVerification(application,
                                         arguments.at(verifyFrameIndex + 1));
    }

    const int verifyFrameSeek = arguments.indexOf(
        QStringLiteral("--verify-frame-seek"));
    if (verifyFrameSeek >= 0) {
        if (verifyFrameSeek + 1 >= arguments.size()) {
            QTextStream errorOutput(stderr);
            errorOutput << "Missing video path for --verify-frame-seek.\n";
            errorOutput.flush();
            return 2;
        }
        return runFrameSeekVerification(application,
                                        arguments.at(verifyFrameSeek + 1));
    }

    const int verifyFrameExport = arguments.indexOf(
        QStringLiteral("--verify-frame-export"));
    if (verifyFrameExport >= 0) {
        if (verifyFrameExport + 3 >= arguments.size()) {
            QTextStream errorOutput(stderr);
            errorOutput << "Usage: --verify-frame-export "
                           "<video path> <UI frame number> <output path>\n";
            errorOutput.flush();
            return 2;
        }

        bool isFrameNumberValid = false;
        const qint64 uiFrameNumber = arguments.at(verifyFrameExport + 2)
                                         .toLongLong(&isFrameNumberValid);
        if (!isFrameNumberValid) {
            QTextStream errorOutput(stderr);
            errorOutput << "Invalid UI frame number.\n";
            errorOutput.flush();
            return 2;
        }

        return runFrameExportVerification(
            application,
            arguments.at(verifyFrameExport + 1),
            uiFrameNumber,
            arguments.at(verifyFrameExport + 3));
    }

    const int verifyFrameSequenceExport = arguments.indexOf(
        QStringLiteral("--verify-frame-sequence-export"));
    if (verifyFrameSequenceExport >= 0) {
        if (verifyFrameSequenceExport + 4 >= arguments.size()) {
            QTextStream errorOutput(stderr);
            errorOutput << "Usage: --verify-frame-sequence-export "
                           "<video path> <start UI frame> <end UI frame> "
                           "<output directory>\n";
            errorOutput.flush();
            return 2;
        }

        bool isStartFrameValid = false;
        bool isEndFrameValid = false;
        const qint64 startUiFrame =
            arguments.at(verifyFrameSequenceExport + 2)
                .toLongLong(&isStartFrameValid);
        const qint64 endUiFrame =
            arguments.at(verifyFrameSequenceExport + 3)
                .toLongLong(&isEndFrameValid);
        if (!isStartFrameValid || !isEndFrameValid) {
            QTextStream errorOutput(stderr);
            errorOutput << "Invalid start or end UI frame number.\n";
            errorOutput.flush();
            return 2;
        }

        return runFrameSequenceExportVerification(
            application,
            arguments.at(verifyFrameSequenceExport + 1),
            startUiFrame,
            endUiFrame,
            arguments.at(verifyFrameSequenceExport + 4));
    }

    const int verifyFrameSequenceVideo = arguments.indexOf(
        QStringLiteral("--verify-frame-sequence-video"));
    if (verifyFrameSequenceVideo >= 0) {
        if (verifyFrameSequenceVideo + 2 >= arguments.size()) {
            QTextStream errorOutput(stderr);
            errorOutput << "Usage: --verify-frame-sequence-video "
                           "<sequence directory> <output MP4>\n";
            errorOutput.flush();
            return 2;
        }
        return runFrameSequenceVideoVerification(
            application,
            arguments.at(verifyFrameSequenceVideo + 1),
            arguments.at(verifyFrameSequenceVideo + 2),
            SequenceVideoVerificationMode::Normal);
    }

    const int verifyFrameSequenceVideoCancel = arguments.indexOf(
        QStringLiteral("--verify-frame-sequence-video-cancel"));
    if (verifyFrameSequenceVideoCancel >= 0) {
        if (verifyFrameSequenceVideoCancel + 2 >= arguments.size()) {
            QTextStream errorOutput(stderr);
            errorOutput << "Usage: --verify-frame-sequence-video-cancel "
                           "<sequence directory> <output MP4>\n";
            errorOutput.flush();
            return 2;
        }
        return runFrameSequenceVideoVerification(
            application,
            arguments.at(verifyFrameSequenceVideoCancel + 1),
            arguments.at(verifyFrameSequenceVideoCancel + 2),
            SequenceVideoVerificationMode::Cancel);
    }

    const int verifyFrameSequenceVideoSupersede = arguments.indexOf(
        QStringLiteral("--verify-frame-sequence-video-supersede"));
    if (verifyFrameSequenceVideoSupersede >= 0) {
        if (verifyFrameSequenceVideoSupersede + 4 >= arguments.size()) {
            QTextStream errorOutput(stderr);
            errorOutput << "Usage: --verify-frame-sequence-video-supersede "
                           "<first directory> <first MP4> "
                           "<replacement directory> <replacement MP4>\n";
            errorOutput.flush();
            return 2;
        }
        return runFrameSequenceVideoVerification(
            application,
            arguments.at(verifyFrameSequenceVideoSupersede + 1),
            arguments.at(verifyFrameSequenceVideoSupersede + 2),
            SequenceVideoVerificationMode::Supersede,
            arguments.at(verifyFrameSequenceVideoSupersede + 3),
            arguments.at(verifyFrameSequenceVideoSupersede + 4));
    }

    const int verifyFrameSequenceVideoInvalidFfmpeg = arguments.indexOf(
        QStringLiteral("--verify-frame-sequence-video-invalid-ffmpeg"));
    if (verifyFrameSequenceVideoInvalidFfmpeg >= 0) {
        if (verifyFrameSequenceVideoInvalidFfmpeg + 2
            >= arguments.size()) {
            return 2;
        }
        return runFrameSequenceVideoVerification(
            application,
            arguments.at(verifyFrameSequenceVideoInvalidFfmpeg + 1),
            arguments.at(verifyFrameSequenceVideoInvalidFfmpeg + 2),
            SequenceVideoVerificationMode::Normal,
            QString(),
            QString(),
            QDir(QCoreApplication::applicationDirPath()).filePath(
                QStringLiteral("tools/ffmpeg/bin/missing-ffmpeg.exe")));
    }

    const int verifyFrameSequenceVideoInvalidFfprobe = arguments.indexOf(
        QStringLiteral("--verify-frame-sequence-video-invalid-ffprobe"));
    if (verifyFrameSequenceVideoInvalidFfprobe >= 0) {
        if (verifyFrameSequenceVideoInvalidFfprobe + 2
            >= arguments.size()) {
            return 2;
        }
        return runFrameSequenceVideoVerification(
            application,
            arguments.at(verifyFrameSequenceVideoInvalidFfprobe + 1),
            arguments.at(verifyFrameSequenceVideoInvalidFfprobe + 2),
            SequenceVideoVerificationMode::Normal,
            QString(),
            QString(),
            QString(),
            QDir(QCoreApplication::applicationDirPath()).filePath(
                QStringLiteral("tools/ffmpeg/bin/missing-ffprobe.exe")));
    }

    const int verifyVideoTranscode = arguments.indexOf(
        QStringLiteral("--verify-video-transcode"));
    if (verifyVideoTranscode >= 0) {
        VideoTranscodeRequest request;
        if (!readTranscodeRequest(arguments,
                                  verifyVideoTranscode + 1,
                                  &request)) {
            QTextStream errorOutput(stderr);
            errorOutput << "Usage: --verify-video-transcode "
                           "<input> <output> <width> <height> <fps>\n";
            errorOutput.flush();
            return 2;
        }
        return runVideoTranscodeVerification(
            application,
            request,
            TranscodeVerificationMode::Normal);
    }

    const int verifyVideoTranscodeCancel = arguments.indexOf(
        QStringLiteral("--verify-video-transcode-cancel"));
    if (verifyVideoTranscodeCancel >= 0) {
        VideoTranscodeRequest request;
        if (!readTranscodeRequest(arguments,
                                  verifyVideoTranscodeCancel + 1,
                                  &request)) {
            return 2;
        }
        return runVideoTranscodeVerification(
            application,
            request,
            TranscodeVerificationMode::Cancel);
    }

    const int verifyVideoTranscodeSupersede = arguments.indexOf(
        QStringLiteral("--verify-video-transcode-supersede"));
    if (verifyVideoTranscodeSupersede >= 0) {
        if (verifyVideoTranscodeSupersede + 4 >= arguments.size()) {
            QTextStream errorOutput(stderr);
            errorOutput << "Usage: --verify-video-transcode-supersede "
                           "<first input> <first output> "
                           "<replacement input> <replacement output>\n";
            errorOutput.flush();
            return 2;
        }
        VideoTranscodeRequest firstRequest;
        firstRequest.inputFilePath = arguments.at(
            verifyVideoTranscodeSupersede + 1);
        firstRequest.outputFilePath = arguments.at(
            verifyVideoTranscodeSupersede + 2);
        VideoTranscodeRequest replacementRequest;
        replacementRequest.inputFilePath = arguments.at(
            verifyVideoTranscodeSupersede + 3);
        replacementRequest.outputFilePath = arguments.at(
            verifyVideoTranscodeSupersede + 4);
        return runVideoTranscodeVerification(
            application,
            firstRequest,
            TranscodeVerificationMode::Supersede,
            replacementRequest);
    }

    const int verifyVideoTranscodeInvalidFfmpeg = arguments.indexOf(
        QStringLiteral("--verify-video-transcode-invalid-ffmpeg"));
    if (verifyVideoTranscodeInvalidFfmpeg >= 0) {
        VideoTranscodeRequest request;
        if (!readTranscodeRequest(arguments,
                                  verifyVideoTranscodeInvalidFfmpeg + 1,
                                  &request)) {
            return 2;
        }
        return runVideoTranscodeVerification(
            application,
            request,
            TranscodeVerificationMode::Normal,
            {},
            QDir(QCoreApplication::applicationDirPath()).filePath(
                QStringLiteral("tools/ffmpeg/bin/missing-ffmpeg.exe")));
    }

    const int verifyVideoTranscodeInvalidFfprobe = arguments.indexOf(
        QStringLiteral("--verify-video-transcode-invalid-ffprobe"));
    if (verifyVideoTranscodeInvalidFfprobe >= 0) {
        VideoTranscodeRequest request;
        if (!readTranscodeRequest(arguments,
                                  verifyVideoTranscodeInvalidFfprobe + 1,
                                  &request)) {
            return 2;
        }
        return runVideoTranscodeVerification(
            application,
            request,
            TranscodeVerificationMode::Normal,
            {},
            QString(),
            QDir(QCoreApplication::applicationDirPath()).filePath(
                QStringLiteral("tools/ffmpeg/bin/missing-ffprobe.exe")));
    }
#endif

    MainWindow window;
    window.show();

    return application.exec();
}
