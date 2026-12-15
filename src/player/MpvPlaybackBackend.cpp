#include "player/MpvPlaybackBackend.h"

#include <mpv/client.h>

#include <QMetaObject>
#include <QFileInfo>
#include <QJsonArray>
#include <QTimer>

#ifdef VIDEOMAGIC_LIBMPV_INDEXED
#include "media/LocalFileFingerprint.h"
#include <QDataStream>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QSaveFile>
#include <QStandardPaths>
#include <QtEndian>
#include <windows.h>
#include <psapi.h>

namespace {
constexpr qint64 kSourceCacheMaximumBytes = 24000100;

bool verifyIndexedRuntime(QByteArray *cacheEngine)
{
#ifdef VIDEOMAGIC_PORTABLE
    const QFileInfo manifestInfo(QCoreApplication::applicationDirPath()
        + QStringLiteral("/runtime-manifest.json"));
#else
    const QFileInfo manifestInfo(QString::fromUtf8(VIDEOMAGIC_MPV_RUNTIME_MANIFEST));
#endif
    QFile manifestFile(manifestInfo.absoluteFilePath());
    if (!manifestFile.open(QIODevice::ReadOnly)) {
        return false;
    }
    const QJsonObject expected = QJsonDocument::fromJson(manifestFile.readAll()).object()
        .value(QStringLiteral("verified_modules")).toObject();
    const QStringList names = {QStringLiteral("libmpv-2.dll"),
        QStringLiteral("avcodec-63.dll"), QStringLiteral("avdevice-63.dll"),
        QStringLiteral("avfilter-12.dll"), QStringLiteral("avformat-63.dll"),
        QStringLiteral("avutil-61.dll"), QStringLiteral("swresample-7.dll"),
        QStringLiteral("swscale-10.dll")};
    bool valid = expected.size() == names.size();
    QJsonObject modules;
    for (const QString &name : names) {
        const HMODULE module = GetModuleHandleW(name.toStdWString().c_str());
        wchar_t buffer[32768];
        const DWORD length = module ? GetModuleFileNameW(module, buffer, 32768) : 0;
        const QString path = length && length < 32768
            ? QString::fromWCharArray(buffer, static_cast<int>(length)) : QString();
        const QDir directory = name == QStringLiteral("libmpv-2.dll")
            ? QDir(QCoreApplication::applicationDirPath()) : manifestInfo.absoluteDir();
        QFile binary(path);
        QCryptographicHash hash(QCryptographicHash::Sha256);
        const bool hashed = binary.open(QIODevice::ReadOnly) && hash.addData(&binary);
        const QString digest = hashed ? QString::fromLatin1(hash.result().toHex()) : QString();
        const bool matched = hashed && expected.value(name).toString().size() == 64
            && digest == expected.value(name).toString()
            && QFileInfo(path).canonicalFilePath().compare(
                QFileInfo(directory.filePath(name)).canonicalFilePath(), Qt::CaseInsensitive) == 0;
        valid = valid && matched;
        modules.insert(name, QJsonObject{{QStringLiteral("path"), path},
            {QStringLiteral("sha256"), digest}, {QStringLiteral("valid"), matched}});
    }
    HMODULE loadedModules[1024];
    DWORD required = 0;
    const bool enumerated = EnumProcessModules(GetCurrentProcess(), loadedModules,
        sizeof(loadedModules), &required) && required <= sizeof(loadedModules);
    valid = valid && enumerated;
    if (enumerated) {
        for (DWORD moduleIndex = 0; moduleIndex < required / sizeof(HMODULE); ++moduleIndex) {
            wchar_t buffer[32768];
            const DWORD length = GetModuleFileNameW(loadedModules[moduleIndex], buffer, 32768);
            const QString name = length && length < 32768
                ? QFileInfo(QString::fromWCharArray(buffer, static_cast<int>(length))).fileName().toLower()
                : QString();
            if (name.isEmpty() || name.contains(QStringLiteral("whisper"))
                || name.contains(QStringLiteral("ggml"))) {
                valid = false;
            }
        }
    }
    QSaveFile report(QCoreApplication::applicationDirPath()
        + QStringLiteral("/videomagic-mpv-runtime.json"));
    const QByteArray bytes = QJsonDocument(QJsonObject{
        {QStringLiteral("valid"), valid}, {QStringLiteral("modules"), modules},
        {QStringLiteral("manifest"), manifestInfo.absoluteFilePath()}}).toJson();
    const bool accepted = report.open(QIODevice::WriteOnly) && report.write(bytes) == bytes.size()
        && report.commit() && valid;
    if (accepted) {
        *cacheEngine = QCryptographicHash::hash(QJsonDocument(expected).toJson(QJsonDocument::Compact),
            QCryptographicHash::Sha256);
    }
    return accepted;
}
}
#endif

#include <algorithm>
#include <cmath>
#include <limits>

MpvPlaybackBackend::MpvPlaybackBackend(QObject *parent)
    : QObject(parent)
{
#ifdef VIDEOMAGIC_LIBMPV_INDEXED
#ifndef VIDEOMAGIC_PLAYBACK_TEST_PROBE
    const QString cacheRoot = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    if (!cacheRoot.isEmpty()) {
        m_sourceCacheDirectory = QDir(cacheRoot).filePath(QStringLiteral("source-index-v1"));
    }
#endif
    m_indexedTimer = new QTimer(this);
    m_indexedTimer->setInterval(20);
    connect(m_indexedTimer, &QTimer::timeout, this, &MpvPlaybackBackend::pollIndexedSourceFrame);
#endif
}

MpvPlaybackBackend::~MpvPlaybackBackend()
{
    shutdown();
}

bool MpvPlaybackBackend::initialize(WId windowId)
{
    if (m_handle) {
        return true;
    }
#ifdef VIDEOMAGIC_LIBMPV_INDEXED
    if (!verifyIndexedRuntime(&m_sourceCacheEngine)) {
        emit errorOccurred(PlaybackTypes::ResourceError, tr("indexed 隔离运行库校验失败。"));
        return false;
    }
#endif
    if ((mpv_client_api_version() >> 16) != (MPV_CLIENT_API_VERSION >> 16)) {
        emit errorOccurred(PlaybackTypes::ResourceError,
                           tr("libmpv Client API 主版本不兼容。"));
        return false;
    }
#ifdef VIDEOMAGIC_PLAYBACK_DIAGNOSTICS
    qInfo("VIDEOMAGIC_MPV_INIT create_begin");
#endif
    m_handle = mpv_create();
#ifdef VIDEOMAGIC_PLAYBACK_DIAGNOSTICS
    qInfo("VIDEOMAGIC_MPV_INIT create_end");
#endif
    if (!m_handle) {
        emit errorOccurred(PlaybackTypes::ResourceError, tr("无法创建 libmpv。"));
        return false;
    }
    const char *options[][2] = {
        {"config", "no"}, {"terminal", "no"},
        {"input-default-bindings", "no"}, {"input-vo-keyboard", "no"},
    #ifndef VIDEOMAGIC_LIBMPV_INDEXED
        {"osc", "no"},
    #endif
        {"idle", "yes"}, {"keep-open", "yes"},
        {"hwdec", "no"}, {"pause", "yes"},
    #ifdef VIDEOMAGIC_LIBMPV_INDEXED
        {"vo", "gpu-next"}, {"gpu-api", "d3d11"}, {"gpu-context", "d3d11"},
    #endif
        {"rebase-start-time", "yes"}
    };
    for (const auto &option : options) {
        const int result = mpv_set_option_string(m_handle, option[0], option[1]);
        if (result < 0) {
#ifdef VIDEOMAGIC_PLAYBACK_DIAGNOSTICS
            qWarning("VIDEOMAGIC_MPV_INIT option=%s result=%d", option[0], result);
#endif
            reportError(tr("设置 libmpv 选项 %1").arg(QString::fromUtf8(option[0])), result);
            shutdown();
            return false;
        }
    }
    int64_t nativeId = static_cast<int64_t>(windowId);
    int result = mpv_set_option(m_handle, "wid", MPV_FORMAT_INT64, &nativeId);
    if (result >= 0) {
    #ifdef VIDEOMAGIC_PLAYBACK_DIAGNOSTICS
        qInfo("VIDEOMAGIC_MPV_INIT initialize_begin");
    #endif
        result = mpv_initialize(m_handle);
    #ifdef VIDEOMAGIC_PLAYBACK_DIAGNOSTICS
        qInfo("VIDEOMAGIC_MPV_INIT initialize_end result=%d", result);
    #endif
    }
    if (result < 0) {
        reportError(tr("初始化 libmpv 视频输出"), result);
        shutdown();
        return false;
    }
    if (mpv_request_log_messages(m_handle, "warn") < 0) {
        qWarning("MPV_WARNING_SUBSCRIPTION_FAILED");
    }
    mpv_set_wakeup_callback(m_handle, &MpvPlaybackBackend::wakeup, this);
    if (!observeProperties()) {
        shutdown();
        return false;
    }
#ifdef VIDEOMAGIC_PLAYBACK_DIAGNOSTICS
    qInfo("VIDEOMAGIC_MPV_INIT ready");
#endif
    return true;
}

