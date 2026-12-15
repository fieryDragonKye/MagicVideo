#include "player/VideoPlayerController.h"

#include <QApplication>
#include <QFileInfo>
#include <QSignalSpy>
#include <QTest>
#include <QVBoxLayout>
#include <QWidget>

#ifdef VIDEOMAGIC_USE_LIBMPV
#include "frame/FrameIndexService.h"
#include "player/MpvPlaybackBackend.h"
#include <mpv/client.h>
#include <QBuffer>
#include <QCryptographicHash>
#include <QDataStream>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QProcess>
#include <QSet>
#include <QTemporaryDir>
#include <QtEndian>
#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#endif

class PlaybackBackendSmoke final : public QObject
{
    Q_OBJECT

private slots:
    void basicPlayback();
#ifdef VIDEOMAGIC_USE_LIBMPV
    void nativeFrameStep_data();
    void nativeFrameStep();
    void microsecondTargets();
    void staleEvents();
#ifdef VIDEOMAGIC_LIBMPV_INDEXED
    void indexedScreenshot();
    void indexedPausedFrame();
    void indexedPauseNotificationRace();
    void indexedBuildProgressTimeout();
    void indexedProgressiveAccess_data();
    void indexedProgressiveAccess();
    void indexedSegmentFeasibility_data();
    void indexedSegmentFeasibility();
    void sourceIndexDiskCache_data();
    void sourceIndexDiskCache();
    void sourceIndexCacheSafety_data();
    void sourceIndexCacheSafety();
    void frameIndexDiskCache_data();
    void frameIndexDiskCache();
    void timeIndexOrdinalReuse();
#endif
    void pausedSeekPixels_data();
    void pausedSeekPixels();
#endif
};

void PlaybackBackendSmoke::basicPlayback()
{
    const QString mediaDirectory = QStringLiteral(VIDEOMAGIC_TEST_MEDIA_DIR);
    const QString cfr = mediaDirectory + QStringLiteral("/cfr_25fps_aac.mp4");
    const QString vfr = mediaDirectory + QStringLiteral("/vfr_15_30fps.mp4");
    QVERIFY(QFileInfo::exists(cfr));
    QVERIFY(QFileInfo::exists(vfr));

    QWidget window;
    VideoPlayerController controller;
    QSignalSpy errors(&controller, &VideoPlayerController::errorOccurred);
    QSignalSpy states(&controller, &VideoPlayerController::playbackStateChanged);
    PlaybackTypes::PlaybackState state = PlaybackTypes::StoppedState;
    PlaybackTypes::MediaStatus status = PlaybackTypes::NoMedia;
    qint64 position = 0;
    qint64 duration = 0;
    connect(&controller, &VideoPlayerController::playbackStateChanged,
            this, [&state](PlaybackTypes::PlaybackState value) { state = value; });
    connect(&controller, &VideoPlayerController::mediaStatusChanged,
            this, [&status](PlaybackTypes::MediaStatus value) { status = value; });
    connect(&controller, &VideoPlayerController::positionChanged,
            this, [&position](qint64 value) { position = value; });
    connect(&controller, &VideoPlayerController::durationChanged,
            this, [&duration](qint64 value) { duration = value; });

    auto *layout = new QVBoxLayout(&window);
    layout->addWidget(controller.createVideoOutput(&window));
    window.resize(640, 400);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
#ifdef VIDEOMAGIC_USE_LIBMPV
    QVERIFY(!controller.supportsPreciseFrameAccess());
    QVERIFY(controller.supportsNativeFrameStep());
#else
    QVERIFY(controller.supportsPreciseFrameAccess());
    QVERIFY(!controller.supportsNativeFrameStep());
    QVERIFY(!controller.stepFrame(1));
#endif

    controller.setVolume(35);
    controller.setMuted(true);
    controller.loadVideo(cfr);
    QTRY_VERIFY_WITH_TIMEOUT(duration >= 9900 && duration <= 10100, 15000);
    QCOMPARE(controller.videoPath(), cfr);
    controller.play();
    QTRY_COMPARE_WITH_TIMEOUT(state, PlaybackTypes::PlayingState, 5000);
    QTRY_VERIFY_WITH_TIMEOUT(position >= 300, 5000);
    controller.pause();
    QTRY_COMPARE_WITH_TIMEOUT(state, PlaybackTypes::PausedState, 5000);
    controller.setPosition(2000);
    QTRY_VERIFY_WITH_TIMEOUT(position >= 1900 && position <= 2100, 5000);

    controller.stop();
    QTRY_COMPARE_WITH_TIMEOUT(state, PlaybackTypes::StoppedState, 5000);
    QTRY_COMPARE_WITH_TIMEOUT(position, qint64(0), 5000);
    controller.setMuted(false);
    controller.setVolume(70);
    controller.play();
    QTRY_COMPARE_WITH_TIMEOUT(state, PlaybackTypes::PlayingState, 5000);
    QTRY_VERIFY_WITH_TIMEOUT(position >= 300 && position < 1800, 5000);

    controller.loadVideo(cfr);
    controller.loadVideo(vfr);
    controller.loadVideo(cfr);
    QTRY_VERIFY_WITH_TIMEOUT(duration >= 9900 && duration <= 10100, 15000);
    QCOMPARE(controller.videoPath(), cfr);
    controller.play();
    QTRY_COMPARE_WITH_TIMEOUT(state, PlaybackTypes::PlayingState, 5000);
    QTRY_VERIFY_WITH_TIMEOUT(position >= 300, 5000);
    controller.pause();
    QTRY_COMPARE_WITH_TIMEOUT(state, PlaybackTypes::PausedState, 5000);
    controller.setPosition(9300);
    QTRY_VERIFY_WITH_TIMEOUT(position >= 9200, 5000);
    controller.play();
    QTRY_COMPARE_WITH_TIMEOUT(status, PlaybackTypes::EndOfMedia, 5000);
    controller.play();
    QTRY_VERIFY_WITH_TIMEOUT(position >= 100 && position < 1500, 5000);
    QTRY_COMPARE_WITH_TIMEOUT(state, PlaybackTypes::PlayingState, 5000);
    QVERIFY2(errors.isEmpty(), errors.isEmpty() ? "" : qPrintable(errors.first().at(1).toString()));
    QVERIFY(!states.isEmpty());
    controller.shutdown();
}

#ifdef VIDEOMAGIC_USE_LIBMPV
#ifdef VIDEOMAGIC_LIBMPV_INDEXED
void PlaybackBackendSmoke::frameIndexDiskCache_data()
{
    QTest::addColumn<QString>("mediaName");
    QTest::newRow("cfr") << QStringLiteral("cfr_25fps_aac.mp4");
    QTest::newRow("vfr") << QStringLiteral("vfr_15_30fps.mp4");
}

void PlaybackBackendSmoke::timeIndexOrdinalReuse()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString source = directory.filePath(QStringLiteral("two-tracks.mp4"));
    const QString input = QStringLiteral(VIDEOMAGIC_TEST_MEDIA_DIR)
        + QStringLiteral("/cfr_25fps_aac.mp4");
    QProcess encoder;
    encoder.start(QStringLiteral(VIDEOMAGIC_TEST_FFMPEG), {QStringLiteral("-v"), QStringLiteral("error"),
        QStringLiteral("-i"), input, QStringLiteral("-filter_complex"),
        QStringLiteral("[0:v:0]split[full][trim];[trim]select=not(eq(n\\,50))[gap]"),
        QStringLiteral("-map"), QStringLiteral("[full]"), QStringLiteral("-map"), QStringLiteral("[gap]"),
        QStringLiteral("-an"), QStringLiteral("-c:v"), QStringLiteral("libx264"),
        QStringLiteral("-preset"), QStringLiteral("ultrafast"), QStringLiteral("-bf"), QStringLiteral("2"),
        QStringLiteral("-g"), QStringLiteral("25"), QStringLiteral("-sc_threshold"), QStringLiteral("0"),
        QStringLiteral("-enc_time_base"), QStringLiteral("demux"),
        QStringLiteral("-fps_mode"), QStringLiteral("passthrough"), source});
    QVERIFY(encoder.waitForFinished(20000));
    QCOMPARE(encoder.exitStatus(), QProcess::NormalExit);
    QVERIFY2(encoder.exitCode() == 0, encoder.readAllStandardError().constData());

    const QString probe = QStringLiteral(VIDEOMAGIC_TEST_FFPROBE);
    FrameIndexService indexer(probe);
    indexer.m_cacheDirectory = directory.filePath(QStringLiteral("cache"));
    QSignalSpy builds(indexer.findChild<QProcess *>(), &QProcess::started);
    QSignalSpy indexed(&indexer, &FrameIndexService::indexSucceeded);
    indexer.buildIndex(source);
    QTRY_COMPARE_WITH_TIMEOUT(indexed.size(), 1, 15000);
    QCOMPARE(builds.size(), 1);

    FrameIndexService reopened(probe);
    reopened.m_cacheDirectory = indexer.m_cacheDirectory;
    QSignalSpy rescans(reopened.findChild<QProcess *>(), &QProcess::started);
    QSignalSpy loaded(&reopened, &FrameIndexService::indexSucceeded);
    reopened.buildIndex(source);
    QTRY_COMPARE_WITH_TIMEOUT(loaded.size(), 1, 5000);
    QVERIFY(rescans.isEmpty());
    const auto cached = qvariant_cast<FrameIndex>(loaded.first().first());
    const auto original = qvariant_cast<FrameIndex>(indexed.first().first());
    QCOMPARE(cached.frameTimesUs, original.frameTimesUs);
    QCOMPARE(cached.sourceFirstFrameTimeUs, original.sourceFirstFrameTimeUs);
    QCOMPARE(cached.frameTimesUs.size(), qsizetype(250));
    QCOMPARE(cached.frameTimesUs.first(), qint64(0));

    constexpr qsizetype target = 175;
    const qint64 targetTime = cached.frameTimesUs.at(target);
    for (const char *track : {"1", "2"}) {
        const qint64 stream = track[0] - '1';
        QWidget window;
        VideoPlayerController controller;
        auto *layout = new QVBoxLayout(&window);
        layout->addWidget(controller.createVideoOutput(&window));
        window.resize(640, 400);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto *backend = controller.findChild<MpvPlaybackBackend *>();
        QVERIFY(backend && backend->m_handle);
        QSignalSpy errors(&controller, &VideoPlayerController::errorOccurred);
        QCOMPARE(mpv_set_property_string(backend->m_handle, "vid", track), 0);
        controller.setMuted(true);
        controller.loadVideo(source);
        QTRY_VERIFY_WITH_TIMEOUT(backend->isCurrentMedia(), 15000);
        const auto pausedFrame = [backend] { return backend->indexedProperty("videomagic-paused-frame"); };
        QJsonObject first;
        QTRY_VERIFY_WITH_TIMEOUT(!(first = pausedFrame()).isEmpty(), 5000);
        QCOMPARE(first.value(QStringLiteral("source-stream-index")).toInteger(-1), stream);
        const qint64 file = first.value(QStringLiteral("file-id")).toInteger(-1);
        QVERIFY(file >= 0 && first.value(QStringLiteral("media-pts")).isDouble());
        const qint64 origin = qRound64(first.value(QStringLiteral("media-pts")).toDouble() * 1000000);
        QCOMPARE(origin, cached.sourceFirstFrameTimeUs);

        QJsonObject observed;
        const auto observeAt = [&](qint64 timeUs) {
            observed = pausedFrame();
            return observed.value(QStringLiteral("file-id")).toInteger(-1) == file
                && observed.value(QStringLiteral("source-stream-index")).toInteger(-1) == stream
                && observed.value(QStringLiteral("packet-pos")).toInteger(-1) >= 0
                && observed.value(QStringLiteral("media-pts")).isDouble()
                && qRound64(observed.value(QStringLiteral("media-pts")).toDouble() * 1000000) == timeUs + origin;
        };
        backend->setPositionUs(targetTime + origin);
        for (qsizetype ordinal = target; ordinal <= target + 2; ++ordinal) {
            if (ordinal != target) QVERIFY(controller.stepFrame(1));
            QTRY_VERIFY_WITH_TIMEOUT(observeAt(cached.frameTimesUs.at(ordinal)), 5000);
        }
        const qint64 observedTime = cached.frameTimesUs.at(target + 2);
        const qint64 timeOrdinal = findInternalFrameAtTime(cached, observedTime);
        QCOMPARE(timeOrdinal, qint64(target + 2));
        QCOMPARE(backend->indexedProperty("videomagic-source-index")
            .value(QStringLiteral("frames")).toInteger(), qint64(0));
        QVERIFY(controller.confirmedSourceFrame().isEmpty());
        const auto localFrame = observed;

        QVERIFY(controller.locatePausedSourceFrame());
        QTRY_VERIFY_WITH_TIMEOUT(backend->sourceFrameMatches(backend->confirmedSourceFrame()), 15000);
        const auto confirmed = backend->confirmedSourceFrame();
        const qint64 sourceOrdinal = confirmed.value(QStringLiteral("source-ordinal")).toInteger(-1);
        QCOMPARE(sourceOrdinal, timeOrdinal - stream);
        QCOMPARE(pausedFrame(), localFrame);
        qInfo() << "TIME_INDEX_ORDINAL_REUSE stream=" << stream << "time_ordinal=" << timeOrdinal
            << "source_ordinal=" << sourceOrdinal << "same_local_timestamps=" << true
            << "extra_probe_starts=" << rescans.size();
        QVERIFY(errors.isEmpty());
        controller.shutdown();
    }
}

