#include <QApplication>
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QTextStream>
#include <QTimer>
#include <QUuid>

#include <cstdio>
#include <functional>
#include <limits>

#include "media/MediaProbeService.h"
#include "ui/MainWindow.h"

#ifndef NDEBUG
#include "export/FrameExportService.h"
#include "frame/FrameIndexService.h"
#include "player/VideoPlayerController.h"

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
                     &application, [&](QMediaPlayer::MediaStatus status) {
        if (status == QMediaPlayer::LoadedMedia
            || status == QMediaPlayer::BufferingMedia
            || status == QMediaPlayer::BufferedMedia) {
            state.isMediaReady = true;
            startWhenReady();
        } else if (status == QMediaPlayer::InvalidMedia) {
            finishWithError(1, QStringLiteral("QMediaPlayer rejected the media."));
        }
    });
    QObject::connect(&playerController,
                     &VideoPlayerController::errorOccurred,
                     &application,
                     [&](QMediaPlayer::Error, const QString &message) {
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
}
#endif

int main(int argc, char *argv[])
{
    QApplication application(argc, argv);

#ifndef NDEBUG
    const QStringList arguments = application.arguments();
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
#endif

    MainWindow window;
    window.show();

    return application.exec();
}