bool MpvPlaybackBackend::observeProperties()
{
    for (auto observer = m_propertyObservers.cbegin(); observer != m_propertyObservers.cend(); ++observer) {
        mpv_unobserve_property(m_handle, observer.key());
    }
    m_propertyObservers.clear();
    const struct {
        Property id;
        const char *name;
        mpv_format format;
    } properties[] = {
        {Position, "time-pos", MPV_FORMAT_DOUBLE},
        {Duration, "duration", MPV_FORMAT_DOUBLE},
        {Paused, "pause", MPV_FORMAT_FLAG},
        {EndReached, "eof-reached", MPV_FORMAT_FLAG},
        {Seeking, "seeking", MPV_FORMAT_FLAG}
    };
    for (const auto &property : properties) {
        const quint64 observerId = m_nextObserverId++;
        const int result = mpv_observe_property(m_handle, observerId, property.name, property.format);
        if (result < 0) {
            reportError(tr("订阅 libmpv 属性 %1").arg(QString::fromUtf8(property.name)), result);
            return false;
        }
        m_propertyObservers.insert(observerId, property.id);
    }
    return true;
}

void MpvPlaybackBackend::shutdown()
{
    saveSourceIndexCache();
    clearIndexedSourceFrame();
    if (!m_handle) {
        return;
    }
    mpv_set_wakeup_callback(m_handle, nullptr, nullptr);
    mpv_terminate_destroy(m_handle);
    m_handle = nullptr;
    m_imageTicket = 0;
    m_imageExpected = {};
    m_mediaLoaded = false;
    m_loadInProgress = false;
    m_pendingLoad.reset();
    m_pendingSeek.reset();
    m_pendingFrameStep.reset();
    m_requests.clear();
    m_propertyObservers.clear();
}

void MpvPlaybackBackend::loadVideo(const QString &path)
{
    saveSourceIndexCache();
    clearIndexedSourceFrame();
    m_sourceCacheVideo = QFileInfo(path).absoluteFilePath();
#ifdef VIDEOMAGIC_LIBMPV_INDEXED
    m_sourceCacheMedia = m_sourceCacheDirectory.isEmpty() ? QByteArray()
        : VideoMagicFiles::stableFileFingerprint(m_sourceCacheVideo);
#endif
    m_sourceCacheFingerprint.clear();
    m_sourceCacheStream = -1;
    m_sourceCacheSavedFrames = 0;
    m_sourceCacheAttempted = false;
    if (!m_handle) {
        emit mediaStatusChanged(PlaybackTypes::InvalidMedia);
        emit errorOccurred(PlaybackTypes::ResourceError, tr("libmpv 尚未初始化。"));
        return;
    }
    ++m_generation;
    ++m_controlSequence;
    m_pendingLoad = path;
    m_pendingSeek.reset();
    m_pendingFrameStep.reset();
    m_activeSeekRequestId = 0;
    m_mediaLoaded = false;
    m_wantsPlaying = false;
    m_isStopped = true;
    m_endReached = false;
    emit playbackStateChanged(PlaybackTypes::StoppedState);
    emit durationChanged(0);
    emit positionChanged(0);
    emit mediaStatusChanged(PlaybackTypes::LoadingMedia);
    startPendingLoad();
}

void MpvPlaybackBackend::startPendingLoad()
{
    if (!m_handle || m_loadInProgress || !m_pendingLoad) {
        return;
    }
    const QByteArray path = m_pendingLoad->toUtf8();
    m_pendingLoad.reset();
    m_loadingGeneration = m_generation;
    m_loadInProgress = true;
    setFlag("pause", true, tr("加载前暂停"));
    const char *arguments[] = {"loadfile", path.constData(), "replace", nullptr};
    if (sendCommand(arguments, tr("加载视频"), RequestKind::Load) == 0) {
        m_loadInProgress = false;
        emit mediaStatusChanged(PlaybackTypes::InvalidMedia);
    }
}

void MpvPlaybackBackend::play()
{
    clearIndexedSourceFrame();
    m_pendingFrameStep.reset();
    ++m_controlSequence;
    m_isStopped = false;
    m_wantsPlaying = true;
    if (m_endReached) {
        setPosition(0);
    }
    m_endReached = false;
    if (isCurrentMedia()) {
        emit mediaStatusChanged(PlaybackTypes::LoadedMedia);
        applyPlaybackState();
    }
}

void MpvPlaybackBackend::pause()
{
    ++m_controlSequence;
    m_isStopped = false;
    m_wantsPlaying = false;
    applyPlaybackState();
}

void MpvPlaybackBackend::stop()
{
    clearIndexedSourceFrame();
    m_pendingFrameStep.reset();
    ++m_controlSequence;
    m_isStopped = true;
    m_wantsPlaying = false;
    m_endReached = false;
    applyPlaybackState();
    setPosition(0);
    if (isCurrentMedia()) {
        emit mediaStatusChanged(PlaybackTypes::LoadedMedia);
        emit positionChanged(0);
        publishPlaybackState();
    }
}

bool MpvPlaybackBackend::stepFrame(int direction)
{
    if (!isCurrentMedia() || (direction != -1 && direction != 1)
        || m_pendingFrameStep) {
        return false;
    }
    clearIndexedSourceFrame();
    pause();
    m_endReached = false;
    m_pendingFrameStep = direction;
    submitPendingFrameStep();
    return true;
}

void MpvPlaybackBackend::submitPendingFrameStep()
{
    if (!isCurrentMedia() || !m_pendingFrameStep || m_pendingSeek
        || m_activeSeekRequestId != 0) {
        return;
    }
    int seeking = 1;
    if (mpv_get_property(m_handle, "seeking", MPV_FORMAT_FLAG, &seeking) < 0
        || seeking != 0) {
        return;
    }
    const int direction = *m_pendingFrameStep;
    m_pendingFrameStep.reset();
    const char *arguments[] = {
        direction > 0 ? "frame-step" : "frame-back-step", nullptr};
    sendCommand(arguments, tr("逐帧播放"), RequestKind::Control);
}

void MpvPlaybackBackend::setPosition(qint64 milliseconds)
{
    const qint64 boundedMilliseconds = std::clamp<qint64>(
        milliseconds, 0, std::numeric_limits<qint64>::max() / 1000);
    setPositionUs(boundedMilliseconds * 1000);
}