void PlaybackBackendSmoke::frameIndexDiskCache()
{
    QFETCH(QString, mediaName);
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    FrameIndexService service(QStringLiteral(VIDEOMAGIC_TEST_FFPROBE));
    service.m_cacheDirectory = directory.filePath(QStringLiteral("cache"));
    auto *process = service.findChild<QProcess *>();
    QVERIFY(process);
    QSignalSpy starts(process, &QProcess::started);
    QSignalSpy succeeded(&service, &FrameIndexService::indexSucceeded);
    QSignalSpy failed(&service, &FrameIndexService::indexFailed);
    const QString source = directory.filePath(QStringLiteral("source.mp4"));
    QVERIFY(QFile::copy(QStringLiteral(VIDEOMAGIC_TEST_MEDIA_DIR)
        + QLatin1Char('/') + mediaName, source));
    QFile media(source);
    QVERIFY(media.open(QIODevice::Append));
    const QByteArray freeBox = QByteArray::fromHex("00000010667265650000000000000000");
    QCOMPARE(media.write(freeBox), qint64(freeBox.size()));
    media.close();
    service.buildIndex(source);
    QTRY_COMPARE_WITH_TIMEOUT(succeeded.size(), 1, 15000);
    QCOMPARE(starts.size(), 1);
    const FrameIndex original = qvariant_cast<FrameIndex>(succeeded.first().first());
    starts.clear();
    succeeded.clear();
    service.buildIndex(source);
    QTRY_COMPARE_WITH_TIMEOUT(succeeded.size(), 1, 15000);
    QVERIFY(starts.isEmpty());
    QCOMPARE(qvariant_cast<FrameIndex>(succeeded.first().first()).frameTimesUs, original.frameTimesUs);
    {
        FrameIndexService reopened(QStringLiteral(VIDEOMAGIC_TEST_FFPROBE));
        reopened.m_cacheDirectory = service.m_cacheDirectory;
        QSignalSpy reopenStarts(reopened.findChild<QProcess *>(), &QProcess::started);
        QSignalSpy reopenSuccess(&reopened, &FrameIndexService::indexSucceeded);
        reopened.buildIndex(source);
        QTRY_COMPARE_WITH_TIMEOUT(reopenSuccess.size(), 1, 5000);
        QVERIFY(reopenStarts.isEmpty());
        QCOMPARE(qvariant_cast<FrameIndex>(reopenSuccess.first().first()).sourceFirstFrameTimeUs,
            original.sourceFirstFrameTimeUs);
    }
    starts.clear();
    succeeded.clear();
    QSignalSpy canceled(&service, &FrameIndexService::indexCanceled);
    service.buildIndex(source);
    QVERIFY(service.isRunning());
    service.cancel();
    QCOMPARE(canceled.size(), 1);
    QCoreApplication::processEvents();
    QVERIFY(!service.isRunning());
    QVERIFY(succeeded.isEmpty() && starts.isEmpty());

    const QString replacement = directory.filePath(QStringLiteral("replacement.mp4"));
    QVERIFY(QFile::copy(QStringLiteral(VIDEOMAGIC_TEST_MEDIA_DIR)
        + QStringLiteral("/vfr_15_30fps.mp4"), replacement));
    service.buildIndex(source);
    service.buildIndex(replacement);
    QTRY_COMPARE_WITH_TIMEOUT(succeeded.size(), 1, 15000);
    QCOMPARE(qvariant_cast<FrameIndex>(succeeded.first().first()).filePath, replacement);
    succeeded.clear();
    starts.clear();
    service.buildIndex(source);
    service.buildIndex(replacement);
    QTRY_COMPARE_WITH_TIMEOUT(succeeded.size(), 1, 5000);
    QCOMPARE(qvariant_cast<FrameIndex>(succeeded.first().first()).filePath, replacement);
    QVERIFY(starts.isEmpty());

    QFile cache(service.cacheFilePath(source));
    const auto fallback = [&]() {
        starts.clear();
        succeeded.clear();
        service.buildIndex(source);
        QTRY_COMPARE_WITH_TIMEOUT(succeeded.size(), 1, 15000);
        QCOMPARE(starts.size(), 1);
        QCOMPARE(qvariant_cast<FrameIndex>(succeeded.first().first()).frameTimesUs, original.frameTimesUs);
    };
    QVERIFY(cache.open(QIODevice::ReadOnly));
    const QByteArray validCache = cache.readAll();
    cache.close();
    for (const QByteArray &damaged : {validCache.first(12), QByteArray(validCache.size(), '\0')}) {
        QVERIFY(cache.open(QIODevice::WriteOnly | QIODevice::Truncate));
        QCOMPARE(cache.write(damaged), qint64(damaged.size()));
        cache.close();
        fallback();
    }
    QByteArray invalidTimes = validCache.first(validCache.size() - 32);
    QBuffer buffer(&invalidTimes);
    QVERIFY(buffer.open(QIODevice::ReadWrite));
    QVERIFY(buffer.seek(68));
    QDataStream output(&buffer);
    output.setVersion(QDataStream::Qt_6_0);
    output << qint64(99);
    buffer.close();
    invalidTimes.append(QCryptographicHash::hash(invalidTimes, QCryptographicHash::Sha256));
    QVERIFY(cache.open(QIODevice::WriteOnly | QIODevice::Truncate));
    QCOMPARE(cache.write(invalidTimes), qint64(invalidTimes.size()));
    cache.close();
    fallback();

    const QByteArray before = service.cacheFingerprint(source);
    const QDateTime modified = QFileInfo(source).lastModified();
    const qint64 size = QFileInfo(source).size();
    QVERIFY(media.open(QIODevice::ReadWrite));
    QVERIFY(media.seek(size - 1));
    QCOMPARE(media.write("x", 1), qint64(1));
    QVERIFY(media.flush());
    QVERIFY(media.setFileTime(modified, QFileDevice::FileModificationTime));
    media.close();
    QCOMPARE(QFileInfo(source).size(), size);
    QCOMPARE(QFileInfo(source).lastModified(), modified);
    QVERIFY(service.cacheFingerprint(source) != before);
    fallback();

    const QString probe = directory.filePath(QStringLiteral("other-probe.exe"));
    QFile otherProbe(probe);
    QVERIFY(otherProbe.open(QIODevice::WriteOnly));
    QCOMPARE(otherProbe.write("different probe", 15), qint64(15));
    otherProbe.close();
    FrameIndexService other(probe);
    other.m_cacheDirectory = service.m_cacheDirectory;
    FrameIndex cached;
    QVERIFY(!other.readCachedIndex(source, other.cacheFingerprint(source), &cached));
    service.m_cacheDirectory = source;
    fallback();
    QVERIFY(failed.isEmpty());
}

void PlaybackBackendSmoke::indexedProgressiveAccess_data()
{
    QTest::addColumn<QString>("mediaName");
    QTest::addColumn<qint64>("totalFrames");
    QTest::newRow("cfr") << QStringLiteral("cfr_25fps_aac.mp4") << qint64(250);
    QTest::newRow("vfr") << QStringLiteral("vfr_15_30fps.mp4") << qint64(180);
}

void PlaybackBackendSmoke::indexedProgressiveAccess()
{
    QFETCH(QString, mediaName);
    QFETCH(qint64, totalFrames);
    QWidget window;
    VideoPlayerController controller;
    auto *layout = new QVBoxLayout(&window);
    layout->addWidget(controller.createVideoOutput(&window));
    window.resize(640, 400);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto *backend = controller.findChild<MpvPlaybackBackend *>();
    QVERIFY(backend && backend->m_handle);
    QSignalSpy errors(&controller, &VideoPlayerController::errorOccurred);
    controller.setMuted(true);
    controller.loadVideo(QStringLiteral(VIDEOMAGIC_TEST_MEDIA_DIR)
        + QLatin1Char('/') + mediaName);
    QTRY_VERIFY_WITH_TIMEOUT(backend->isCurrentMedia(), 15000);
    QVERIFY(controller.locateIndexedSourceFrame(12));
    QTRY_VERIFY_WITH_TIMEOUT(backend->sourceFrameMatches(backend->confirmedSourceFrame()), 15000);
    QCOMPARE(backend->confirmedSourceFrame().value(QStringLiteral("source-ordinal")).toInteger(-1), qint64(12));
    QJsonObject index = backend->indexedProperty("videomagic-source-index");
    QVERIFY(!index.value(QStringLiteral("complete")).toBool());
    const qint64 initialFrames = index.value(QStringLiteral("frames")).toInteger();
    QVERIFY(initialFrames > 12 && initialFrames < totalFrames);
    QVERIFY(!index.value(QStringLiteral("building")).toBool());
    for (const qint64 ordinal : {qint64(13), initialFrames - 1, qint64(120), qint64(12)}) {
        QVERIFY(controller.locateIndexedSourceFrame(ordinal));
        QTRY_VERIFY_WITH_TIMEOUT(backend->sourceFrameMatches(backend->confirmedSourceFrame()), 15000);
        QCOMPARE(backend->confirmedSourceFrame().value(QStringLiteral("source-ordinal")).toInteger(-1), ordinal);
        index = backend->indexedProperty("videomagic-source-index");
        QVERIFY(!index.value(QStringLiteral("complete")).toBool());
        const qint64 frames = index.value(QStringLiteral("frames")).toInteger();
        QVERIFY(frames >= initialFrames && frames < totalFrames);
        if (ordinal == 13) QCOMPARE(frames, initialFrames);
        if (ordinal == 120) QVERIFY(frames > initialFrames);
    }
    QSignalSpy confirmations(&controller, &VideoPlayerController::sourceFrameIdentityChanged);
    QVERIFY(controller.locateIndexedSourceFrame(totalFrames - 1));
    backend->pollIndexedSourceFrame();
    QCOMPARE(backend->m_indexedPhase, 2);
    QVERIFY(controller.locateIndexedSourceFrame(13));
    QTRY_VERIFY_WITH_TIMEOUT(backend->sourceFrameMatches(backend->confirmedSourceFrame()), 15000);
    QCOMPARE(backend->confirmedSourceFrame().value(QStringLiteral("source-ordinal")).toInteger(-1), qint64(13));
    for (const QList<QVariant> &notification : confirmations) {
        const QJsonObject identity = notification.first().toJsonObject();
        if (identity.value(QStringLiteral("valid")).toBool()) {
            QCOMPARE(identity.value(QStringLiteral("source-ordinal")).toInteger(-1), qint64(13));
        }
    }
    QVERIFY(controller.locateIndexedSourceFrame(totalFrames - 1));
    backend->pollIndexedSourceFrame();
    controller.play();
    QTRY_VERIFY_WITH_TIMEOUT(!backend->m_isPaused, 5000);
    QVERIFY(controller.confirmedSourceFrame().isEmpty());
    controller.pause();
    QTRY_VERIFY_WITH_TIMEOUT(backend->m_isPaused, 5000);
    QVERIFY(controller.locateIndexedSourceFrame(totalFrames - 1));
    QTRY_VERIFY_WITH_TIMEOUT(backend->sourceFrameMatches(backend->confirmedSourceFrame()), 15000);
    QCOMPARE(backend->confirmedSourceFrame().value(QStringLiteral("source-ordinal")).toInteger(-1), totalFrames - 1);
    index = backend->indexedProperty("videomagic-source-index");
    QVERIFY(index.value(QStringLiteral("complete")).toBool());
    QCOMPARE(index.value(QStringLiteral("frames")).toInteger(), totalFrames);
    QSignalSpy failures(&controller, &VideoPlayerController::sourceFrameLocationFailed);
    QVERIFY(controller.locateIndexedSourceFrame(totalFrames));
    QTRY_COMPARE_WITH_TIMEOUT(failures.size(), 1, 5000);
    QVERIFY(controller.confirmedSourceFrame().isEmpty());
    QVERIFY(errors.isEmpty());
    controller.shutdown();
}

