#include <QApplication>
#include <QCoreApplication>
#include <QDir>
#include <QTextStream>
#include <QTimer>

#include <cstdio>

#include "media/MediaProbeService.h"
#include "ui/MainWindow.h"

#ifndef NDEBUG
namespace
{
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
    const QString ffprobePath = QDir(QCoreApplication::applicationDirPath())
                                    .filePath(QStringLiteral(
                                        "tools/ffmpeg/bin/ffprobe.exe"));
    MediaProbeService probeService(ffprobePath);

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
#endif

    MainWindow window;
    window.show();

    return application.exec();
}