void MpvPlaybackBackend::setPositionUs(qint64 microseconds)
{
    clearIndexedSourceFrame();
    m_pendingFrameStep.reset();
    m_pendingSeek = std::max<qint64>(0, microseconds);
    m_endReached = false;
    // A seek away from the stopped position is a paused preview. While stopped,
    // position notifications are deliberately pinned to zero (including stop's own seek).
    if (m_isStopped && microseconds > 0) {
        pause();
    }
    if (isCurrentMedia()) {
        emit mediaStatusChanged(PlaybackTypes::LoadedMedia);
    }
    submitPendingSeek();
}

void MpvPlaybackBackend::submitPendingSeek()
{
    if (!isCurrentMedia() || !m_pendingSeek || m_activeSeekRequestId != 0) {
        return;
    }
    const qint64 targetUs = *m_pendingSeek;
    const QByteArray seconds = QByteArray::number(targetUs / 1000000)
        + '.' + QByteArray::number(targetUs % 1000000).rightJustified(6, '0');
    m_pendingSeek.reset();
    const char *arguments[] = {"seek", seconds.constData(), "absolute+exact", nullptr};
    m_activeSeekRequestId = sendCommand(arguments, tr("定位视频"), RequestKind::Seek);
}

QJsonObject MpvPlaybackBackend::confirmedSourceFrame() const
{
    return m_sourceFrameIdentity;
}

bool MpvPlaybackBackend::sourceFrameMatches(const QJsonObject &expected) const
{
#ifdef VIDEOMAGIC_LIBMPV_INDEXED
    int paused = 0;
    int seeking = 1;
    const bool matches = isCurrentMedia() && m_indexedPhase == 0
        && !m_pendingSeek && !m_pendingFrameStep && m_activeSeekRequestId == 0
        && expected.value(QStringLiteral("valid")).toBool()
        && expected.value(QStringLiteral("file-id")).toInteger(-1) == m_entryId
        && expected.value(QStringLiteral("request-id")).toInteger() > 0
        && expected.value(QStringLiteral("generation")).toInteger() > 0
        && expected.value(QStringLiteral("frame-id")).toInteger() > 0
        && expected.value(QStringLiteral("source-ordinal")).toInteger(-1) >= 0
        && expected.value(QStringLiteral("source-stream-index")).toInteger(-1) >= 0
        && expected == m_sourceFrameIdentity
        && mpv_get_property(m_handle, "pause", MPV_FORMAT_FLAG, &paused) >= 0 && paused
        && mpv_get_property(m_handle, "seeking", MPV_FORMAT_FLAG, &seeking) >= 0 && !seeking
        && indexedProperty("videomagic-frame-submission") == expected;
#ifdef VIDEOMAGIC_PLAYBACK_DIAGNOSTICS
    if (!matches && m_indexedPhase == 0 && !m_sourceFrameIdentity.isEmpty()) {
        qInfo().noquote() << "HOLD_TRACE_IDENTITY_MISMATCH phase=" << m_indexedPhase
            << "paused=" << paused << "seeking=" << seeking
            << "pending_seek=" << m_pendingSeek.has_value()
            << "pending_step=" << m_pendingFrameStep.has_value()
            << "seek_request=" << m_activeSeekRequestId
            << "expected=" << QString::fromUtf8(QJsonDocument(expected).toJson(QJsonDocument::Compact))
            << "confirmed=" << QString::fromUtf8(QJsonDocument(m_sourceFrameIdentity).toJson(QJsonDocument::Compact))
            << "submitted=" << QString::fromUtf8(QJsonDocument(
                indexedProperty("videomagic-frame-submission")).toJson(QJsonDocument::Compact));
    }
#endif
    return matches;
#else
    Q_UNUSED(expected);
    return false;
#endif
}

QSize MpvPlaybackBackend::sourceFramePixelSize() const
{
#ifdef VIDEOMAGIC_LIBMPV_INDEXED
    if (!isCurrentMedia()) return {};
    const QJsonObject decoded = indexedProperty("video-dec-params");
    const QSize pixels(decoded.value(QStringLiteral("w")).toInt(),
        decoded.value(QStringLiteral("h")).toInt());
    if (pixels.isEmpty()) return {};

    const auto matches = [pixels](const QJsonObject &params, bool allowUnspecifiedRatio = false) {
        const int width = pixels.width();
        const int height = pixels.height();
        const double pixelRatio = params.value(QStringLiteral("par")).toDouble(-1.0);
        const bool hasCrop = params.contains(QStringLiteral("crop-x"))
            || params.contains(QStringLiteral("crop-y"))
            || params.contains(QStringLiteral("crop-w"))
            || params.contains(QStringLiteral("crop-h"));
        return params.value(QStringLiteral("w")).toInt() == width
            && params.value(QStringLiteral("h")).toInt() == height
            && params.value(QStringLiteral("dw")).toInt() == width
            && params.value(QStringLiteral("dh")).toInt() == height
            && (pixelRatio == 1.0 || (allowUnspecifiedRatio && pixelRatio == 0.0))
            && params.value(QStringLiteral("rotate")).toInt(-1) == 0
            && (!hasCrop || (params.value(QStringLiteral("crop-x")).toInt(-1) == 0
                && params.value(QStringLiteral("crop-y")).toInt(-1) == 0
                && params.value(QStringLiteral("crop-w")).toInt() == width
                && params.value(QStringLiteral("crop-h")).toInt() == height));
    };
    if (matches(decoded, true) && matches(indexedProperty("video-params"))
        && matches(indexedProperty("video-out-params"))) return pixels;
#endif
    return {};
}

quint64 MpvPlaybackBackend::requestSourceFrameImage(const QJsonObject &expected)
{
    if (m_imageTicket || !sourceFrameMatches(expected)) {
        return 0;
    }
    const char *command[] = {"screenshot-raw", "video", "rgba", nullptr};
    const quint64 ticket = m_nextRequestId++;
    if (mpv_command_async(m_handle, ticket, command) < 0) {
        return 0;
    }
    m_imageTicket = ticket;
    m_imageRequestEpoch = m_imageEpoch;
    m_imageExpected = expected;
    return ticket;
}

void MpvPlaybackBackend::cancelSourceFrameImage()
{
    ++m_imageEpoch;
    if (m_handle && m_imageTicket) {
        mpv_abort_async_command(m_handle, m_imageTicket);
    }
}

bool MpvPlaybackBackend::isSourceFrameImagePending() const
{
    return m_imageTicket != 0;
}