void PlaybackBackendSmoke::indexedSegmentFeasibility_data()
{
    QTest::addColumn<QString>("mediaName");
    QTest::addColumn<bool>("transportStream");
    QTest::addColumn<bool>("editList");
    QTest::newRow("closed-gop-cfr") << QStringLiteral("cfr_25fps_aac.mp4") << false << false;
    QTest::newRow("closed-gop-vfr") << QStringLiteral("vfr_15_30fps.mp4") << false << false;
    QTest::newRow("nonzero-start-ts") << QStringLiteral("missing_nb_frames.ts") << true << false;
    if (qEnvironmentVariableIsSet("VIDEOMAGIC_TEST_SEGMENT_MEASURE")) {
        QTest::newRow("edit-list-cfr") << QStringLiteral("cfr_25fps_aac.mp4") << false << true;
    }
}

void PlaybackBackendSmoke::indexedSegmentFeasibility()
{
    QFETCH(QString, mediaName);
    QFETCH(bool, transportStream);
    QFETCH(bool, editList);
    const bool measure = qEnvironmentVariableIsSet("VIDEOMAGIC_TEST_SEGMENT_MEASURE");
    QTemporaryDir fixtures;
    QVERIFY(fixtures.isValid());
    const QString input = QStringLiteral(VIDEOMAGIC_TEST_MEDIA_DIR) + QLatin1Char('/') + mediaName;
    const QString encoded = fixtures.filePath(QStringLiteral("closed-gop.mp4"));
    const QString source = transportStream ? input : editList ? fixtures.filePath(QStringLiteral("edit-list.mp4")) : encoded;
    QProcess tool;
    if (!transportStream) {
        tool.start(QStringLiteral(VIDEOMAGIC_TEST_FFMPEG), {QStringLiteral("-v"), QStringLiteral("error"),
            QStringLiteral("-i"), input, QStringLiteral("-map"), QStringLiteral("0:v:0"),
            QStringLiteral("-an"), QStringLiteral("-c:v"), QStringLiteral("libx264"),
            QStringLiteral("-preset"), QStringLiteral("ultrafast"), QStringLiteral("-bf"), QStringLiteral("2"),
            QStringLiteral("-x264-params"), QStringLiteral("keyint=25:min-keyint=25:scenecut=0:open-gop=0"),
            QStringLiteral("-enc_time_base"), QStringLiteral("demux"),
            QStringLiteral("-fps_mode"), QStringLiteral("passthrough"), encoded});
        QVERIFY(tool.waitForFinished(20000));
        QCOMPARE(tool.exitStatus(), QProcess::NormalExit);
        QVERIFY2(tool.exitCode() == 0, tool.readAllStandardError().constData());
    }
    if (editList) {
        tool.start(QStringLiteral(VIDEOMAGIC_TEST_FFMPEG), {QStringLiteral("-v"), QStringLiteral("error"),
            QStringLiteral("-ss"), QStringLiteral("0.97"), QStringLiteral("-i"), encoded,
            QStringLiteral("-map"), QStringLiteral("0:v:0"), QStringLiteral("-c:v"), QStringLiteral("copy"),
            QStringLiteral("-avoid_negative_ts"), QStringLiteral("disabled"),
            QStringLiteral("-use_editlist"), QStringLiteral("1"), source});
        QVERIFY(tool.waitForFinished(20000));
        QCOMPARE(tool.exitStatus(), QProcess::NormalExit);
        QVERIFY2(tool.exitCode() == 0, tool.readAllStandardError().constData());
    }
    tool.start(QStringLiteral(VIDEOMAGIC_TEST_FFPROBE), {QStringLiteral("-v"), QStringLiteral("error"),
        QStringLiteral("-select_streams"), QStringLiteral("v:0"), QStringLiteral("-show_frames"),
        QStringLiteral("-show_entries"), QStringLiteral("frame=stream_index,key_frame,best_effort_timestamp_time,pkt_pos"),
        QStringLiteral("-of"), QStringLiteral("json"), source});
    QVERIFY(tool.waitForFinished(20000));
    QCOMPARE(tool.exitStatus(), QProcess::NormalExit);
    QVERIFY2(tool.exitCode() == 0, tool.readAllStandardError().constData());
    const QJsonArray frames = QJsonDocument::fromJson(tool.readAllStandardOutput()).object()
        .value(QStringLiteral("frames")).toArray();
    QVERIFY(frames.size() >= 150);
    struct ProbeFrame { qint64 packet; qint64 stream; double pts; };
    QList<ProbeFrame> candidates;
    QSet<qint64> packets;
    qsizetype anchor = -1;
    bool packetOrderDiffers = false;
    double shortestInterval = std::numeric_limits<double>::infinity();
    double longestInterval = 0;
    for (qsizetype ordinal = 0; ordinal < frames.size(); ++ordinal) {
        const QJsonObject frame = frames.at(ordinal).toObject();
        bool packetOk = false;
        bool ptsOk = false;
        const qint64 packet = frame.value(QStringLiteral("pkt_pos")).toString().toLongLong(&packetOk);
        const qint64 stream = frame.value(QStringLiteral("stream_index")).toInteger(-1);
        const double pts = frame.value(QStringLiteral("best_effort_timestamp_time")).toString().toDouble(&ptsOk);
        QVERIFY(packetOk && packet >= 0 && !packets.contains(packet) && stream >= 0 && ptsOk && std::isfinite(pts));
        if (!candidates.isEmpty()) {
            QVERIFY(stream == candidates.first().stream && pts > candidates.last().pts);
            packetOrderDiffers |= packet < candidates.last().packet;
            shortestInterval = std::min(shortestInterval, pts - candidates.last().pts);
            longestInterval = std::max(longestInterval, pts - candidates.last().pts);
        }
        packets.insert(packet);
        candidates.append({packet, stream, pts});
        if (ordinal >= frames.size() / 2 && ordinal + 5 < frames.size()
            && frame.value(QStringLiteral("key_frame")).toInt() == 1) anchor = ordinal;
    }
    QVERIFY(anchor > 0);
    if (measure && !transportStream) QVERIFY(packetOrderDiffers);
    if (mediaName.startsWith(QStringLiteral("vfr"))) QVERIFY(longestInterval - shortestInterval > 0.01);
    if (transportStream) QVERIFY(candidates.first().pts > 1.0);
    qsizetype uneditedAnchor = -1;
    if (editList) {
        tool.start(QStringLiteral(VIDEOMAGIC_TEST_FFPROBE), {QStringLiteral("-v"), QStringLiteral("error"),
            QStringLiteral("-ignore_editlist"), QStringLiteral("1"), QStringLiteral("-select_streams"), QStringLiteral("v:0"),
            QStringLiteral("-show_frames"), QStringLiteral("-show_entries"), QStringLiteral("frame=pkt_pos"),
            QStringLiteral("-of"), QStringLiteral("json"), source});
        QVERIFY(tool.waitForFinished(20000));
        QCOMPARE(tool.exitStatus(), QProcess::NormalExit);
        QVERIFY2(tool.exitCode() == 0, tool.readAllStandardError().constData());
        const QJsonArray unedited = QJsonDocument::fromJson(tool.readAllStandardOutput()).object()
            .value(QStringLiteral("frames")).toArray();
        for (qsizetype ordinal = 0; ordinal < unedited.size(); ++ordinal) {
            if (unedited.at(ordinal).toObject().value(QStringLiteral("pkt_pos")).toString()
                    == QString::number(candidates.at(anchor).packet)) {
                QVERIFY(uneditedAnchor < 0);
                uneditedAnchor = ordinal;
            }
        }
        QVERIFY(unedited.size() > frames.size() && uneditedAnchor > anchor);
    }

    QWidget window;
    VideoPlayerController controller;
    auto *layout = new QVBoxLayout(&window);
    auto *videoOutput = controller.createVideoOutput(&window);
    layout->addWidget(videoOutput);
    window.resize(640, 400);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto *backend = controller.findChild<MpvPlaybackBackend *>();
    QVERIFY(backend && backend->m_handle);
    QSignalSpy errors(&controller, &VideoPlayerController::errorOccurred);
    const auto decoderOutputs = [backend] {
        return backend->indexedProperty("videomagic-source-index")
            .value(QStringLiteral("test-decoder-outputs")).toInteger(-1);
    };
    const qint64 localStart = decoderOutputs();
    if (measure) QVERIFY2(localStart >= 0, "The isolated decoder output counter is required");
    controller.setMuted(true);
    controller.loadVideo(source);
    QTRY_VERIFY_WITH_TIMEOUT(backend->isCurrentMedia(), 15000);
    const auto pausedFrame = [backend] { return backend->indexedProperty("videomagic-paused-frame"); };
    QJsonObject first;
    QTRY_VERIFY_WITH_TIMEOUT(!(first = pausedFrame()).isEmpty(), 5000);
    QCOMPARE(first.value(QStringLiteral("packet-pos")).toInteger(-1), candidates.first().packet);
    QCOMPARE(first.value(QStringLiteral("source-stream-index")).toInteger(-1), candidates.first().stream);
    qint64 file = first.value(QStringLiteral("file-id")).toInteger(-1);
    QVERIFY(file >= 0 && first.value(QStringLiteral("media-pts")).isDouble());
    const double originOffset = first.value(QStringLiteral("media-pts")).toDouble() - candidates.first().pts;
    const auto matches = [&file](const QJsonObject &captured, const ProbeFrame &expected, double offset) {
        return captured.value(QStringLiteral("file-id")).toInteger(-1) == file
            && captured.value(QStringLiteral("source-stream-index")).toInteger(-1) == expected.stream
            && captured.value(QStringLiteral("packet-pos")).toInteger(-1) == expected.packet
            && captured.value(QStringLiteral("media-pts")).isDouble()
            && std::abs(captured.value(QStringLiteral("media-pts")).toDouble() - (expected.pts + offset)) < 0.000002;
    };
    const auto acceptsOrdinal = [backend](const QJsonObject &captured, qint64 claimedOrdinal) {
        int error = 0;
        const QJsonValue file = captured.value(QStringLiteral("file-id"));
        const QJsonValue stream = captured.value(QStringLiteral("source-stream-index"));
        const QJsonObject resolved = backend->indexedCommand({QStringLiteral("videomagic-find-indexed-frame"),
            QString::number(file.toInteger(-1)), QString::number(stream.toInteger(-1)),
            QString::number(captured.value(QStringLiteral("packet-pos")).toInteger(-1)),
            QString::number(captured.value(QStringLiteral("media-pts")).toDouble(), 'g', 17)}, &error);
        return claimedOrdinal >= 0 && error >= 0 && resolved.value(QStringLiteral("file-id")) == file
            && resolved.value(QStringLiteral("source-stream-index")) == stream
            && resolved.value(QStringLiteral("source-ordinal")).toInteger(-1) == claimedOrdinal;
    };
    const auto pixels = [backend] {
        const char *command[] = {"screenshot-raw", "video", "rgba", nullptr};
        mpv_node result{};
        QByteArray data;
        if (mpv_command_ret(backend->m_handle, command, &result) >= 0 && result.format == MPV_FORMAT_NODE_MAP) {
            const mpv_node_list *fields = result.u.list;
            for (int index = 0; index < fields->num; ++index) {
                const mpv_node &value = fields->values[index];
                if (QByteArray(fields->keys[index]) == "data" && value.format == MPV_FORMAT_BYTE_ARRAY
                    && value.u.ba && value.u.ba->size <= 16 * 1024 * 1024) {
                    data = QByteArray(static_cast<const char *>(value.u.ba->data), qsizetype(value.u.ba->size));
                    break;
                }
            }
        }
        mpv_free_node_contents(&result);
        return data;
    };
    const qsizetype target = anchor + 4;
    const double anchorTime = candidates.at(anchor).pts + originOffset;
    QVERIFY(anchorTime > 0);
    backend->setPositionUs(qRound64(anchorTime * 1000000));
    const bool anchorMatched = QTest::qWaitFor([&] { return matches(pausedFrame(), candidates.at(anchor), originOffset); }, 5000);
    const bool useLocalRange = anchorMatched && !transportStream;
    QByteArray localPixels;
    if (useLocalRange) {
        if (measure) {
            const QJsonObject observedAnchor = pausedFrame();
            QVERIFY(matches(observedAnchor, candidates.at(anchor), originOffset));
            QVERIFY(!acceptsOrdinal(observedAnchor, anchor));
            QVERIFY(!acceptsOrdinal(observedAnchor, anchor + 1));
        }
        for (qsizetype ordinal = anchor + 1; ordinal <= target; ++ordinal) {
            QVERIFY(controller.stepFrame(1));
            QTRY_VERIFY_WITH_TIMEOUT(matches(pausedFrame(), candidates.at(ordinal), originOffset), 5000);
        }
        const QJsonObject locallyReached = pausedFrame();
        ProbeFrame wrongPacket = candidates.at(target);
        ++wrongPacket.packet;
        QVERIFY(!matches(locallyReached, wrongPacket, originOffset));
        ProbeFrame wrongStream = candidates.at(target);
        ++wrongStream.stream;
        QVERIFY(!matches(locallyReached, wrongStream, originOffset));
        QVERIFY(!matches(locallyReached, candidates.at(target), originOffset + 0.01));
        localPixels = pixels();
        QVERIFY(!localPixels.isEmpty());
    } else {
        QVERIFY2(transportStream, "A closed-GOP MP4 anchor did not match the paused frame");
        qInfo() << "SEGMENT_FALLBACK media=" << mediaName << "anchor=" << anchor
            << "anchor_matched=" << anchorMatched << "expected_packet=" << candidates.at(anchor).packet
            << "expected_pts=" << anchorTime << "captured=" << pausedFrame();
    }
    QCOMPARE(backend->indexedProperty("videomagic-source-index").value(QStringLiteral("frames")).toInteger(), qint64(0));
    QVERIFY(controller.confirmedSourceFrame().isEmpty());

    const qint64 localOutputs = decoderOutputs() - localStart;
    qint64 referenceStart = 0;
    if (measure) {
        controller.shutdown();
        QVERIFY(backend->initialize(videoOutput->winId()));
        referenceStart = decoderOutputs();
        QVERIFY(referenceStart >= localStart + localOutputs);
        controller.setMuted(true);
        controller.loadVideo(source);
        QTRY_VERIFY_WITH_TIMEOUT(backend->isCurrentMedia(), 15000);
        QJsonObject referenceFirst;
        QTRY_VERIFY_WITH_TIMEOUT(!(referenceFirst = pausedFrame()).isEmpty(), 5000);
        file = referenceFirst.value(QStringLiteral("file-id")).toInteger(-1);
        QVERIFY(file >= 0 && matches(referenceFirst, candidates.first(), originOffset));
        QCOMPARE(backend->indexedProperty("videomagic-source-index").value(QStringLiteral("frames")).toInteger(), qint64(0));
    }
    QVERIFY(controller.locateIndexedSourceFrame(target));
    QTRY_VERIFY_WITH_TIMEOUT(backend->sourceFrameMatches(backend->confirmedSourceFrame()), 15000);
    const QJsonObject reference = backend->confirmedSourceFrame();
    QCOMPARE(reference.value(QStringLiteral("source-ordinal")).toInteger(-1), qint64(target));
    QVERIFY(matches(pausedFrame(), candidates.at(target), originOffset));
    const QByteArray referencePixels = pixels();
    QVERIFY(!referencePixels.isEmpty());
    if (useLocalRange) QVERIFY2(localPixels == referencePixels, "Local and continuous-index captures differ");
    const qint64 prefixFrames = backend->indexedProperty("videomagic-source-index")
        .value(QStringLiteral("frames")).toInteger();
    QVERIFY(prefixFrames >= target + 1);
    if (measure) {
        const qint64 continuousOutputs = decoderOutputs() - referenceStart;
        QVERIFY(continuousOutputs >= prefixFrames);
        if (useLocalRange) QVERIFY(localOutputs >= target - anchor + 1 && localOutputs < continuousOutputs);
        qInfo() << "SEGMENT_DECODER_WORK anchor=" << anchor << "target=" << target
            << "local_target_reached=" << useLocalRange
            << "local_outputs=" << localOutputs << "continuous_outputs=" << continuousOutputs
            << "extra_full_probe_min_outputs=" << frames.size()
            << "local_plus_extra_probe_min=" << localOutputs + frames.size()
            << "reference_plus_local_outputs=" << continuousOutputs + localOutputs;

        if (useLocalRange) {
            backend->setPositionUs(qRound64(anchorTime * 1000000));
            QTRY_VERIFY_WITH_TIMEOUT(matches(pausedFrame(), candidates.at(anchor), originOffset), 5000);
            const QJsonObject observedAnchor = pausedFrame();
            QVERIFY(acceptsOrdinal(observedAnchor, anchor));
            QVERIFY(!acceptsOrdinal(observedAnchor, anchor + 1));
            if (editList) QVERIFY(!acceptsOrdinal(observedAnchor, uneditedAnchor));
            QVERIFY(controller.confirmedSourceFrame().isEmpty());
            qInfo() << "SEGMENT_ORDINAL_GATE cold_verified=" << false << "visible_anchor=" << anchor
                << "verified_anchor=" << true << "wrong_ordinal_rejected=" << anchor + 1
                << "unedited_ordinal_rejected=" << uneditedAnchor << "reordered_packets=" << packetOrderDiffers;
        }
    }
    qInfo() << "SEGMENT_FEASIBILITY media=" << mediaName << "anchor=" << anchor << "target=" << target
        << "locally_verified_frames=" << (useLocalRange ? target - anchor + 1 : 0)
        << "continuous_prefix_frames=" << prefixFrames << "pts_offset=" << originOffset
        << "equal_pixels=" << (useLocalRange && localPixels == referencePixels);
    QVERIFY(errors.isEmpty());
    controller.shutdown();
}