void MpvPlaybackBackend::handleSourceFrameImageReply(quint64 ticket, int error, void *data)
{
    const auto *reply = static_cast<const mpv_event_command *>(data);
    QImage image;
    if (error >= 0 && reply && reply->result.format == MPV_FORMAT_NODE_MAP
        && reply->result.u.list) {
        qint64 width = 0;
        qint64 height = 0;
        qint64 stride = 0;
        bool rgba = false;
        const mpv_byte_array *bytes = nullptr;
        const mpv_node_list &fields = *reply->result.u.list;
        for (int itemIndex = 0; itemIndex < fields.num; ++itemIndex) {
            const char *name = fields.keys[itemIndex];
            const mpv_node &value = fields.values[itemIndex];
            if (value.format == MPV_FORMAT_INT64) {
                if (qstrcmp(name, "w") == 0) width = value.u.int64;
                if (qstrcmp(name, "h") == 0) height = value.u.int64;
                if (qstrcmp(name, "stride") == 0) stride = value.u.int64;
            } else if (qstrcmp(name, "format") == 0 && value.format == MPV_FORMAT_STRING) {
                rgba = qstrcmp(value.u.string, "rgba") == 0;
            } else if (qstrcmp(name, "data") == 0 && value.format == MPV_FORMAT_BYTE_ARRAY) {
                bytes = value.u.ba;
            }
        }
        if (rgba && bytes && bytes->data && width > 0 && height > 0
            && width <= std::numeric_limits<int>::max() / 4
            && height <= std::numeric_limits<int>::max()
            && stride >= width * 4 && stride <= std::numeric_limits<int>::max()
            && static_cast<quint64>(stride) * height <= bytes->size) {
            image = QImage(static_cast<const uchar *>(bytes->data),
                static_cast<int>(width), static_cast<int>(height),
                static_cast<qsizetype>(stride), QImage::Format_RGBA8888).copy();
        }
    }
    const QJsonObject expected = m_imageExpected;
    const QJsonObject after = indexedProperty("videomagic-frame-submission");
    const quint64 epoch = m_imageRequestEpoch;
#ifdef VIDEOMAGIC_PLAYBACK_TEST_PROBE
    emit sourceFrameImageCopied(ticket, !image.isNull());
#endif
    QMetaObject::invokeMethod(this, [this, ticket, epoch, image, expected, after, error]() {
        if (m_imageTicket != ticket) {
            return;
        }
        const bool accepted = epoch == m_imageEpoch && error >= 0 && !image.isNull()
            && after == expected && sourceFrameMatches(expected);
        m_imageTicket = 0;
        m_imageExpected = {};
        emit sourceFrameImageFinished(ticket, accepted ? image : QImage(), expected, after,
            accepted ? 0 : (error < 0 ? error : MPV_ERROR_GENERIC));
    }, Qt::QueuedConnection);
}

void MpvPlaybackBackend::clearIndexedSourceFrame()
{
    cancelSourceFrameImage();
    const bool hadLocation = m_indexedPhase != 0 || !m_sourceFrameIdentity.isEmpty();
    m_indexedPhase = 0;
    m_sourceFrameIdentity = {};
    m_pausedFrame = {};
    m_indexedBuildFrames = 0;
    m_indexedBuildProgressMs = 0;
    if (m_indexedTimer) {
        m_indexedTimer->stop();
    }
    if (hadLocation) {
        emit sourceFrameIdentityChanged({});
    }
}

void MpvPlaybackBackend::cancelIndexedSourceFrame()
{
    const bool pending = m_indexedPhase != 0;
    if (pending) {
        qInfo() << "INDEXED_LOCATION_CANCEL phase=" << m_indexedPhase
            << "file=" << m_indexedFile << "request=" << m_indexedRequest
            << "indexed_frames=" << m_indexedBuildFrames;
    }
    clearIndexedSourceFrame();
    if (pending && isCurrentMedia()) {
        double position = 0.0;
        if (mpv_get_property(m_handle, "time-pos", MPV_FORMAT_DOUBLE, &position) >= 0) {
            setPosition(millisecondsFromSeconds(position));
        }
    }
}

QJsonObject MpvPlaybackBackend::indexedProperty(const char *name) const
{
#ifdef VIDEOMAGIC_LIBMPV_INDEXED
    if (!m_handle) {
        return {};
    }
    mpv_node node{};
    if (mpv_get_property(m_handle, name, MPV_FORMAT_NODE, &node) < 0) {
        return {};
    }
    const auto convert = [](const auto &self, const mpv_node &value) -> QJsonValue {
        switch (value.format) {
        case MPV_FORMAT_FLAG: return value.u.flag != 0;
        case MPV_FORMAT_INT64: return static_cast<qint64>(value.u.int64);
        case MPV_FORMAT_DOUBLE: return value.u.double_;
        case MPV_FORMAT_STRING: return QString::fromUtf8(value.u.string);
        case MPV_FORMAT_NODE_MAP: {
            QJsonObject object;
            for (int itemIndex = 0; itemIndex < value.u.list->num; ++itemIndex) {
                object.insert(QString::fromUtf8(value.u.list->keys[itemIndex]),
                    self(self, value.u.list->values[itemIndex]));
            }
            return object;
        }
        default: return {};
        }
    };
    const QJsonObject result = convert(convert, node).toObject();
    mpv_free_node_contents(&node);
    return result;
#else
    Q_UNUSED(name);
    return {};
#endif
}

QJsonObject MpvPlaybackBackend::indexedCommand(const QStringList &arguments, int *error)
{
#ifdef VIDEOMAGIC_LIBMPV_INDEXED
    QList<QByteArray> encoded;
    for (const QString &argument : arguments) {
        encoded.append(argument.toUtf8());
    }
    QList<const char *> pointers;
    for (const QByteArray &argument : encoded) {
        pointers.append(argument.constData());
    }
    pointers.append(nullptr);
    mpv_node result{};
    *error = mpv_command_ret(m_handle, pointers.data(), &result);
    QJsonObject object;
    if (*error >= 0 && result.format == MPV_FORMAT_NODE_MAP) {
        for (int itemIndex = 0; itemIndex < result.u.list->num; ++itemIndex) {
            const mpv_node &value = result.u.list->values[itemIndex];
            if (value.format == MPV_FORMAT_INT64) {
                object.insert(QString::fromUtf8(result.u.list->keys[itemIndex]),
                    static_cast<qint64>(value.u.int64));
            }
        }
    }
    mpv_free_node_contents(&result);
    return object;
#else
    Q_UNUSED(arguments);
    *error = MPV_ERROR_COMMAND;
    return {};
#endif
}

bool MpvPlaybackBackend::locateIndexedSourceFrame(qint64 ordinal)
{
    return ordinal >= 0 && beginIndexedSourceFrame(ordinal);
}

bool MpvPlaybackBackend::locatePausedSourceFrame()
{
    return beginIndexedSourceFrame(-1);
}

bool MpvPlaybackBackend::beginIndexedSourceFrame(qint64 ordinal)
{
#ifdef VIDEOMAGIC_LIBMPV_INDEXED
    if (!isCurrentMedia() || ordinal < -1
        || (ordinal < 0 && (m_wantsPlaying || m_pendingSeek || m_pendingFrameStep
            || m_activeSeekRequestId != 0))) {
        return false;
    }
    const QJsonObject video = indexedProperty("current-tracks/video");
    const qint64 stream = video.value(QStringLiteral("ff-index")).toInteger(-1);
    if (stream < 0) {
        return false;
    }
    clearIndexedSourceFrame();
    m_pendingSeek.reset();
    m_pendingFrameStep.reset();
    pause();
    m_indexedFile = m_entryId;
    m_indexedGeneration = m_generation;
    m_indexedOrdinal = ordinal;
    m_indexedStream = stream;
    m_indexedRequest = m_nextRequestId++;
    qInfo() << "INDEXED_LOCATION_REQUEST file=" << m_indexedFile
        << "stream=" << stream << "ordinal=" << ordinal << "request=" << m_indexedRequest;
    m_indexedPhase = 1;
    m_indexedClock.restart();
    m_indexedTimer->start();
    return true;
#else
    Q_UNUSED(ordinal);
    return false;
#endif
}

QByteArray MpvPlaybackBackend::sourceIndexCacheFingerprint() const
{
#ifdef VIDEOMAGIC_LIBMPV_INDEXED
    const QByteArray media = VideoMagicFiles::stableFileFingerprint(m_sourceCacheVideo);
    if (media.size() != 32 || media != m_sourceCacheMedia
        || m_sourceCacheEngine.size() != 32 || m_sourceCacheStream < 0) return {};
    QByteArray binding;
    QDataStream output(&binding, QIODevice::WriteOnly);
    output.setVersion(QDataStream::Qt_6_0);
    output << QStringLiteral("videomagic-source-index-v1") << media << m_sourceCacheEngine
        << m_sourceCacheStream;
    return QCryptographicHash::hash(binding, QCryptographicHash::Sha256);
#else
    return {};
#endif
}