void PlaybackBackendSmoke::sourceIndexDiskCache_data()
{
    indexedProgressiveAccess_data();
}

void PlaybackBackendSmoke::sourceIndexDiskCache()
{
    QFETCH(QString, mediaName);
    QFETCH(qint64, totalFrames);
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString source = directory.filePath(QStringLiteral("source.mp4"));
    QVERIFY(QFile::copy(QStringLiteral(VIDEOMAGIC_TEST_MEDIA_DIR)
        + QLatin1Char('/') + mediaName, source));
    qint64 retainedFrames = 0;
    for (const qint64 ordinal : {qint64(120), qint64(12), qint64(160), qint64(12), totalFrames - 1, qint64(12)}) {
        QWidget window;
        VideoPlayerController controller;
        auto *layout = new QVBoxLayout(&window);
        layout->addWidget(controller.createVideoOutput(&window));
        window.resize(640, 400);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto *backend = controller.findChild<MpvPlaybackBackend *>();
        QVERIFY(backend && backend->m_handle);
        backend->m_sourceCacheDirectory = directory.filePath(QStringLiteral("cache"));
        controller.setMuted(true);
        controller.loadVideo(source);
        QTRY_VERIFY_WITH_TIMEOUT(backend->isCurrentMedia(), 15000);
        QVERIFY(controller.locateIndexedSourceFrame(ordinal));
        QTRY_VERIFY_WITH_TIMEOUT(backend->sourceFrameMatches(backend->confirmedSourceFrame()), 15000);
        QCOMPARE(backend->confirmedSourceFrame().value(QStringLiteral("source-ordinal")).toInteger(-1), ordinal);
        const QJsonObject index = backend->indexedProperty("videomagic-source-index");
        const qint64 frames = index.value(QStringLiteral("frames")).toInteger();
        QVERIFY(frames > 120 && frames <= totalFrames);
        if (ordinal == 12) {
            QCOMPARE(frames, retainedFrames);
            QVERIFY(index.value(QStringLiteral("restored")).toBool());
        }
        if (ordinal == totalFrames - 1) {
            QCOMPARE(frames, totalFrames);
            QVERIFY(index.value(QStringLiteral("complete")).toBool());
        }
        retainedFrames = frames;
        controller.shutdown();
    }
}

void PlaybackBackendSmoke::sourceIndexCacheSafety_data()
{
    QTest::addColumn<QString>("scenario");
    for (const char *scenario : {"truncated", "checksum", "semantic", "decoded-mismatch",
             "changed-file", "changed-after-load", "changed-engine", "unwritable", "locked", "cleanup", "cancel", "replace", "file-id"}) {
        QTest::newRow(scenario) << QString::fromLatin1(scenario);
    }
}

void PlaybackBackendSmoke::sourceIndexCacheSafety()
{
    QFETCH(QString, scenario);
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString source = directory.filePath(QStringLiteral("source.mp4"));
    const QString replacement = directory.filePath(QStringLiteral("replacement.mp4"));
    QVERIFY(QFile::copy(QStringLiteral(VIDEOMAGIC_TEST_MEDIA_DIR)
        + QStringLiteral("/cfr_25fps_aac.mp4"), source));
    QVERIFY(QFile::copy(QStringLiteral(VIDEOMAGIC_TEST_MEDIA_DIR)
        + QStringLiteral("/vfr_15_30fps.mp4"), replacement));
    QFile media(source);
    QVERIFY(media.open(QIODevice::Append));
    const QByteArray freeBox = QByteArray::fromHex("00000010667265650000000000000000");
    QCOMPARE(media.write(freeBox), qint64(freeBox.size()));
    media.close();
    QString cachePath;
    QByteArray original;
    std::unique_ptr<QLockFile> writeLock;
    for (int session = 0; session < 2; ++session) {
        QWidget window;
        VideoPlayerController controller;
        auto *layout = new QVBoxLayout(&window);
        layout->addWidget(controller.createVideoOutput(&window));
        window.resize(640, 400);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto *backend = controller.findChild<MpvPlaybackBackend *>();
        QVERIFY(backend && backend->m_handle);
        backend->m_sourceCacheDirectory = directory.filePath(QStringLiteral("cache"));
        controller.setMuted(true);
        QSignalSpy failures(&controller, &VideoPlayerController::sourceFrameLocationFailed);
        QSignalSpy errors(&controller, &VideoPlayerController::errorOccurred);
        if (session == 1 && scenario == QStringLiteral("changed-engine")) {
            backend->m_sourceCacheEngine[0] = char(backend->m_sourceCacheEngine[0] ^ 1);
        }
        if (session == 1 && scenario == QStringLiteral("file-id")) {
            controller.loadVideo(replacement);
            QTRY_VERIFY_WITH_TIMEOUT(backend->isCurrentMedia(), 15000);
        }
        controller.loadVideo(source);
        QTRY_VERIFY_WITH_TIMEOUT(backend->isCurrentMedia(), 15000);
        if (session == 1 && scenario == QStringLiteral("changed-after-load")) {
            QVERIFY(media.open(QIODevice::ReadWrite));
            QVERIFY(media.seek(media.size() - 1));
            QCOMPARE(media.write(QByteArray(1, char(1))), qint64(1));
            media.close();
        }
        if (session == 1 && scenario == QStringLiteral("cancel")) {
            QVERIFY(controller.locateIndexedSourceFrame(12));
            controller.play();
            QTRY_VERIFY_WITH_TIMEOUT(!backend->m_isPaused, 5000);
            QVERIFY(controller.confirmedSourceFrame().isEmpty());
            controller.pause();
            QTRY_VERIFY_WITH_TIMEOUT(backend->m_isPaused, 5000);
        }
        if (session == 1 && scenario == QStringLiteral("replace")) {
            QVERIFY(controller.locateIndexedSourceFrame(12));
            controller.loadVideo(replacement);
            QTRY_VERIFY_WITH_TIMEOUT(backend->isCurrentMedia(), 15000);
        }
        QVERIFY(controller.locateIndexedSourceFrame(session == 0 ? 120 : 12));
        QTRY_VERIFY_WITH_TIMEOUT(backend->sourceFrameMatches(backend->confirmedSourceFrame()), 15000);
        const QJsonObject index = backend->indexedProperty("videomagic-source-index");
        QCOMPARE(backend->confirmedSourceFrame().value(QStringLiteral("source-ordinal")).toInteger(-1),
            session == 0 ? qint64(120) : qint64(12));
        if (session == 0) {
            cachePath = backend->sourceIndexCachePath();
            QFile cache(cachePath);
            QVERIFY(cache.open(QIODevice::ReadOnly));
            original = cache.readAll();
            QVERIFY(original.size() > 124);
        } else {
            const bool hit = scenario == QStringLiteral("cancel") || scenario == QStringLiteral("file-id");
            QCOMPARE(index.value(QStringLiteral("restored")).toBool(), hit);
            QCOMPARE(index.value(QStringLiteral("frames")).toInteger(), hit ? qint64(153) : qint64(45));
            if (scenario == QStringLiteral("file-id")) {
                QVERIFY(backend->m_entryId > 1);
                QCOMPARE(backend->confirmedSourceFrame().value(QStringLiteral("file-id")).toInteger(), backend->m_entryId);
            }
            QVERIFY(failures.isEmpty());
            QVERIFY(errors.isEmpty());
        }
        controller.shutdown();
        if (session == 1 && scenario == QStringLiteral("locked")) {
            QVERIFY(!QFileInfo::exists(cachePath));
        }
        if (session == 1 && scenario == QStringLiteral("cleanup")) {
            const QDir cacheDirectory(directory.filePath(QStringLiteral("cache")));
            const QFileInfoList entries = cacheDirectory.entryInfoList({QStringLiteral("*.vmsi")}, QDir::Files);
            QVERIFY(entries.size() <= 64);
            qint64 totalBytes = 0;
            for (const QFileInfo &entry : entries) totalBytes += entry.size();
            QVERIFY(totalBytes <= 64 * 1024 * 1024);
            QVERIFY(cacheDirectory.exists(QStringLiteral("keep.txt")));
        }
        if (session != 0) continue;
        if (scenario == QStringLiteral("changed-file")) {
            QVERIFY(media.open(QIODevice::ReadWrite));
            const QDateTime modified = media.fileTime(QFileDevice::FileModificationTime);
            QVERIFY(media.seek(media.size() - 1));
            QCOMPARE(media.write(QByteArray(1, char(1))), qint64(1));
            QVERIFY(media.setFileTime(modified, QFileDevice::FileModificationTime));
            media.close();
        } else if (scenario == QStringLiteral("unwritable")) {
            QVERIFY(QFile::remove(cachePath));
            QVERIFY(QDir().rmdir(directory.filePath(QStringLiteral("cache"))));
            QFile blocked(directory.filePath(QStringLiteral("cache")));
            QVERIFY(blocked.open(QIODevice::WriteOnly));
            blocked.close();
        } else if (scenario == QStringLiteral("locked")) {
            QVERIFY(QFile::remove(cachePath));
            writeLock = std::make_unique<QLockFile>(cachePath + QStringLiteral(".lock"));
            QVERIFY(writeLock->tryLock(0));
        } else if (scenario == QStringLiteral("cleanup")) {
            QVERIFY(QFile::remove(cachePath));
            const QDir cacheDirectory(directory.filePath(QStringLiteral("cache")));
            for (int index = 0; index < 70; ++index) {
                QFile extra(cacheDirectory.filePath(QString::number(index) + QStringLiteral(".vmsi")));
                QVERIFY(extra.open(QIODevice::WriteOnly));
                QVERIFY(extra.resize(index < 3 ? 24 * 1024 * 1024 : 100));
                QVERIFY(extra.setFileTime(QDateTime::currentDateTimeUtc().addSecs(-3600),
                    QFileDevice::FileModificationTime));
            }
            QFile marker(cacheDirectory.filePath(QStringLiteral("keep.txt")));
            QVERIFY(marker.open(QIODevice::WriteOnly));
        } else if (scenario == QStringLiteral("truncated") || scenario == QStringLiteral("checksum")
            || scenario == QStringLiteral("semantic") || scenario == QStringLiteral("decoded-mismatch")) {
            QByteArray damaged = original;
            if (scenario == QStringLiteral("truncated")) damaged.truncate(20);
            else if (scenario == QStringLiteral("checksum")) damaged[damaged.size() - 1] ^= 1;
            else {
                const qsizetype offset = 44 + 24 + 12 * 24;
                if (scenario == QStringLiteral("semantic")) {
                    qToBigEndian<quint64>(0x7ff8000000000000ULL, damaged.data() + offset);
                } else {
                    const quint64 packet = qFromBigEndian<quint64>(damaged.constData() + offset + 8);
                    qToBigEndian<quint64>(packet + 1, damaged.data() + offset + 8);
                }
                damaged.chop(32);
                damaged.append(QCryptographicHash::hash(damaged, QCryptographicHash::Sha256));
            }
            QFile cache(cachePath);
            QVERIFY(cache.open(QIODevice::WriteOnly | QIODevice::Truncate));
            QCOMPARE(cache.write(damaged), qint64(damaged.size()));
        }
    }
}