QString MpvPlaybackBackend::sourceIndexCachePath() const
{
#ifdef VIDEOMAGIC_LIBMPV_INDEXED
    if (m_sourceCacheDirectory.isEmpty() || m_sourceCacheStream < 0) return {};
    const QByteArray key = QFileInfo(m_sourceCacheVideo).absoluteFilePath().toCaseFolded().toUtf8()
        + ':' + QByteArray::number(m_sourceCacheStream);
    return QDir(m_sourceCacheDirectory).filePath(QString::fromLatin1(
        QCryptographicHash::hash(key, QCryptographicHash::Sha256).toHex()) + QStringLiteral(".vmsi"));
#else
    return {};
#endif
}

QByteArray MpvPlaybackBackend::readSourceIndexCache() const
{
#ifdef VIDEOMAGIC_LIBMPV_INDEXED
    if (m_sourceCacheFingerprint.size() != 32) return {};
    QFile file(sourceIndexCachePath());
    if (!file.open(QIODevice::ReadOnly) || file.size() < 124 || file.size() > kSourceCacheMaximumBytes) return {};
    const QByteArray bytes = file.readAll();
    const QByteArray body = bytes.first(bytes.size() - 32);
    if (QCryptographicHash::hash(body, QCryptographicHash::Sha256) != bytes.last(32)) return {};
    QDataStream input(body);
    input.setVersion(QDataStream::Qt_6_0);
    quint32 magic = 0;
    quint32 version = 0;
    quint32 size = 0;
    QByteArray fingerprint(32, Qt::Uninitialized);
    input >> magic >> version;
    if (input.readRawData(fingerprint.data(), 32) != 32) return {};
    input >> size;
    if (input.status() != QDataStream::Ok || magic != 0x564d5349 || version != 1
        || fingerprint != m_sourceCacheFingerprint || size < 48
        || body.size() != 44 + qint64(size)) return {};
    const QByteArray payload = body.sliced(44);
    const quint32 count = qFromBigEndian<quint32>(payload.constData() + 8);
    if (!payload.startsWith("VMPSIDX1") || count == 0 || count > 1000000
        || payload.size() != 24 + qint64(count) * 24) return {};
    return payload;
#else
    return {};
#endif
}

bool MpvPlaybackBackend::restoreSourceIndexCache(const QJsonObject &index)
{
#ifdef VIDEOMAGIC_LIBMPV_INDEXED
    if (index.value(QStringLiteral("persistence-version")).toInt() != 1) return false;
    if (m_sourceCacheStream != m_indexedStream) {
        m_sourceCacheStream = m_indexedStream;
        m_sourceCacheAttempted = false;
        m_sourceCacheSavedFrames = 0;
    }
    if (m_sourceCacheAttempted) return false;
    m_sourceCacheAttempted = true;
    m_sourceCacheFingerprint = sourceIndexCacheFingerprint();
    if (m_sourceCacheDirectory.isEmpty() || m_sourceCacheFingerprint.size() != 32) return false;
    const QByteArray payload = readSourceIndexCache();
    if (payload.isEmpty() || sourceIndexCacheFingerprint() != m_sourceCacheFingerprint) return false;
    int error = 0;
    const QJsonObject restored = indexedCommand({QStringLiteral("videomagic-import-source-index"),
        QString::number(m_indexedFile), QString::number(m_indexedStream),
        QString::fromLatin1(payload.toBase64())}, &error);
    if (error < 0 || restored.value(QStringLiteral("file-id")).toInteger(-1) != m_indexedFile
        || restored.value(QStringLiteral("source-stream-index")).toInteger(-1) != m_indexedStream
        || restored.value(QStringLiteral("frames")).toInteger() <= 0) {
        QFile::remove(sourceIndexCachePath());
        qInfo() << "SOURCE_INDEX_CACHE_REJECTED file=" << m_sourceCacheVideo;
        return false;
    }
    m_sourceCacheSavedFrames = restored.value(QStringLiteral("frames")).toInteger();
    qInfo() << "SOURCE_INDEX_CACHE_HIT frames=" << m_sourceCacheSavedFrames << "file=" << m_sourceCacheVideo;
    emit sourceFrameIndexProgress(m_sourceCacheSavedFrames);
    return true;
#else
    Q_UNUSED(index);
    return false;
#endif
}

void MpvPlaybackBackend::saveSourceIndexCache()
{
#ifdef VIDEOMAGIC_LIBMPV_INDEXED
    if (!m_handle || !isCurrentMedia() || m_sourceCacheDirectory.isEmpty()
        || m_sourceCacheFingerprint.size() != 32) return;
    const QJsonObject index = indexedProperty("videomagic-source-index");
    const qint64 frames = index.value(QStringLiteral("frames")).toInteger();
    if (!index.value(QStringLiteral("valid")).toBool()
        || index.value(QStringLiteral("building")).toBool()
        || index.value(QStringLiteral("persistence-version")).toInt() != 1
        || index.value(QStringLiteral("file-id")).toInteger(-1) != m_entryId
        || index.value(QStringLiteral("source-stream-index")).toInteger(-1) != m_sourceCacheStream
        || frames <= m_sourceCacheSavedFrames || frames > 1000000
        || sourceIndexCacheFingerprint() != m_sourceCacheFingerprint) return;
    if (!QDir().mkpath(m_sourceCacheDirectory)) return;
    QLockFile lock(sourceIndexCachePath() + QStringLiteral(".lock"));
    if (!lock.tryLock(0)) return;
    const QByteArray existing = readSourceIndexCache();
    if (!existing.isEmpty() && qFromBigEndian<quint32>(existing.constData() + 8) >= frames) {
        m_sourceCacheSavedFrames = frames;
        return;
    }
    const QByteArray fileId = QByteArray::number(m_entryId);
    const QByteArray stream = QByteArray::number(m_sourceCacheStream);
    const char *arguments[] = {"videomagic-export-source-index", fileId.constData(), stream.constData(), nullptr};
    mpv_node result{};
    const int error = mpv_command_ret(m_handle, arguments, &result);
    QByteArray payload;
    if (error >= 0 && result.format == MPV_FORMAT_BYTE_ARRAY && result.u.ba
        && result.u.ba->size == size_t(24 + frames * 24)) {
        payload = QByteArray(static_cast<const char *>(result.u.ba->data), qsizetype(result.u.ba->size));
    }
    mpv_free_node_contents(&result);
    if (payload.isEmpty() || sourceIndexCacheFingerprint() != m_sourceCacheFingerprint) return;
    QByteArray body;
    QDataStream output(&body, QIODevice::WriteOnly);
    output.setVersion(QDataStream::Qt_6_0);
    output << quint32(0x564d5349) << quint32(1);
    output.writeRawData(m_sourceCacheFingerprint.constData(), 32);
    output << quint32(payload.size());
    output.writeRawData(payload.constData(), payload.size());
    body.append(QCryptographicHash::hash(body, QCryptographicHash::Sha256));
    if (output.status() != QDataStream::Ok) return;
    QSaveFile file(sourceIndexCachePath());
    if (!file.open(QIODevice::WriteOnly) || file.write(body) != body.size() || !file.commit()) return;
    m_sourceCacheSavedFrames = frames;
    qInfo() << "SOURCE_INDEX_CACHE_STORED frames=" << frames << "file=" << m_sourceCacheVideo;
    const QFileInfoList entries = QDir(m_sourceCacheDirectory).entryInfoList(
        {QStringLiteral("*.vmsi")}, QDir::Files, QDir::Time);
    qint64 bytes = 0;
    int kept = 0;
    for (const QFileInfo &entry : entries) {
        if (++kept > 64 || bytes + entry.size() > 64 * 1024 * 1024) QFile::remove(entry.absoluteFilePath());
        else bytes += entry.size();
    }
#endif
}