void PlaybackBackendSmoke::indexedBuildProgressTimeout()
{
    MpvPlaybackBackend backend;
    QVERIFY(!backend.indexedBuildStalled(1000, 1000));
    QVERIFY(!backend.indexedBuildStalled(16536, 119000));
    QVERIFY(!backend.indexedBuildStalled(20000, 180000));
    QVERIFY(!backend.indexedBuildStalled(30000, 250000));
    QCOMPARE(backend.m_indexedBuildFrames, qint64(30000));
    QVERIFY(!backend.indexedBuildStalled(30000, 370000));
    QVERIFY(backend.indexedBuildStalled(30000, 370001));
    QVERIFY(backend.indexedBuildStalled(29999, 370002));
    backend.clearIndexedSourceFrame();
    QCOMPARE(backend.m_indexedBuildFrames, qint64(0));
    QCOMPARE(backend.m_indexedBuildProgressMs, qint64(0));
    QVERIFY(!backend.indexedBuildStalled(0, 120000));
    QVERIFY(backend.indexedBuildStalled(0, 120001));
}

void PlaybackBackendSmoke::indexedPauseNotificationRace()
{
    QWidget window;
    VideoPlayerController controller;
    auto *layout = new QVBoxLayout(&window);
    layout->addWidget(controller.createVideoOutput(&window));
    window.resize(640, 400);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto *backend = controller.findChild<MpvPlaybackBackend *>();
    QVERIFY(backend && backend->m_handle);
    controller.setMuted(true);
    controller.loadVideo(QStringLiteral(VIDEOMAGIC_TEST_MEDIA_DIR)
        + QStringLiteral("/cfr_25fps_aac.mp4"));
    QTRY_VERIFY_WITH_TIMEOUT(backend->isCurrentMedia(), 15000);
    QVERIFY(controller.locateIndexedSourceFrame(50));
    QTRY_VERIFY_WITH_TIMEOUT(backend->sourceFrameMatches(backend->confirmedSourceFrame()), 15000);
    const QJsonObject confirmed = backend->confirmedSourceFrame();
    int actualPaused = 0;
    QVERIFY(mpv_get_property(backend->m_handle, "pause", MPV_FORMAT_FLAG, &actualPaused) >= 0);
    QCOMPARE(actualPaused, 1);
    QVERIFY(!backend->m_wantsPlaying);
    QSignalSpy states(&controller, &VideoPlayerController::playbackStateChanged);
    connect(&controller, &VideoPlayerController::playbackStateChanged, &controller,
        [&controller](PlaybackTypes::PlaybackState state) {
            if (state == PlaybackTypes::PlayingState) controller.cancelIndexedSourceFrame();
        });
    const auto observer = std::find_if(backend->m_propertyObservers.cbegin(),
        backend->m_propertyObservers.cend(), [](MpvPlaybackBackend::Property property) {
            return property == MpvPlaybackBackend::Paused;
        });
    QVERIFY(observer != backend->m_propertyObservers.cend());
    int lateUnpaused = 0;
    mpv_event_property notification{"pause", MPV_FORMAT_FLAG, &lateUnpaused};
    backend->handleProperty(observer.key(), notification);
    for (const QList<QVariant> &state : states) {
        QVERIFY(state.first().value<PlaybackTypes::PlaybackState>() != PlaybackTypes::PlayingState);
    }
    QCOMPARE(backend->confirmedSourceFrame(), confirmed);
    QVERIFY(backend->sourceFrameMatches(confirmed));
    controller.shutdown();
}

void PlaybackBackendSmoke::indexedPausedFrame()
{
    QWidget window;
    VideoPlayerController controller;
    auto *layout = new QVBoxLayout(&window);
    layout->addWidget(controller.createVideoOutput(&window));
    window.resize(640, 400);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto *backend = controller.findChild<MpvPlaybackBackend *>();
    QVERIFY(backend && backend->m_handle);
    QSignalSpy errors(&controller, &VideoPlayerController::errorOccurred);
    controller.setMuted(true);
    controller.loadVideo(QStringLiteral(VIDEOMAGIC_TEST_MEDIA_DIR)
        + QStringLiteral("/cfr_25fps_aac.mp4"));
    QTRY_VERIFY_WITH_TIMEOUT(backend->isCurrentMedia(), 15000);
    QVERIFY(controller.locatePausedSourceFrame());
    QTRY_VERIFY_WITH_TIMEOUT(backend->sourceFrameMatches(backend->confirmedSourceFrame()), 15000);
    QCOMPARE(backend->confirmedSourceFrame().value(QStringLiteral("source-ordinal")).toInteger(-1), qint64(0));

    controller.play();
    QTRY_VERIFY_WITH_TIMEOUT(!backend->m_isPaused, 5000);
    QTRY_VERIFY_WITH_TIMEOUT(backend->millisecondsFromSeconds([&]() {
        double seconds = 0;
        mpv_get_property(backend->m_handle, "time-pos", MPV_FORMAT_DOUBLE, &seconds);
        return seconds;
    }()) >= 400, 5000);
    QVERIFY(backend->indexedProperty("videomagic-paused-frame").isEmpty());
    QVERIFY(!controller.locatePausedSourceFrame());
    QVERIFY(backend->m_wantsPlaying);
    QVERIFY(backend->confirmedSourceFrame().isEmpty());

    controller.pause();
    QTRY_VERIFY_WITH_TIMEOUT(backend->m_isPaused, 5000);
    QJsonObject captured;
    QTRY_VERIFY_WITH_TIMEOUT(!(captured = backend->indexedProperty("videomagic-paused-frame")).isEmpty(), 5000);
    const QString file = QString::number(captured.value(QStringLiteral("file-id")).toInteger(-1));
    const QString stream = QString::number(captured.value(QStringLiteral("source-stream-index")).toInteger(-1));
    const QString packet = QString::number(captured.value(QStringLiteral("packet-pos")).toInteger(-1));
    const QString pts = QString::number(captured.value(QStringLiteral("media-pts")).toDouble(), 'g', 17);
    int error = 0;
    const QJsonObject resolved = backend->indexedCommand({QStringLiteral("videomagic-find-indexed-frame"),
        file, stream, packet, pts}, &error);
    QVERIFY(error >= 0);
    const qint64 ordinal = resolved.value(QStringLiteral("source-ordinal")).toInteger(-1);
    QVERIFY(ordinal > 0);
    controller.setPosition(4000);
    QTRY_VERIFY_WITH_TIMEOUT(!backend->m_pendingSeek && backend->m_activeSeekRequestId == 0, 5000);
    QTRY_VERIFY_WITH_TIMEOUT(!backend->indexedProperty("videomagic-paused-frame").isEmpty(), 5000);
    const QJsonObject laterPaused = backend->indexedProperty("videomagic-paused-frame");
    QVERIFY(controller.locatePausedSourceFrame());
    QTRY_VERIFY_WITH_TIMEOUT(backend->sourceFrameMatches(backend->confirmedSourceFrame()), 15000);
    QVERIFY(backend->confirmedSourceFrame().value(QStringLiteral("source-ordinal")).toInteger(-1) > ordinal);
    QVERIFY(std::abs(backend->confirmedSourceFrame().value(QStringLiteral("media-pts")).toDouble()
        - laterPaused.value(QStringLiteral("media-pts")).toDouble()) < 0.000001);
    QVERIFY(controller.locateIndexedSourceFrame(ordinal));
    QTRY_VERIFY_WITH_TIMEOUT(backend->sourceFrameMatches(backend->confirmedSourceFrame()), 15000);
    for (int argument = 1; argument <= 4; ++argument) {
        QStringList invalid{QStringLiteral("videomagic-find-indexed-frame"), file, stream, packet, pts};
        invalid[argument] = argument == 4 ? QStringLiteral("-99999") : QStringLiteral("-1");
        QVERIFY(backend->indexedCommand(invalid, &error).isEmpty());
        QVERIFY(error < 0);
    }
    QVERIFY(controller.locatePausedSourceFrame());
    QTRY_VERIFY_WITH_TIMEOUT(backend->sourceFrameMatches(backend->confirmedSourceFrame()), 15000);
    const QJsonObject identity = backend->confirmedSourceFrame();
    QCOMPARE(identity.value(QStringLiteral("source-ordinal")).toInteger(-1), ordinal);
    QCOMPARE(identity.value(QStringLiteral("file-id")), captured.value(QStringLiteral("file-id")));
    QCOMPARE(identity.value(QStringLiteral("source-stream-index")), captured.value(QStringLiteral("source-stream-index")));
    QVERIFY(std::abs(identity.value(QStringLiteral("media-pts")).toDouble()
        - captured.value(QStringLiteral("media-pts")).toDouble()) < 0.000001);
    QVERIFY(errors.isEmpty());
    controller.shutdown();
}