bool MpvPlaybackBackend::indexedBuildStalled(qint64 frames, qint64 elapsedMs)
{
    if (frames > m_indexedBuildFrames) {
        m_indexedBuildFrames = frames;
        m_indexedBuildProgressMs = elapsedMs;
    }
    return elapsedMs - m_indexedBuildProgressMs > 120000;
}

void MpvPlaybackBackend::pollIndexedSourceFrame()
{
#ifdef VIDEOMAGIC_LIBMPV_INDEXED
    if (!isCurrentMedia() || m_generation != m_indexedGeneration || m_entryId != m_indexedFile) {
        clearIndexedSourceFrame();
        return;
    }
    const auto fail = [this](const QString &message) {
        qWarning().noquote() << "INDEXED_LOCATION_FAILED phase=" << m_indexedPhase
            << "file=" << m_indexedFile << "stream=" << m_indexedStream
            << "ordinal=" << m_indexedOrdinal << "request=" << m_indexedRequest
            << "message=" << message;
        cancelIndexedSourceFrame();
        emit sourceFrameLocationFailed(message);
    };
    if (m_indexedPhase != 0 && m_indexedPhase != 2 && m_indexedClock.elapsed() > 15000) {
        fail(tr("源帧定位超时"));
        return;
    }
    const QJsonObject cacheState = indexedProperty("videomagic-source-index");
    if (cacheState.value(QStringLiteral("cache-rejected")).toBool() && m_sourceCacheSavedFrames > 0) {
        QFile::remove(sourceIndexCachePath());
        m_sourceCacheSavedFrames = 0;
        qInfo() << "SOURCE_INDEX_CACHE_REBUILD file=" << m_sourceCacheVideo;
        m_indexedPhase = 1;
        m_indexedClock.restart();
    }
    if (m_indexedPhase == 1) {
        const QJsonObject index = indexedProperty("videomagic-source-index");
        const bool yielded = index.value(QStringLiteral("progressive")).toBool()
            && index.value(QStringLiteral("valid")).toBool()
            && (index.value(QStringLiteral("yielded")).toBool()
                || index.value(QStringLiteral("building")).toBool())
            && index.value(QStringLiteral("file-id")).toInteger(-1) == m_indexedFile
            && index.value(QStringLiteral("source-stream-index")).toInteger(-1) == m_indexedStream;
        int paused = 0;
        int idle = 0;
        int seeking = 1;
        if (mpv_get_property(m_handle, "pause", MPV_FORMAT_FLAG, &paused) < 0
            || mpv_get_property(m_handle, "core-idle", MPV_FORMAT_FLAG, &idle) < 0
            || mpv_get_property(m_handle, "seeking", MPV_FORMAT_FLAG, &seeking) < 0
            || !paused || (!yielded && (!idle || seeking)) || m_activeSeekRequestId != 0) {
            return;
        }
        if (m_indexedOrdinal < 0 && m_pausedFrame.isEmpty()) {
            const QJsonObject captured = indexedProperty("videomagic-paused-frame");
            if (captured.isEmpty()) {
                return;
            }
            if (captured.value(QStringLiteral("file-id")).toInteger(-1) != m_indexedFile
                || captured.value(QStringLiteral("source-stream-index")).toInteger(-1) != m_indexedStream
                || captured.value(QStringLiteral("packet-pos")).toInteger(-1) < 0
                || !captured.value(QStringLiteral("media-pts")).isDouble()
                || !std::isfinite(captured.value(QStringLiteral("media-pts")).toDouble())) {
                fail(tr("无法确认暂停画面的源帧"));
                return;
            }
            m_pausedFrame = captured;
            qInfo().noquote() << "INDEXED_PAUSE_CAPTURED"
                << QString::fromUtf8(QJsonDocument(captured).toJson(QJsonDocument::Compact));
        }
            if (restoreSourceIndexCache(index)) {
                m_indexedClock.restart();
                return;
            }
        const bool progressive = index.value(QStringLiteral("progressive")).toBool();
        const bool complete = index.value(QStringLiteral("complete")).toBool();
        bool ready = index.value(QStringLiteral("valid")).toBool()
            && !index.value(QStringLiteral("building")).toBool()
            && (complete || progressive)
            && index.value(QStringLiteral("file-id")).toInteger(-1) == m_indexedFile
            && index.value(QStringLiteral("source-stream-index")).toInteger(-1) == m_indexedStream;
        int error = 0;
        if (ready && m_indexedOrdinal < 0) {
            const QJsonObject resolved = indexedCommand({QStringLiteral("videomagic-find-indexed-frame"),
                QString::number(m_indexedFile), QString::number(m_indexedStream),
                QString::number(m_pausedFrame.value(QStringLiteral("packet-pos")).toInteger(-1)),
                QString::number(m_pausedFrame.value(QStringLiteral("media-pts")).toDouble(), 'g', 17)}, &error);
            if (error >= 0
                && resolved.value(QStringLiteral("file-id")).toInteger(-1) == m_indexedFile
                && resolved.value(QStringLiteral("source-stream-index")).toInteger(-1) == m_indexedStream
                && resolved.value(QStringLiteral("source-ordinal")).toInteger(-1) >= 0) {
                m_indexedOrdinal = resolved.value(QStringLiteral("source-ordinal")).toInteger();
            } else if (complete) {
                fail(tr("暂停画面无法唯一匹配源帧索引"));
                return;
            } else {
                ready = false;
            }
        }
        if (ready && m_indexedOrdinal >= index.value(QStringLiteral("frames")).toInteger()) {
            if (complete) {
                fail(tr("源帧超出索引范围"));
                return;
            }
            ready = false;
        }
        if (!ready) {
            QStringList arguments{progressive ? QStringLiteral("videomagic-extend-source-index")
                                             : QStringLiteral("videomagic-build-source-index"),
                QString::number(m_indexedFile), QString::number(m_indexedStream)};
            if (progressive) {
                arguments.append(QString::number(m_indexedOrdinal));
                arguments.append(QString::number(m_pausedFrame.value(QStringLiteral("packet-pos")).toInteger(-1)));
                arguments.append(QString::number(m_pausedFrame.value(QStringLiteral("media-pts")).toDouble(), 'g', 17));
            }
            const QJsonObject accepted = indexedCommand(arguments, &error);
            if (error < 0 || accepted.value(QStringLiteral("file-id")).toInteger(-1) != m_indexedFile
                || accepted.value(QStringLiteral("source-stream-index")).toInteger(-1) != m_indexedStream) {
                fail(tr("源帧索引请求被拒绝"));
                return;
            }
            m_indexedPhase = 2;
            m_indexedBuildFrames = 0;
            m_indexedBuildProgressMs = 0;
        } else {
            const QJsonObject accepted = indexedCommand({QStringLiteral("videomagic-seek-indexed-bound"),
                QString::number(m_indexedRequest), QString::number(m_indexedOrdinal),
                QString::number(m_indexedFile), QString::number(m_indexedStream)}, &error);
            if (error < 0 || accepted.value(QStringLiteral("file-id")).toInteger(-1) != m_indexedFile
                || accepted.value(QStringLiteral("request-id")).toInteger(-1) != static_cast<qint64>(m_indexedRequest)) {
                fail(tr("源帧定位请求被拒绝"));
                return;
            }
            m_indexedPhase = 3;
        }
        m_indexedClock.restart();
        return;
    }
    if (m_indexedPhase == 2) {
        const QJsonObject index = indexedProperty("videomagic-source-index");
        if (!index.value(QStringLiteral("valid")).toBool()
            || index.value(QStringLiteral("file-id")).toInteger(-1) != m_indexedFile
            || index.value(QStringLiteral("source-stream-index")).toInteger(-1) != m_indexedStream
            || (!index.value(QStringLiteral("building")).toBool()
                && !index.value(QStringLiteral("complete")).toBool()
                && !(index.value(QStringLiteral("progressive")).toBool()
                    && index.value(QStringLiteral("frames")).toInteger() > 0))) {
            qWarning().noquote() << "VIDEOMAGIC_MPV_INDEX_INVALID"
                << "file=" << m_indexedFile << "stream=" << m_indexedStream
                << QString::fromUtf8(QJsonDocument(index).toJson(QJsonDocument::Compact));
            fail(tr("源帧索引已失效"));
            return;
        }
        if (index.value(QStringLiteral("complete")).toBool()
            || (index.value(QStringLiteral("progressive")).toBool()
                && !index.value(QStringLiteral("building")).toBool())) {
            saveSourceIndexCache();
            qInfo() << "INDEXED_BUILD_AVAILABLE file=" << m_indexedFile
                << "complete=" << index.value(QStringLiteral("complete")).toBool()
                << "frames=" << index.value(QStringLiteral("frames")).toInteger();
            emit sourceFrameIndexProgress(index.value(QStringLiteral("frames")).toInteger());
            m_indexedPhase = 1;
            m_indexedClock.restart();
        } else {
            const qint64 frames = index.value(QStringLiteral("frames")).toInteger();
            const bool advanced = frames > m_indexedBuildFrames;
            const qint64 previousProgressMs = m_indexedBuildProgressMs;
            if (indexedBuildStalled(frames, m_indexedClock.elapsed())) {
                fail(tr("源帧索引已连续120秒没有进展"));
                return;
            }
            if (advanced) {
                if (previousProgressMs == 0
                    || m_indexedBuildProgressMs / 10000 != previousProgressMs / 10000) {
                    qInfo() << "INDEXED_BUILD_PROGRESS file=" << m_indexedFile
                        << "frames=" << frames << "elapsed_ms=" << m_indexedBuildProgressMs;
                }
                emit sourceFrameIndexProgress(frames);
            }
        }
        return;
    }
    const QJsonObject snapshot = indexedProperty("videomagic-frame-submission");
    int paused = 0;
    int seeking = 1;
    const bool valid = snapshot.value(QStringLiteral("valid")).toBool()
        && snapshot.value(QStringLiteral("file-id")).toInteger(-1) == m_indexedFile
        && snapshot.value(QStringLiteral("request-id")).toInteger(-1) == static_cast<qint64>(m_indexedRequest)
        && snapshot.value(QStringLiteral("source-ordinal")).toInteger(-1) == m_indexedOrdinal
        && snapshot.value(QStringLiteral("source-stream-index")).toInteger(-1) == m_indexedStream
        && snapshot.value(QStringLiteral("generation")).toInteger() > 0
        && snapshot.value(QStringLiteral("frame-id")).toInteger() > 0
        && mpv_get_property(m_handle, "pause", MPV_FORMAT_FLAG, &paused) >= 0 && paused
        && mpv_get_property(m_handle, "seeking", MPV_FORMAT_FLAG, &seeking) >= 0 && !seeking;
    if (m_indexedPhase == 3 && valid) {
        m_indexedPhase = 0;
        m_endReached = false;
        m_sourceFrameIdentity = snapshot;
        qInfo().noquote() << "INDEXED_LOCATION_CONFIRMED"
            << QString::fromUtf8(QJsonDocument(snapshot).toJson(QJsonDocument::Compact));
        emit sourceFrameIdentityChanged(snapshot);
    } else if (m_indexedPhase == 0 && (!valid || snapshot != m_sourceFrameIdentity)) {
#ifdef VIDEOMAGIC_PLAYBACK_DIAGNOSTICS
        qInfo().noquote() << "HOLD_TRACE_IDENTITY_INVALIDATED paused=" << paused
            << "seeking=" << seeking << "valid=" << valid
            << "request=" << m_indexedRequest << "ordinal=" << m_indexedOrdinal
            << "confirmed=" << QString::fromUtf8(QJsonDocument(m_sourceFrameIdentity).toJson(QJsonDocument::Compact))
            << "submitted=" << QString::fromUtf8(QJsonDocument(snapshot).toJson(QJsonDocument::Compact));
#endif
        clearIndexedSourceFrame();
    }
#endif
}

void MpvPlaybackBackend::setVolume(int volume)
{
    if (!m_handle) {
        return;
    }
    double value = std::clamp(volume, 0, 100);
    const quint64 requestId = m_nextRequestId++;
    m_requests.insert(requestId, {RequestKind::Setting, m_generation, m_controlSequence, tr("设置音量")});
    const int result = mpv_set_property_async(m_handle, requestId, "volume", MPV_FORMAT_DOUBLE, &value);
    if (result < 0) {
        handleReply(requestId, result);
    }
}

void MpvPlaybackBackend::setMuted(bool muted)
{
    setFlag("mute", muted, tr("设置静音"));
}

void MpvPlaybackBackend::applyPlaybackState()
{
    if (isCurrentMedia()) {
        setFlag("pause", !m_wantsPlaying, tr("设置播放状态"), RequestKind::Control);
    }
}

void MpvPlaybackBackend::publishPlaybackState()
{
    if (!isCurrentMedia()) {
        return;
    }
    const bool indexedLocation = m_indexedPhase != 0 || !m_sourceFrameIdentity.isEmpty();
    if (indexedLocation && !m_isPaused) {
        return;
    }
    emit playbackStateChanged(m_isStopped || (m_endReached && !indexedLocation)
        ? PlaybackTypes::StoppedState
        : (m_isPaused ? PlaybackTypes::PausedState : PlaybackTypes::PlayingState));
}

void MpvPlaybackBackend::setFlag(const char *name, bool value, const QString &action,
                               RequestKind kind)
{
    if (!m_handle) {
        return;
    }
    int flag = value ? 1 : 0;
    const quint64 requestId = m_nextRequestId++;
    m_requests.insert(requestId, {kind, m_generation, m_controlSequence, action});
    const int result = mpv_set_property_async(m_handle, requestId, name, MPV_FORMAT_FLAG, &flag);
    if (result < 0) {
        handleReply(requestId, result);
    }
}

quint64 MpvPlaybackBackend::sendCommand(const char **arguments, const QString &action,
                                      RequestKind kind)
{
    const quint64 requestId = m_nextRequestId++;
    m_requests.insert(requestId, {kind, m_generation, m_controlSequence, action});
    const int result = mpv_command_async(m_handle, requestId, arguments);
    if (result < 0) {
        m_requests.remove(requestId);
        reportError(action, result);
        return 0;
    }
    return requestId;
}

void MpvPlaybackBackend::handleReply(quint64 requestId, int error)
{
    const auto iterator = m_requests.find(requestId);
    if (iterator == m_requests.end()) {
        return;
    }
    const Request request = iterator.value();
    m_requests.erase(iterator);
    const bool activeTimeSeek = requestId == m_activeSeekRequestId;
    if (activeTimeSeek) {
        m_activeSeekRequestId = 0;
    }
    if (request.kind == RequestKind::Load && error < 0
        && m_loadInProgress && request.generation == m_loadingGeneration) {
        m_loadInProgress = false;
        if (request.generation == m_generation) {
            emit mediaStatusChanged(PlaybackTypes::InvalidMedia);
        }
        startPendingLoad();
    }
    if (request.generation != m_generation
        || (request.kind == RequestKind::Control
            && request.controlSequence != m_controlSequence)) {
        return;
    }
    if (error < 0) {
        reportError(request.action, error);
    }
    if (request.kind == RequestKind::Control && error >= 0) {
        publishPlaybackState();
    }
    if (request.kind == RequestKind::Seek) {
        if (error < 0) {
            m_pendingFrameStep.reset();
        }
        submitPendingSeek();
        submitPendingFrameStep();
        if (activeTimeSeek && error >= 0 && isCurrentMedia() && m_activeSeekRequestId == 0
            && !m_pendingSeek) {
            emit timeSeekCommandsDrained();
        }
    }
}