void PlaybackBackendSmoke::indexedScreenshot()
{
    QWidget window;
    VideoPlayerController controller;
    auto *layout = new QVBoxLayout(&window);
    layout->addWidget(controller.createVideoOutput(&window));
    window.resize(640, 400);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto *backend = controller.findChild<MpvPlaybackBackend *>();
    QVERIFY(backend && backend->m_handle);
    controller.setMuted(true);
    const QString cfr = QStringLiteral(VIDEOMAGIC_TEST_MEDIA_DIR)
        + QStringLiteral("/cfr_25fps_aac.mp4");
    const QString vfr = QStringLiteral(VIDEOMAGIC_TEST_MEDIA_DIR)
        + QStringLiteral("/vfr_15_30fps.mp4");
    controller.loadVideo(cfr);
    QTRY_VERIFY_WITH_TIMEOUT(backend->isCurrentMedia(), 15000);
    QVERIFY(backend->locateIndexedSourceFrame(125));
    QTRY_VERIFY_WITH_TIMEOUT(backend->sourceFrameMatches(backend->confirmedSourceFrame()), 15000);
    const QJsonObject expected = backend->confirmedSourceFrame();
    const quint64 nextRequest = backend->m_nextRequestId;
    for (const QString &field : {QStringLiteral("file-id"), QStringLiteral("request-id"),
             QStringLiteral("generation"), QStringLiteral("frame-id"),
             QStringLiteral("source-ordinal"), QStringLiteral("source-stream-index")}) {
        QJsonObject wrong = expected;
        wrong.insert(field, wrong.value(field).toInteger() + 1);
        QCOMPARE(backend->requestSourceFrameImage(wrong), quint64(0));
    }
    QJsonObject invalid = expected;
    invalid.insert(QStringLiteral("valid"), false);
    QCOMPARE(backend->requestSourceFrameImage(invalid), quint64(0));
    QCOMPARE(backend->m_nextRequestId, nextRequest);
    QSignalSpy finished(backend, &MpvPlaybackBackend::sourceFrameImageFinished);
    const quint64 ticket = backend->requestSourceFrameImage(expected);
    QVERIFY(ticket);
    QVERIFY(backend->isSourceFrameImagePending());
    QCOMPARE(backend->requestSourceFrameImage(expected), quint64(0));
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 15000);
    QVERIFY(!qvariant_cast<QImage>(finished.first().at(1)).isNull());
    QCOMPARE(finished.first().at(2).toJsonObject(), expected);
    QCOMPARE(finished.first().at(3).toJsonObject(), expected);
    QCOMPARE(finished.first().at(4).toInt(), 0);
    QVERIFY(!backend->isSourceFrameImagePending());

    for (const QString &action : {QStringLiteral("early-cancel"), QStringLiteral("late-cancel"),
             QStringLiteral("play"), QStringLiteral("replacement")}) {
        QVERIFY(backend->locateIndexedSourceFrame(125));
        QTRY_VERIFY_WITH_TIMEOUT(backend->sourceFrameMatches(backend->confirmedSourceFrame()), 15000);
        const QJsonObject current = backend->confirmedSourceFrame();
        finished.clear();
        bool copied = false;
        const auto connection = connect(backend, &MpvPlaybackBackend::sourceFrameImageCopied,
            this, [&](quint64, bool hasImage) {
            copied = hasImage;
            if (action == QStringLiteral("late-cancel")) backend->cancelSourceFrameImage();
            if (action == QStringLiteral("play")) controller.play();
            if (action == QStringLiteral("replacement")) controller.loadVideo(vfr);
        });
        QVERIFY(backend->requestSourceFrameImage(current));
        if (action == QStringLiteral("early-cancel")) backend->cancelSourceFrameImage();
        QVERIFY(backend->isSourceFrameImagePending());
        QCOMPARE(backend->requestSourceFrameImage(current), quint64(0));
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 15000);
        disconnect(connection);
        QVERIFY(qvariant_cast<QImage>(finished.first().at(1)).isNull());
        QVERIFY(finished.first().at(4).toInt() < 0);
        if (action != QStringLiteral("early-cancel")) QVERIFY(copied);
        QVERIFY(!backend->isSourceFrameImagePending());
        qInfo() << "indexed screenshot discarded" << action << "pixel_copy" << copied;
    }
    controller.shutdown();
    QCOMPARE(backend->requestSourceFrameImage(expected), quint64(0));
}
#endif

void PlaybackBackendSmoke::nativeFrameStep_data()
{
    QTest::addColumn<QString>("fileName");
    QTest::addColumn<qint64>("startPosition");
    QTest::addColumn<qint64>("nextPosition");
    QTest::newRow("cfr") << QStringLiteral("cfr_25fps_aac.mp4")
        << qint64(2000) << qint64(2040);
    QTest::newRow("vfr") << QStringLiteral("vfr_15_30fps.mp4")
        << qint64(4000) << qint64(4033);
}

void PlaybackBackendSmoke::nativeFrameStep()
{
    QFETCH(QString, fileName);
    QFETCH(qint64, startPosition);
    QFETCH(qint64, nextPosition);
    QWidget window;
    VideoPlayerController controller;
    QSignalSpy errors(&controller, &VideoPlayerController::errorOccurred);
    qint64 position = -1;
    PlaybackTypes::PlaybackState state = PlaybackTypes::StoppedState;
    connect(&controller, &VideoPlayerController::positionChanged, this,
        [&position](qint64 value) { position = value; });
    connect(&controller, &VideoPlayerController::playbackStateChanged, this,
        [&state](PlaybackTypes::PlaybackState value) { state = value; });
    auto *layout = new QVBoxLayout(&window);
    layout->addWidget(controller.createVideoOutput(&window));
    window.resize(640, 400);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QVERIFY(controller.supportsNativeFrameStep());
    QVERIFY(!controller.supportsPreciseFrameAccess());
    QVERIFY(!controller.stepFrame(1));
    controller.setMuted(true);
    controller.loadVideo(QStringLiteral(VIDEOMAGIC_TEST_MEDIA_DIR)
        + QLatin1Char('/') + fileName);
    auto *backend = controller.findChild<MpvPlaybackBackend *>();
    QVERIFY(backend);
    QTRY_VERIFY_WITH_TIMEOUT(backend->isCurrentMedia(), 15000);
    controller.pause();
    controller.setPosition(startPosition);
    QTRY_VERIFY_WITH_TIMEOUT(std::abs(position - startPosition) <= 1, 10000);
    QVERIFY(!controller.stepFrame(0));
    QVERIFY(!controller.stepFrame(2));
    QVERIFY(controller.stepFrame(1));
    QTRY_COMPARE_WITH_TIMEOUT(state, PlaybackTypes::PausedState, 5000);
    QTRY_VERIFY_WITH_TIMEOUT(std::abs(position - nextPosition) <= 1, 10000);
    QVERIFY(controller.stepFrame(-1));
    QTRY_VERIFY_WITH_TIMEOUT(std::abs(position - startPosition) <= 1, 10000);
    QVERIFY(!controller.supportsPreciseFrameAccess());
    QVERIFY2(errors.isEmpty(), errors.isEmpty() ? ""
        : qPrintable(errors.first().at(1).toString()));
    controller.shutdown();
    QVERIFY(!controller.stepFrame(1));
}

void PlaybackBackendSmoke::microsecondTargets()
{
    MpvPlaybackBackend backend;
    backend.setPositionUs(4033333);
    QVERIFY(backend.m_pendingSeek.has_value());
    QCOMPARE(*backend.m_pendingSeek, qint64(4033333));
    backend.setPositionUs(1);
    QCOMPARE(*backend.m_pendingSeek, qint64(1));
    backend.setPositionUs(-1);
    QCOMPARE(*backend.m_pendingSeek, qint64(0));
    backend.setPositionUs(std::numeric_limits<qint64>::max());
    QCOMPARE(*backend.m_pendingSeek, std::numeric_limits<qint64>::max());
    backend.setPosition(std::numeric_limits<qint64>::max());
    QCOMPARE(*backend.m_pendingSeek,
             (std::numeric_limits<qint64>::max() / 1000) * 1000);
    backend.setPosition(-1);
    QCOMPARE(*backend.m_pendingSeek, qint64(0));
}

void PlaybackBackendSmoke::staleEvents()
{
    QWidget window;
    VideoPlayerController controller;
    auto *layout = new QVBoxLayout(&window);
    layout->addWidget(controller.createVideoOutput(&window));
    window.resize(640, 400);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto *backend = controller.findChild<MpvPlaybackBackend *>();
    QVERIFY(backend && backend->m_handle);
    controller.setMuted(true);
    controller.loadVideo(QStringLiteral(VIDEOMAGIC_TEST_MEDIA_DIR)
                         + QStringLiteral("/cfr_25fps_aac.mp4"));
    QTRY_VERIFY_WITH_TIMEOUT(backend->isCurrentMedia(), 15000);
    const auto oldObservers = backend->m_propertyObservers;
    const quint64 oldGeneration = backend->m_generation;
    const quint64 oldControlSequence = backend->m_controlSequence;
    controller.loadVideo(QStringLiteral(VIDEOMAGIC_TEST_MEDIA_DIR)
                         + QStringLiteral("/vfr_15_30fps.mp4"));
    QTRY_VERIFY_WITH_TIMEOUT(backend->isCurrentMedia(), 15000);
    QCOMPARE(oldObservers.size(), 5);
    QCOMPARE(backend->m_propertyObservers.size(), 5);
    for (quint64 observerId : oldObservers.keys()) {
        QVERIFY(!backend->m_propertyObservers.contains(observerId));
    }

    QSignalSpy positions(backend, &MpvPlaybackBackend::positionChanged);
    QSignalSpy durations(backend, &MpvPlaybackBackend::durationChanged);
    QSignalSpy states(backend, &MpvPlaybackBackend::playbackStateChanged);
    QSignalSpy statuses(backend, &MpvPlaybackBackend::mediaStatusChanged);
    QSignalSpy errors(backend, &MpvPlaybackBackend::errorOccurred);
    const bool previousPaused = backend->m_isPaused;
    const bool previousEndReached = backend->m_endReached;
    double staleSeconds = 123.456;
    for (auto observer = oldObservers.cbegin(); observer != oldObservers.cend(); ++observer) {
        int staleFlag = observer.value() == MpvPlaybackBackend::Paused ? !previousPaused : 1;
        const bool flagProperty = observer.value() == MpvPlaybackBackend::Paused
            || observer.value() == MpvPlaybackBackend::EndReached
            || observer.value() == MpvPlaybackBackend::Seeking;
        mpv_event_property property{};
        property.format = flagProperty ? MPV_FORMAT_FLAG : MPV_FORMAT_DOUBLE;
        property.data = flagProperty ? static_cast<void *>(&staleFlag)
                                     : static_cast<void *>(&staleSeconds);
        backend->handleProperty(observer.key(), property);
    }
    QVERIFY(positions.isEmpty());
    QVERIFY(durations.isEmpty());
    QVERIFY(states.isEmpty());
    QVERIFY(statuses.isEmpty());
    QCOMPARE(backend->m_isPaused, previousPaused);
    QCOMPARE(backend->m_endReached, previousEndReached);

    const quint64 staleSeekId = backend->m_nextRequestId++;
    backend->m_requests.insert(staleSeekId,
        {MpvPlaybackBackend::RequestKind::Seek, oldGeneration, oldControlSequence,
         QStringLiteral("injected old seek")});
    const quint64 currentSeekId = backend->m_nextRequestId++;
    backend->m_activeSeekRequestId = currentSeekId;
    backend->m_pendingSeek = 4033333;
    backend->handleReply(staleSeekId, MPV_ERROR_GENERIC);
    QCOMPARE(backend->m_activeSeekRequestId, currentSeekId);
    QVERIFY(backend->m_pendingSeek.has_value());
    QCOMPARE(*backend->m_pendingSeek, qint64(4033333));
    QVERIFY(!backend->m_requests.contains(staleSeekId));
    QVERIFY(errors.isEmpty());
    backend->m_activeSeekRequestId = 0;
    backend->m_pendingSeek.reset();

    const quint64 staleControlId = backend->m_nextRequestId++;
    backend->m_requests.insert(staleControlId,
        {MpvPlaybackBackend::RequestKind::Control, backend->m_generation, oldControlSequence,
         QStringLiteral("injected old control")});
    backend->handleReply(staleControlId, MPV_ERROR_GENERIC);
    QVERIFY(errors.isEmpty());
    QVERIFY(states.isEmpty());

    controller.pause();
    mpv_event_property currentProperty{};
    currentProperty.format = MPV_FORMAT_DOUBLE;
    currentProperty.data = &staleSeconds;
    const quint64 currentObserver = backend->m_propertyObservers.key(MpvPlaybackBackend::Position, 0);
    QVERIFY(currentObserver != 0);
    backend->handleProperty(currentObserver, currentProperty);
    QCOMPARE(positions.size(), 1);
    QCOMPARE(positions.first().first().toLongLong(), qint64(123456));
    qInfo("STALE_EVENT_INJECTION old_properties=5 old_seek=1 old_control=1 current_property=accepted");
    controller.shutdown();
}