bool MpvPlaybackBackend::isCurrentMedia() const
{
    return m_handle && m_mediaLoaded && m_entryGeneration == m_generation
        && !m_loadInProgress && !m_pendingLoad;
}

qint64 MpvPlaybackBackend::millisecondsFromSeconds(double seconds)
{
    if (!std::isfinite(seconds) || seconds < 0.0) {
        return 0;
    }
    const double milliseconds = seconds * 1000.0;
    if (milliseconds >= static_cast<double>(std::numeric_limits<qint64>::max())) {
        return std::numeric_limits<qint64>::max();
    }
    return static_cast<qint64>(std::llround(milliseconds));
}

void MpvPlaybackBackend::handleProperty(quint64 propertyId, const mpv_event_property &property)
{
    const auto observer = m_propertyObservers.constFind(propertyId);
    if (observer == m_propertyObservers.cend() || !property.data || !isCurrentMedia()) {
        return;
    }
    const Property observedProperty = observer.value();
    if (observedProperty == Seeking && property.format == MPV_FORMAT_FLAG) {
        if (*static_cast<int *>(property.data) == 0) {
            submitPendingFrameStep();
        }
    } else if (observedProperty == Position && property.format == MPV_FORMAT_DOUBLE) {
        emit positionChanged(m_isStopped ? 0 : millisecondsFromSeconds(*static_cast<double *>(property.data)));
    } else if (observedProperty == Duration && property.format == MPV_FORMAT_DOUBLE) {
        emit durationChanged(millisecondsFromSeconds(*static_cast<double *>(property.data)));
    } else if (observedProperty == Paused && property.format == MPV_FORMAT_FLAG) {
        m_isPaused = *static_cast<int *>(property.data) != 0;
        publishPlaybackState();
    } else if (observedProperty == EndReached && property.format == MPV_FORMAT_FLAG) {
        m_endReached = *static_cast<int *>(property.data) != 0;
        if (m_endReached && !m_isStopped
            && m_indexedPhase == 0 && m_sourceFrameIdentity.isEmpty()) {
            emit mediaStatusChanged(PlaybackTypes::EndOfMedia);
            publishPlaybackState();
        }
    }
}

void MpvPlaybackBackend::wakeup(void *context)
{
    auto *backend = static_cast<MpvPlaybackBackend *>(context);
    if (backend->m_dispatchQueued.exchange(true)) {
        return;
    }
    QMetaObject::invokeMethod(backend, [backend]() { backend->processEvents(); }, Qt::QueuedConnection);
}

void MpvPlaybackBackend::processEvents()
{
    m_dispatchQueued.store(false);
    if (!m_handle) {
        return;
    }
    while (const mpv_event *event = mpv_wait_event(m_handle, 0.0)) {
        if (event->event_id == MPV_EVENT_NONE) {
            break;
        }
        switch (event->event_id) {
        case MPV_EVENT_LOG_MESSAGE:
            if (event->data) {
                const auto *message = static_cast<const mpv_event_log_message *>(event->data);
                qWarning().noquote() << "MPV_MESSAGE prefix=" << QString::fromUtf8(message->prefix)
                    << "level=" << QString::fromUtf8(message->level)
                    << "text=" << QString::fromUtf8(message->text).trimmed();
            }
            break;
        case MPV_EVENT_START_FILE:
            if (m_loadInProgress && event->data) {
                m_entryId = static_cast<mpv_event_start_file *>(event->data)->playlist_entry_id;
                m_entryGeneration = m_loadingGeneration;
            }
            break;
        case MPV_EVENT_FILE_LOADED:
            if (m_loadInProgress) {
                m_loadInProgress = false;
                if (m_loadingGeneration == m_generation && !m_pendingLoad) {
                    if (!observeProperties()) {
                        emit mediaStatusChanged(PlaybackTypes::InvalidMedia);
                        break;
                    }
                    m_mediaLoaded = true;
                    double duration = 0.0;
                    int paused = 1;
                    mpv_get_property(m_handle, "duration", MPV_FORMAT_DOUBLE, &duration);
                    mpv_get_property(m_handle, "pause", MPV_FORMAT_FLAG, &paused);
                    m_isPaused = paused != 0;
                    emit durationChanged(millisecondsFromSeconds(duration));
                    emit mediaStatusChanged(PlaybackTypes::LoadedMedia);
                    applyPlaybackState();
                    publishPlaybackState();
                    submitPendingSeek();
                }
                startPendingLoad();
            }
            break;
        case MPV_EVENT_END_FILE: {
            const auto *end = static_cast<mpv_event_end_file *>(event->data);
            if (!end || end->playlist_entry_id != m_entryId) {
                break;
            }
            if (m_loadInProgress && m_entryGeneration == m_loadingGeneration) {
                m_loadInProgress = false;
                if (m_loadingGeneration == m_generation && !m_pendingLoad) {
                    emit mediaStatusChanged(PlaybackTypes::InvalidMedia);
                    reportError(tr("加载视频"), end->error < 0 ? end->error : MPV_ERROR_LOADING_FAILED);
                }
                startPendingLoad();
            } else if (isCurrentMedia()) {
                if (end->reason == MPV_END_FILE_REASON_EOF) {
                    m_endReached = true;
                    if (m_indexedPhase == 0 && m_sourceFrameIdentity.isEmpty()) {
                        emit mediaStatusChanged(PlaybackTypes::EndOfMedia);
                    }
                    publishPlaybackState();
                } else if (end->reason == MPV_END_FILE_REASON_ERROR) {
                    m_mediaLoaded = false;
                    emit playbackStateChanged(PlaybackTypes::StoppedState);
                    emit mediaStatusChanged(PlaybackTypes::InvalidMedia);
                    reportError(tr("播放视频"), end->error);
                } else if (end->reason == MPV_END_FILE_REASON_STOP
                           || end->reason == MPV_END_FILE_REASON_QUIT) {
                    m_mediaLoaded = false;
                    emit playbackStateChanged(PlaybackTypes::StoppedState);
                    emit mediaStatusChanged(PlaybackTypes::NoMedia);
                }
            }
            break;
        }
        case MPV_EVENT_PROPERTY_CHANGE:
            if (event->data) {
                handleProperty(event->reply_userdata, *static_cast<mpv_event_property *>(event->data));
            }
            break;
        case MPV_EVENT_COMMAND_REPLY:
            if (m_imageTicket && event->reply_userdata == m_imageTicket) {
                handleSourceFrameImageReply(event->reply_userdata, event->error, event->data);
                break;
            }
            [[fallthrough]];
        case MPV_EVENT_SET_PROPERTY_REPLY:
            handleReply(event->reply_userdata, event->error);
            break;
        case MPV_EVENT_QUEUE_OVERFLOW:
            emit errorOccurred(PlaybackTypes::ResourceError, tr("libmpv 事件队列溢出，状态无法可靠确认。"));
            break;
        case MPV_EVENT_SHUTDOWN:
            m_mediaLoaded = false;
            emit playbackStateChanged(PlaybackTypes::StoppedState);
            emit mediaStatusChanged(PlaybackTypes::NoMedia);
            break;
        default:
            break;
        }
    }
}

void MpvPlaybackBackend::reportError(const QString &action, int error)
{
    emit errorOccurred(PlaybackTypes::ResourceError,
                       tr("%1失败：%2").arg(action, QString::fromUtf8(mpv_error_string(error))));
}