void PlaybackBackendSmoke::pausedSeekPixels_data()
{
    QTest::addColumn<QString>("fileName");
    QTest::addColumn<int>("firstFrame");
    QTest::addColumn<QList<qint64>>("frameTimesUs");
    QTest::addColumn<QList<int>>("targets");
    QTest::addColumn<double>("prerollSeconds");
    QTest::newRow("cfr-middle") << QStringLiteral("cfr_25fps_aac.mp4") << 49
        << QList<qint64>{1960000, 2000000, 2040000, 2080000} << QList<int>{1, 2, 1} << -1.0;
    QTest::newRow("cfr-first") << QStringLiteral("cfr_25fps_aac.mp4") << 0
        << QList<qint64>{0, 40000, 80000, 120000} << QList<int>{0, 1, 0} << -1.0;
    QTest::newRow("cfr-last") << QStringLiteral("cfr_25fps_aac.mp4") << 246
        << QList<qint64>{9840000, 9880000, 9920000, 9960000} << QList<int>{3, 2, 3} << -1.0;
    QTest::newRow("vfr-transition") << QStringLiteral("vfr_15_30fps.mp4") << 59
        << QList<qint64>{3933333, 4000000, 4033333, 4066667} << QList<int>{1, 2, 1} << -1.0;
    QTest::newRow("mpegts-first") << QStringLiteral("missing_nb_frames.ts") << 0
        << QList<qint64>{0, 40000, 80000, 120000} << QList<int>{0, 1, 0} << 1.0;
    QTest::newRow("mpegts-middle") << QStringLiteral("missing_nb_frames.ts") << 49
        << QList<qint64>{1960000, 2000000, 2040000, 2080000} << QList<int>{1, 2, 1} << 1.0;
    if (qEnvironmentVariableIsSet("VIDEOMAGIC_TEST_PREROLL_MATRIX")) {
        QTest::newRow("mpegts-last") << QStringLiteral("missing_nb_frames.ts") << 196
            << QList<qint64>{7840000, 7880000, 7920000, 7960000} << QList<int>{3, 2, 3} << 1.0;
        QTest::newRow("mpegts-long-last") << QStringLiteral("missing_nb_frames.ts") << 196
            << QList<qint64>{7840000, 7880000, 7920000, 7960000} << QList<int>{3, 2, 3} << 2.0;
        QTest::newRow("mpegts-reorder-last") << QStringLiteral("missing_nb_frames.ts") << 196
            << QList<qint64>{7840000, 7880000, 7920000, 7960000} << QList<int>{3, 2, 3} << 2.12;
        QTest::newRow("mpegts-interior") << QStringLiteral("missing_nb_frames.ts") << 74
            << QList<qint64>{2960000, 3000000, 3040000, 3080000} << QList<int>{1, 2, 1} << 1.0;
        QTest::newRow("mpegts-long-interior") << QStringLiteral("missing_nb_frames.ts") << 74
            << QList<qint64>{2960000, 3000000, 3040000, 3080000} << QList<int>{1, 2, 1} << 2.0;
        QTest::newRow("mpegts-default-first") << QStringLiteral("missing_nb_frames.ts") << 0
            << QList<qint64>{0, 40000, 80000, 120000} << QList<int>{0, 1, 0} << -1.0;
        QTest::newRow("mpegts-default-middle") << QStringLiteral("missing_nb_frames.ts") << 49
            << QList<qint64>{1960000, 2000000, 2040000, 2080000} << QList<int>{1, 2, 1} << -1.0;
        QTest::newRow("mpegts-short-first") << QStringLiteral("missing_nb_frames.ts") << 0
            << QList<qint64>{0, 40000, 80000, 120000} << QList<int>{0, 1, 0} << 0.1;
        QTest::newRow("mpegts-short-middle") << QStringLiteral("missing_nb_frames.ts") << 49
            << QList<qint64>{1960000, 2000000, 2040000, 2080000} << QList<int>{1, 2, 1} << 0.1;
    }
}

void PlaybackBackendSmoke::pausedSeekPixels()
{
    QFETCH(QString, fileName);
    QFETCH(int, firstFrame);
    QFETCH(QList<qint64>, frameTimesUs);
    QFETCH(QList<int>, targets);
    QFETCH(double, prerollSeconds);
    const QString source = QStringLiteral(VIDEOMAGIC_TEST_MEDIA_DIR)
        + QLatin1Char('/') + fileName;
    QVERIFY(QFileInfo::exists(source));
    QTemporaryDir references;
    QVERIFY(references.isValid());
    QProcess decoder;
    decoder.start(QStringLiteral(VIDEOMAGIC_TEST_FFMPEG), {
        QStringLiteral("-v"), QStringLiteral("error"),
        QStringLiteral("-i"), source,
        QStringLiteral("-vf"), QStringLiteral("select=between(n\\,%1\\,%2)")
            .arg(firstFrame).arg(firstFrame + 3),
        QStringLiteral("-fps_mode"), QStringLiteral("passthrough"),
        QStringLiteral("-frames:v"), QStringLiteral("4"),
        QStringLiteral("-pix_fmt"), QStringLiteral("rgb24"),
        references.filePath(QStringLiteral("frame-%d.png"))});
    QVERIFY(decoder.waitForStarted(5000));
    QVERIFY(decoder.waitForFinished(30000));
    QCOMPARE(decoder.exitStatus(), QProcess::NormalExit);
    QVERIFY2(decoder.exitCode() == 0, decoder.readAllStandardError().constData());
    QVector<QImage> expected;
    for (int frame = 1; frame <= 4; ++frame) {
        expected.append(QImage(references.filePath(
            QStringLiteral("frame-%1.png").arg(frame))).convertToFormat(QImage::Format_RGB888));
        QVERIFY(!expected.last().isNull());
    }

    QString playbackSource = source;
    if (qEnvironmentVariableIsSet("VIDEOMAGIC_TEST_PREROLL_MATRIX")
        && qEnvironmentVariableIsSet("VIDEOMAGIC_TEST_REMUX_MP4")) {
        playbackSource = references.filePath(QStringLiteral("remux.mp4"));
        decoder.start(QStringLiteral(VIDEOMAGIC_TEST_FFMPEG), {
            QStringLiteral("-v"), QStringLiteral("error"),
            QStringLiteral("-i"), source,
            QStringLiteral("-map"), QStringLiteral("0:v:0"),
            QStringLiteral("-c:v"), QStringLiteral("copy"),
            QStringLiteral("-an"), playbackSource});
        QVERIFY(decoder.waitForStarted(5000));
        QVERIFY(decoder.waitForFinished(30000));
        QCOMPARE(decoder.exitStatus(), QProcess::NormalExit);
        QVERIFY2(decoder.exitCode() == 0, decoder.readAllStandardError().constData());
        qInfo("SEEK_REMUX container=mp4 stream_copy=1 reference=original test_only=1");
    }

    const bool packetPreroll = qEnvironmentVariableIsSet("VIDEOMAGIC_TEST_PREROLL_MATRIX")
        && qEnvironmentVariableIsSet("VIDEOMAGIC_TEST_PACKET_PREROLL");
    struct KeyPacket
    {
        qint64 pts;
        qint64 dts;
    };
    QVector<KeyPacket> keyPackets;
    double timeBaseSeconds = 0.0;
    double sourceStartSeconds = 0.0;
    if (packetPreroll) {
        decoder.start(QStringLiteral(VIDEOMAGIC_TEST_FFPROBE), {
            QStringLiteral("-v"), QStringLiteral("error"),
            QStringLiteral("-select_streams"), QStringLiteral("v:0"),
            QStringLiteral("-show_packets"), QStringLiteral("-show_streams"),
            QStringLiteral("-show_entries"),
            QStringLiteral("packet=pts,dts,flags:stream=time_base,start_pts"),
            QStringLiteral("-of"), QStringLiteral("json"), playbackSource});
        QVERIFY(decoder.waitForStarted(5000));
        QVERIFY(decoder.waitForFinished(30000));
        QCOMPARE(decoder.exitStatus(), QProcess::NormalExit);
        QVERIFY2(decoder.exitCode() == 0, decoder.readAllStandardError().constData());
        QJsonParseError parseError;
        const QJsonDocument packetDocument = QJsonDocument::fromJson(
            decoder.readAllStandardOutput(), &parseError);
        QCOMPARE(parseError.error, QJsonParseError::NoError);
        QVERIFY(packetDocument.isObject());
        const QJsonArray streams = packetDocument.object().value(QStringLiteral("streams")).toArray();
        QCOMPARE(streams.size(), 1);
        const QJsonObject stream = streams.first().toObject();
        const QStringList timeBase = stream.value(QStringLiteral("time_base")).toString().split('/');
        QCOMPARE(timeBase.size(), 2);
        bool numeratorValid = false;
        bool denominatorValid = false;
        const qint64 numerator = timeBase.at(0).toLongLong(&numeratorValid);
        const qint64 denominator = timeBase.at(1).toLongLong(&denominatorValid);
        QVERIFY(numeratorValid && denominatorValid && numerator > 0 && denominator > 0);
        timeBaseSeconds = double(numerator) / double(denominator);
        bool startValid = false;
        const qint64 startPts = stream.value(QStringLiteral("start_pts")).toVariant().toLongLong(&startValid);
        QVERIFY(startValid);
        sourceStartSeconds = double(startPts) * timeBaseSeconds;
        const QJsonArray packets = packetDocument.object().value(QStringLiteral("packets")).toArray();
        for (const QJsonValue &value : packets) {
            const QJsonObject packet = value.toObject();
            if (!packet.value(QStringLiteral("flags")).toString().contains('K')) {
                continue;
            }
            bool ptsValid = false;
            bool dtsValid = false;
            const qint64 pts = packet.value(QStringLiteral("pts")).toVariant().toLongLong(&ptsValid);
            const qint64 dts = packet.value(QStringLiteral("dts")).toVariant().toLongLong(&dtsValid);
            QVERIFY2(ptsValid && dtsValid && dts <= pts, "Key packet has no usable PTS/DTS");
            keyPackets.append({pts, dts});
        }
        QVERIFY(!keyPackets.isEmpty());
        std::sort(keyPackets.begin(), keyPackets.end(), [](const KeyPacket &left, const KeyPacket &right) {
            return left.pts < right.pts;
        });
        qInfo("SEEK_PACKET_INDEX keys=%lld time_base=%.12f source_start=%.9f test_only=1",
              static_cast<long long>(keyPackets.size()), timeBaseSeconds, sourceStartSeconds);
    }

    QWidget window;
    VideoPlayerController controller;
    QSignalSpy errors(&controller, &VideoPlayerController::errorOccurred);
    auto *layout = new QVBoxLayout(&window);
    layout->addWidget(controller.createVideoOutput(&window));
    window.resize(640, 400);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto *backend = controller.findChild<MpvPlaybackBackend *>();
    QVERIFY(backend && backend->m_handle);
    if (!packetPreroll && prerollSeconds >= 0.0) {
        QVERIFY(mpv_set_property(backend->m_handle, "hr-seek-demuxer-offset",
                                 MPV_FORMAT_DOUBLE, &prerollSeconds) >= 0);
    }
    double effectivePreroll = -1.0;
    QVERIFY(mpv_get_property(backend->m_handle, "hr-seek-demuxer-offset",
                             MPV_FORMAT_DOUBLE, &effectivePreroll) >= 0);
    qInfo("SEEK_PROBE preroll_seconds=%.6f overridden=%d test_only=1",
            effectivePreroll, !packetPreroll && prerollSeconds >= 0.0);
    const bool forceSoftwareDecode = qEnvironmentVariableIsSet("VIDEOMAGIC_TEST_PREROLL_MATRIX")
        && qEnvironmentVariableIsSet("VIDEOMAGIC_TEST_SOFTWARE_DECODE");
    if (forceSoftwareDecode) {
        QVERIFY(mpv_set_property_string(backend->m_handle, "hwdec", "no") >= 0);
    }
    std::unique_ptr<mpv_handle, decltype(&mpv_destroy)> traceClient(nullptr, &mpv_destroy);
    bool traceOverflow = false;
    quint64 traceMessages = 0;
    quint64 traceFiltered = 0;
    if (qEnvironmentVariableIsSet("VIDEOMAGIC_TEST_PREROLL_MATRIX")
        && qEnvironmentVariableIsSet("VIDEOMAGIC_TEST_MPV_TRACE")) {
        traceClient.reset(mpv_create_weak_client(backend->m_handle, "seek_trace"));
        QVERIFY(traceClient);
        QVERIFY(mpv_request_log_messages(traceClient.get(), "trace") >= 0);
    }
    const auto drainTrace = [&]() {
        if (!traceClient) {
            return;
        }
        while (const mpv_event *event = mpv_wait_event(traceClient.get(), 0.0)) {
            if (event->event_id == MPV_EVENT_NONE) {
                break;
            }
            if (event->event_id == MPV_EVENT_LOG_MESSAGE && event->data) {
                const auto *message = static_cast<const mpv_event_log_message *>(event->data);
                ++traceMessages;
                if (QByteArray(message->prefix).startsWith("vo/")
                    && QByteArray(message->level) == "trace") {
                    ++traceFiltered;
                    continue;
                }
                qInfo("MPV_TRACE prefix=%s level=%s %s", message->prefix, message->level, message->text);
            } else if (event->event_id == MPV_EVENT_QUEUE_OVERFLOW) {
                traceOverflow = true;
            }
        }
    };
    controller.setMuted(true);
    controller.loadVideo(playbackSource);
    QTRY_VERIFY_WITH_TIMEOUT((drainTrace(), backend->isCurrentMedia()), 15000);
    controller.pause();

    double observedPosition = -1.0;
    int observedPaused = 0;
    int observedSeeking = 1;
    double demuxerStart = -1.0;
    mpv_get_property(backend->m_handle, "demuxer-start-time", MPV_FORMAT_DOUBLE, &demuxerStart);
    qInfo("SEEK_TIMELINE source=%s demuxer_start=%.9f", qPrintable(fileName), demuxerStart);
    if (packetPreroll) {
        QVERIFY2(std::abs(demuxerStart - sourceStartSeconds) < 0.000001,
                 "Packet stream origin differs from mpv demuxer origin");
    }
    const auto settledAt = [backend, &observedPosition, &observedPaused, &observedSeeking,
                            &drainTrace](double target) {
        drainTrace();
        return backend->m_activeSeekRequestId == 0 && !backend->m_pendingSeek
            && mpv_get_property(backend->m_handle, "pause", MPV_FORMAT_FLAG, &observedPaused) >= 0
            && mpv_get_property(backend->m_handle, "seeking", MPV_FORMAT_FLAG, &observedSeeking) >= 0
            && mpv_get_property(backend->m_handle, "time-pos", MPV_FORMAT_DOUBLE, &observedPosition) >= 0
            && observedPaused && !observedSeeking && std::abs(observedPosition - target) < 0.000001;
    };
    const auto difference = [](const QImage &actual, const QImage &reference) {
        if (actual.size() != reference.size()) {
            return std::numeric_limits<double>::infinity();
        }
        double total = 0.0;
        for (int row = 0; row < actual.height(); ++row) {
            const uchar *actualRow = actual.constScanLine(row);
            const uchar *referenceRow = reference.constScanLine(row);
            for (int channel = 0; channel < actual.width() * 3; ++channel) {
                total += std::abs(int(actualRow[channel]) - int(referenceRow[channel]));
            }
        }
        return total / (double(actual.width()) * actual.height() * 3.0);
    };

    for (int targetIndex : targets) {
        const qint64 targetUs = frameTimesUs.at(targetIndex);
        if (packetPreroll) {
            const double sourceTarget = sourceStartSeconds + double(targetUs) / 1000000.0;
            const KeyPacket *selected = nullptr;
            for (const KeyPacket &packet : keyPackets) {
                if (double(packet.pts) * timeBaseSeconds <= sourceTarget + 0.0000005) {
                    selected = &packet;
                } else {
                    break;
                }
            }
            QVERIFY2(selected, "No key packet precedes target");
            const double decodeStart = double(selected->dts) * timeBaseSeconds - timeBaseSeconds;
            double targetPreroll = std::max(0.0, sourceTarget - decodeStart);
            QVERIFY(std::isfinite(targetPreroll));
            QVERIFY(mpv_set_property(backend->m_handle, "hr-seek-demuxer-offset",
                                     MPV_FORMAT_DOUBLE, &targetPreroll) >= 0);
            double appliedPreroll = -1.0;
            QVERIFY(mpv_get_property(backend->m_handle, "hr-seek-demuxer-offset",
                                     MPV_FORMAT_DOUBLE, &appliedPreroll) >= 0);
            qInfo("SEEK_PACKET_TARGET target_us=%lld key_pts=%lld key_dts=%lld decode_start=%.12f requested=%.12f applied=%.12f",
                  static_cast<long long>(targetUs), static_cast<long long>(selected->pts),
                static_cast<long long>(selected->dts), decodeStart, targetPreroll, appliedPreroll);
            QVERIFY(std::isfinite(appliedPreroll)
                  && std::abs(appliedPreroll - targetPreroll) < timeBaseSeconds / 2.0);
            QVERIFY(sourceTarget - appliedPreroll < double(selected->dts) * timeBaseSeconds);
        }
        backend->setPositionUs(targetUs);
        const auto positionDetails = [&]() {
            return QStringLiteral("seek_us=%1 observed_s=%2 paused=%3 seeking=%4 active=%5 pending=%6")
                .arg(targetUs).arg(observedPosition, 0, 'f', 9)
                .arg(observedPaused).arg(observedSeeking)
                .arg(backend->m_activeSeekRequestId).arg(backend->m_pendingSeek.has_value());
        };
        bool positionConfirmed = true;
        if (qEnvironmentVariableIsSet("VIDEOMAGIC_TEST_PREROLL_MATRIX")) {
            positionConfirmed = QTest::qWaitFor(
                [&]() { return settledAt(double(targetUs) / 1000000.0); }, 10000);
            int endReached = 0;
            QVERIFY(mpv_get_property(backend->m_handle, "eof-reached",
                                     MPV_FORMAT_FLAG, &endReached) >= 0);
            qInfo("SEEK_POSITION_PROBE confirmed=%d eof=%d %s", positionConfirmed,
                  endReached, qPrintable(positionDetails()));
            QVERIFY2(backend->m_activeSeekRequestId == 0 && !backend->m_pendingSeek
                         && observedPaused && !observedSeeking, qPrintable(positionDetails()));
        } else {
            QTRY_VERIFY2_WITH_TIMEOUT(settledAt(double(targetUs) / 1000000.0),
                                     qPrintable(positionDetails()), 10000);
        }
        if (qEnvironmentVariableIsSet("VIDEOMAGIC_TEST_PREROLL_MATRIX")
            && qEnvironmentVariableIsSet("VIDEOMAGIC_TEST_FRAME_IDENTITY")) {
            std::unique_ptr<mpv_handle, decltype(&mpv_destroy)> identityClient(
                mpv_create_weak_client(backend->m_handle, "frame_identity"), &mpv_destroy);
            QVERIFY(identityClient);
            QVERIFY(mpv_get_property_async(identityClient.get(), 1, "video-frame-info", MPV_FORMAT_NODE) >= 0);
            QVERIFY(mpv_get_property_async(identityClient.get(), 2, "video-pts", MPV_FORMAT_DOUBLE) >= 0);
            QVERIFY(mpv_get_property_async(identityClient.get(), 3, "time-pos", MPV_FORMAT_DOUBLE) >= 0);
            bool replies[3] = {false, false, false};
            int replyErrors[3] = {MPV_ERROR_GENERIC, MPV_ERROR_GENERIC, MPV_ERROR_GENERIC};
            QStringList frameFields;
            double videoPts = std::numeric_limits<double>::quiet_NaN();
            double playbackTime = std::numeric_limits<double>::quiet_NaN();
            bool identityOverflow = false;
            const auto collectIdentity = [&]() {
                while (const mpv_event *event = mpv_wait_event(identityClient.get(), 0.0)) {
                    if (event->event_id == MPV_EVENT_NONE) {
                        break;
                    }
                    if (event->event_id == MPV_EVENT_QUEUE_OVERFLOW) {
                        identityOverflow = true;
                    }
                    if (event->event_id != MPV_EVENT_GET_PROPERTY_REPLY
                        || event->reply_userdata < 1 || event->reply_userdata > 3) {
                        continue;
                    }
                    const int replyIndex = int(event->reply_userdata - 1);
                    replies[replyIndex] = true;
                    replyErrors[replyIndex] = event->error;
                    const auto *property = static_cast<const mpv_event_property *>(event->data);
                    if (event->error < 0 || !property || !property->data) {
                        continue;
                    }
                    if (replyIndex == 0 && property->format == MPV_FORMAT_NODE) {
                        const auto *node = static_cast<const mpv_node *>(property->data);
                        if (node->format == MPV_FORMAT_NODE_MAP && node->u.list) {
                            for (int fieldIndex = 0; fieldIndex < node->u.list->num; ++fieldIndex) {
                                frameFields.append(QString::fromUtf8(node->u.list->keys[fieldIndex]));
                            }
                        }
                    } else if (property->format == MPV_FORMAT_DOUBLE) {
                        if (replyIndex == 1) {
                            videoPts = *static_cast<const double *>(property->data);
                        } else if (replyIndex == 2) {
                            playbackTime = *static_cast<const double *>(property->data);
                        }
                    }
                }
                return replies[0] && replies[1] && replies[2];
            };
            QVERIFY(QTest::qWaitFor(collectIdentity, 5000));
            QVERIFY(!identityOverflow);
            qInfo("FRAME_IDENTITY_PROBE before_screenshot=1 target_us=%lld frame_error=%d fields=%s video_pts_error=%d video_pts=%.9f time_error=%d time_pos=%.9f",
                  static_cast<long long>(targetUs), replyErrors[0],
                  qPrintable(frameFields.join(',')), replyErrors[1], videoPts,
                  replyErrors[2], playbackTime);
            QCOMPARE(replyErrors[0], 0);
            QVERIFY(!frameFields.isEmpty());
            QCOMPARE(replyErrors[2], 0);
            QVERIFY(std::isfinite(playbackTime));
        }
        const char *command[] = {"screenshot-raw", "video", "rgba", nullptr};
        mpv_node result{};
        const int captureError = mpv_command_ret(backend->m_handle, command, &result);
        struct ResultGuard
        {
            mpv_node *node;
            ~ResultGuard() { mpv_free_node_contents(node); }
        } guard{&result};
        QVERIFY2(captureError >= 0, mpv_error_string(captureError));
        drainTrace();
        if (traceClient) {
            qInfo("MPV_TRACE_SUMMARY received=%llu filtered_renderer_trace=%llu queue_overflow=%d",
                  static_cast<unsigned long long>(traceMessages),
                  static_cast<unsigned long long>(traceFiltered), traceOverflow);
        }
        QVERIFY2(!traceOverflow, "mpv trace event queue overflowed");
        if (qEnvironmentVariableIsSet("VIDEOMAGIC_TEST_PREROLL_MATRIX")) {
            char *hardwareDecoder = mpv_get_property_string(backend->m_handle, "hwdec-current");
            qInfo("SEEK_DECODER software_requested=%d hwdec_current=%s", forceSoftwareDecode,
                  hardwareDecoder ? hardwareDecoder : "unavailable");
            mpv_free(hardwareDecoder);
        }
        QCOMPARE(result.format, MPV_FORMAT_NODE_MAP);
        const auto field = [&result](const char *name) -> const mpv_node * {
            for (int index = 0; index < result.u.list->num; ++index) {
                if (QByteArray(result.u.list->keys[index]) == name) {
                    return &result.u.list->values[index];
                }
            }
            return nullptr;
        };
        const mpv_node *width = field("w");
        const mpv_node *height = field("h");
        const mpv_node *stride = field("stride");
        const mpv_node *format = field("format");
        const mpv_node *data = field("data");
        QVERIFY(width && height && stride && format && data);
        QCOMPARE(width->format, MPV_FORMAT_INT64);
        QCOMPARE(height->format, MPV_FORMAT_INT64);
        QCOMPARE(stride->format, MPV_FORMAT_INT64);
        QCOMPARE(format->format, MPV_FORMAT_STRING);
        QCOMPARE(QByteArray(format->u.string), QByteArray("rgba"));
        QCOMPARE(data->format, MPV_FORMAT_BYTE_ARRAY);
        QVERIFY(width->u.int64 > 0 && width->u.int64 <= 16384);
        QVERIFY(height->u.int64 > 0 && height->u.int64 <= 16384);
        QVERIFY(stride->u.int64 >= width->u.int64 * 4
                && stride->u.int64 <= std::numeric_limits<int>::max());
        QVERIFY(data->u.ba && data->u.ba->data);
        QVERIFY(quint64(data->u.ba->size) >= quint64(stride->u.int64) * quint64(height->u.int64));
        const QImage captured(static_cast<const uchar *>(data->u.ba->data),
                              int(width->u.int64), int(height->u.int64),
                              int(stride->u.int64), QImage::Format_RGBA8888);
        const QImage rgb = captured.convertToFormat(QImage::Format_RGB888);
        const double targetDifference = difference(rgb, expected.at(targetIndex));
        double closestOther = std::numeric_limits<double>::infinity();
        for (int referenceIndex = 0; referenceIndex < expected.size(); ++referenceIndex) {
            if (referenceIndex != targetIndex) {
                closestOther = std::min(closestOther, difference(rgb, expected.at(referenceIndex)));
            }
        }
          qInfo("PAUSED_SEEK_PIXELS frame=%d seek_us=%lld expected_us=%lld target_mae=%.6f closest_other_mae=%.6f",
              firstFrame + targetIndex, static_cast<long long>(targetUs),
              static_cast<long long>(targetUs), targetDifference, closestOther);
          QVERIFY2(positionConfirmed, qPrintable(positionDetails()));
        QVERIFY(targetDifference < 8.0);
        QVERIFY(targetDifference < closestOther);
    }
    QVERIFY(errors.isEmpty());
    QVERIFY(!controller.supportsPreciseFrameAccess());
    traceClient.reset();
    controller.shutdown();
}
#endif

QTEST_MAIN(PlaybackBackendSmoke)
#include "PlaybackBackendSmoke.moc"