#include "frame/FrameIndexService.h"
#include "media/LocalFileFingerprint.h"

#include <QBuffer>
#include <QCryptographicHash>
#include <QDataStream>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QProcess>
#include <QStringList>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTimer>
#include <QtGlobal>

#include <cmath>
#include <limits>
#include <utility>

namespace
{
constexpr qint64 kInvalidTimestamp = std::numeric_limits<qint64>::min();
constexpr quint32 kCacheMagic = 0x564d4649;
constexpr quint32 kCacheVersion = 1;
constexpr quint32 kCacheMaximumFrames = 1000000;
constexpr qint64 kCacheHeaderBytes = 68;

using VideoMagicFiles::stableFileFingerprint;

QString processErrorText(const QByteArray &standardError,
                         const QString &fallback)
{
    const QString errorText = QString::fromUtf8(standardError).trimmed();
    return errorText.isEmpty() ? fallback : errorText;
}

bool parseCompactLine(const QByteArray &line,
                      QByteArray *section,
                      QHash<QByteArray, QByteArray> *values,
                      QString *errorMessage)
{
    const QList<QByteArray> parts = line.split('|');
    if (parts.isEmpty() || parts.first().isEmpty()) {
        *errorMessage = QObject::tr("ffprobe compact 输出包含无效的空段。");
        return false;
    }

    *section = parts.first();
    values->clear();

    for (qsizetype index = 1; index < parts.size(); ++index) {
        const QByteArray &part = parts.at(index);
        if (part.isEmpty()) {
            continue;
        }

        const qsizetype separatorIndex = part.indexOf('=');
        if (separatorIndex < 0
            && *section == "program"
            && part == "stream") {
            section->append("/stream");
            continue;
        }
        if (separatorIndex <= 0) {
            *errorMessage = QObject::tr("ffprobe compact 字段格式无效：%1")
                                .arg(QString::fromUtf8(part));
            return false;
        }

        values->insert(part.first(separatorIndex),
                       part.sliced(separatorIndex + 1));
    }

    return true;
}

bool parseOptionalInteger(const QHash<QByteArray, QByteArray> &values,
                          const QByteArray &key,
                          qint64 *number,
                          bool *hasValue)
{
    const auto valueIterator = values.constFind(key);
    if (valueIterator == values.cend()
        || valueIterator.value().isEmpty()
        || valueIterator.value() == "N/A") {
        *hasValue = false;
        return true;
    }

    bool isValid = false;
    const qint64 parsedNumber = QString::fromLatin1(valueIterator.value())
                                    .toLongLong(&isValid);
    if (!isValid) {
        return false;
    }

    *number = parsedNumber;
    *hasValue = true;
    return true;
}

bool parseOptionalSeconds(const QHash<QByteArray, QByteArray> &values,
                          const QByteArray &key,
                          qint64 *timeUs,
                          bool *hasValue)
{
    const auto valueIterator = values.constFind(key);
    if (valueIterator == values.cend()
        || valueIterator.value().isEmpty()
        || valueIterator.value() == "N/A") {
        *hasValue = false;
        return true;
    }

    bool isValid = false;
    const double seconds = QString::fromLatin1(valueIterator.value())
                               .toDouble(&isValid);
    constexpr double microsecondsPerSecond = 1000000.0;
    const double microseconds = seconds * microsecondsPerSecond;
    if (!isValid
        || !std::isfinite(microseconds)
        || microseconds < static_cast<double>(std::numeric_limits<qint64>::min())
        || microseconds > static_cast<double>(std::numeric_limits<qint64>::max())) {
        return false;
    }

    *timeUs = qRound64(microseconds);
    *hasValue = true;
    return true;
}

bool parseTimeBase(const QByteArray &value,
                   qint64 *numerator,
                   qint64 *denominator)
{
    const QList<QByteArray> parts = value.split('/');
    if (parts.size() != 2) {
        return false;
    }

    bool numeratorValid = false;
    bool denominatorValid = false;
    const qint64 parsedNumerator = QString::fromLatin1(parts.at(0))
                                       .toLongLong(&numeratorValid);
    const qint64 parsedDenominator = QString::fromLatin1(parts.at(1))
                                         .toLongLong(&denominatorValid);
    if (!numeratorValid
        || !denominatorValid
        || parsedNumerator <= 0
        || parsedDenominator <= 0) {
        return false;
    }

    *numerator = parsedNumerator;
    *denominator = parsedDenominator;
    return true;
}

bool convertTimestampToMicroseconds(qint64 timestamp,
                                    qint64 numerator,
                                    qint64 denominator,
                                    qint64 *timeUs)
{
    if (numerator <= 0 || denominator <= 0) {
        return false;
    }

    constexpr long double microsecondsPerSecond = 1000000.0L;
    const long double microseconds = static_cast<long double>(timestamp)
        * static_cast<long double>(numerator)
        * microsecondsPerSecond
        / static_cast<long double>(denominator);
    if (!std::isfinite(microseconds)
        || microseconds
            < static_cast<long double>(std::numeric_limits<qint64>::min())
        || microseconds
            > static_cast<long double>(std::numeric_limits<qint64>::max())) {
        return false;
    }

    *timeUs = static_cast<qint64>(std::round(microseconds));
    return true;
}
}

FrameIndexService::FrameIndexService(const QString &ffprobePath,
                                     QObject *parent)
    : QObject(parent)
    , m_process(new QProcess(this))
    , m_timeoutTimer(new QTimer(this))
    , m_ffprobePath(QFileInfo(ffprobePath).absoluteFilePath())
    , m_cacheDirectory(QStandardPaths::writableLocation(QStandardPaths::CacheLocation))
{
    if (!m_cacheDirectory.isEmpty()) {
        m_cacheDirectory = QDir(m_cacheDirectory).filePath(QStringLiteral("frame-index-v1"));
    }
    m_timeoutTimer->setSingleShot(true);
    m_process->setProcessChannelMode(QProcess::SeparateChannels);

    connect(m_process, &QProcess::readyReadStandardOutput,
            this, &FrameIndexService::handleStandardOutput);
    connect(m_process, &QProcess::readyReadStandardError,
            this, &FrameIndexService::handleStandardError);
    connect(m_process, &QProcess::finished,
            this, &FrameIndexService::handleProcessFinished);
    connect(m_process, &QProcess::errorOccurred,
            this, &FrameIndexService::handleProcessError);
    connect(m_timeoutTimer, &QTimer::timeout,
            this, &FrameIndexService::handleTimeout);
}

void FrameIndexService::buildIndex(const QString &videoPath)
{
    const quint64 requestId = ++m_requestSequence;
    m_latestRequestId = requestId;
    if (m_cacheDeliveryPending) finishActiveIndex();

    QString absolutePath;
    QString errorMessage;
    if (!validateRequest(videoPath, &absolutePath, &errorMessage)) {
        m_pendingVideoPath.clear();
        m_pendingRequestId = 0;
        if (m_process->state() != QProcess::NotRunning) {
            stopActiveIndex(StopReason::Superseded);
        }
        emit indexFailed(videoPath, errorMessage);
        return;
    }

    if (m_process->state() != QProcess::NotRunning) {
        m_pendingVideoPath = absolutePath;
        m_pendingRequestId = requestId;
        if (m_stopReason == StopReason::None) {
            stopActiveIndex(StopReason::Superseded);
        }
        return;
    }

    startIndex(absolutePath, requestId);
}

void FrameIndexService::cancel()
{
    m_pendingVideoPath.clear();
    m_pendingRequestId = 0;
    if (m_cacheDeliveryPending) {
        const QString videoPath = m_activeVideoPath;
        m_latestRequestId = ++m_requestSequence;
        finishActiveIndex();
        emit indexCanceled(videoPath);
        return;
    }

    if (m_process->state() == QProcess::NotRunning) {
        return;
    }

    stopActiveIndex(StopReason::Canceled);
}

bool FrameIndexService::isRunning() const
{
    return m_cacheDeliveryPending || m_process->state() != QProcess::NotRunning;
}

void FrameIndexService::handleStandardOutput()
{
    const QByteArray output = m_process->readAllStandardOutput();
    if (m_stopReason != StopReason::None) {
        return;
    }

    m_outputBuffer.append(output);
    processOutputBuffer(false);
}

void FrameIndexService::handleStandardError()
{
    m_standardError.append(m_process->readAllStandardError());
    if (m_standardError.size() <= kMaximumStandardErrorBytes) {
        return;
    }

    m_standardError.remove(0,
                           m_standardError.size()
                               - kMaximumStandardErrorBytes);
}

void FrameIndexService::handleProcessFinished(int exitCode)
{
    m_timeoutTimer->stop();
    handleStandardOutput();
    handleStandardError();
    if (m_stopReason == StopReason::None) {
        processOutputBuffer(true);
    }

    const QString videoPath = m_activeVideoPath;
    const quint64 requestId = m_activeRequestId;
    const StopReason stopReason = m_stopReason;
    const QString processErrorMessage = m_processErrorMessage;
    const QString parseErrorMessage = m_parseErrorMessage;
    const QByteArray standardError = m_standardError;
    const QByteArray fingerprint = m_activeCacheFingerprint;
    const QProcess::ExitStatus exitStatus = m_process->exitStatus();

    FrameIndex frameIndex;
    QString finalizeError;
    bool isIndexValid = false;
    if (stopReason == StopReason::None
        && exitStatus == QProcess::NormalExit
        && exitCode == 0) {
        isIndexValid = finalizeIndex(&frameIndex, &finalizeError);
    }

    finishActiveIndex();

    if (requestId != m_latestRequestId
        || stopReason == StopReason::Superseded) {
        startPendingIndex();
        return;
    }

    if (stopReason == StopReason::Canceled) {
        emit indexCanceled(videoPath);
        startPendingIndex();
        return;
    }

    if (stopReason == StopReason::TimedOut) {
        emit indexFailed(videoPath, tr("连续60秒未收到帧索引数据。"));
        startPendingIndex();
        return;
    }

    if (stopReason == StopReason::ProcessError) {
        emit indexFailed(videoPath,
                         processErrorText(standardError,
                                          processErrorMessage));
        startPendingIndex();
        return;
    }

    if (stopReason == StopReason::ParseError) {
        emit indexFailed(videoPath, parseErrorMessage);
        startPendingIndex();
        return;
    }

    if (exitStatus != QProcess::NormalExit || exitCode != 0) {
        emit indexFailed(videoPath,
                         processErrorText(
                             standardError,
                             tr("ffprobe 异常退出，退出码为 %1。")
                                 .arg(exitCode)));
        startPendingIndex();
        return;
    }

    if (!isIndexValid) {
        emit indexFailed(videoPath, finalizeError);
        startPendingIndex();
        return;
    }

    if (!fingerprint.isEmpty()) {
        if (cacheFingerprint(videoPath) != fingerprint) {
            emit indexFailed(videoPath, tr("索引期间文件或FFprobe已变化，请重新打开视频。"));
            startPendingIndex();
            return;
        }
        writeCachedIndex(frameIndex, fingerprint);
    }
    emit indexSucceeded(frameIndex);
    startPendingIndex();
}

void FrameIndexService::handleProcessError()
{
    if (m_process->state() == QProcess::NotRunning
        && m_process->error() == QProcess::FailedToStart) {
        m_timeoutTimer->stop();
        const QString videoPath = m_activeVideoPath;
        const quint64 requestId = m_activeRequestId;
        const QString errorMessage = m_process->errorString();
        finishActiveIndex();

        if (requestId == m_latestRequestId) {
            emit indexFailed(videoPath,
                             tr("无法启动 ffprobe：%1").arg(errorMessage));
        }
        startPendingIndex();
        return;
    }

    if (m_stopReason != StopReason::None) {
        return;
    }

    m_processErrorMessage = tr("ffprobe 运行错误：%1")
                                .arg(m_process->errorString());
    stopActiveIndex(StopReason::ProcessError);
}

void FrameIndexService::handleTimeout()
{
    if (m_process->state() == QProcess::NotRunning) {
        return;
    }

    stopActiveIndex(StopReason::TimedOut);
}

void FrameIndexService::startIndex(const QString &videoPath,
                                   quint64 requestId)
{
    m_activeVideoPath = videoPath;
    m_activeRequestId = requestId;
    m_processErrorMessage.clear();
    m_parseErrorMessage.clear();
    m_outputBuffer.clear();
    m_standardError.clear();
    m_frameCandidates.clear();
    m_timeBaseNumerator = 0;
    m_timeBaseDenominator = 0;
    m_mediaDurationUs = 0;
    m_hasStreamInfo = false;
    m_stopReason = StopReason::None;

    m_activeCacheFingerprint = cacheFingerprint(videoPath);
    FrameIndex cached;
    if (!m_activeCacheFingerprint.isEmpty()
        && readCachedIndex(videoPath, m_activeCacheFingerprint, &cached)) {
        m_cacheDeliveryPending = true;
        emit indexStarted(videoPath);
        QTimer::singleShot(0, this, [this, requestId, cached]() {
            if (!m_cacheDeliveryPending || requestId != m_activeRequestId
                || requestId != m_latestRequestId) return;
            if (cacheFingerprint(cached.filePath) != m_activeCacheFingerprint) {
                finishActiveIndex();
                startIndex(cached.filePath, requestId);
                return;
            }
            finishActiveIndex();
            qInfo() << "FRAME_INDEX_CACHE_HIT file=" << cached.filePath
                << "frames=" << cached.frameTimesUs.size();
            emit indexSucceeded(cached);
            startPendingIndex();
        });
        return;
    }

    const QStringList arguments{
        QStringLiteral("-v"),
        QStringLiteral("error"),
        QStringLiteral("-select_streams"),
        QStringLiteral("v:0"),
        QStringLiteral("-show_frames"),
        QStringLiteral("-show_streams"),
        QStringLiteral("-show_entries"),
        QStringLiteral(
            "frame=best_effort_timestamp,best_effort_timestamp_time,"
            "pts,pts_time:frame_side_data=:stream=time_base,duration:"
            "stream_disposition=:stream_tags="),
        QStringLiteral("-of"),
        QStringLiteral("compact=p=1:nk=0"),
        videoPath
    };

    m_process->setProgram(m_ffprobePath);
    m_process->setArguments(arguments);
    m_process->start();
    m_timeoutTimer->start(kStallTimeoutMs);
    emit indexStarted(videoPath);
}

void FrameIndexService::startPendingIndex()
{
    if (m_pendingVideoPath.isEmpty()
        || m_pendingRequestId != m_latestRequestId) {
        m_pendingVideoPath.clear();
        m_pendingRequestId = 0;
        return;
    }

    const QString videoPath = m_pendingVideoPath;
    const quint64 requestId = m_pendingRequestId;
    m_pendingVideoPath.clear();
    m_pendingRequestId = 0;
    startIndex(videoPath, requestId);
}

void FrameIndexService::finishActiveIndex()
{
    m_timeoutTimer->stop();
    m_activeVideoPath.clear();
    m_activeRequestId = 0;
    m_processErrorMessage.clear();
    m_parseErrorMessage.clear();
    m_outputBuffer.clear();
    m_standardError.clear();
    m_frameCandidates.clear();
    m_activeCacheFingerprint.clear();
    m_cacheDeliveryPending = false;
    m_timeBaseNumerator = 0;
    m_timeBaseDenominator = 0;
    m_mediaDurationUs = 0;
    m_hasStreamInfo = false;
    m_stopReason = StopReason::None;
}

void FrameIndexService::stopActiveIndex(StopReason reason)
{
    m_timeoutTimer->stop();
    m_stopReason = reason;
    if (m_process->state() != QProcess::NotRunning) {
        m_process->kill();
    }
}

void FrameIndexService::restartStallTimer()
{
    if (m_stopReason == StopReason::None
        && m_process->state() != QProcess::NotRunning) {
        m_timeoutTimer->start(kStallTimeoutMs);
    }
}

void FrameIndexService::processOutputBuffer(bool processFinalLine)
{
    while (m_stopReason == StopReason::None) {
        const qsizetype newlineIndex = m_outputBuffer.indexOf('\n');
        if (newlineIndex < 0) {
            break;
        }

        QByteArray line = m_outputBuffer.first(newlineIndex);
        m_outputBuffer.remove(0, newlineIndex + 1);
        if (line.endsWith('\r')) {
            line.chop(1);
        }
        if (line.isEmpty()) {
            continue;
        }

        QString errorMessage;
        if (!parseOutputLine(line, &errorMessage)) {
            m_parseErrorMessage = errorMessage;
            m_outputBuffer.clear();
            stopActiveIndex(StopReason::ParseError);
            return;
        }
        restartStallTimer();
    }

    if (!processFinalLine
        || m_stopReason != StopReason::None
        || m_outputBuffer.isEmpty()) {
        return;
    }

    QByteArray line = m_outputBuffer;
    m_outputBuffer.clear();
    if (line.endsWith('\r')) {
        line.chop(1);
    }
    if (line.isEmpty()) {
        return;
    }

    QString errorMessage;
    if (!parseOutputLine(line, &errorMessage)) {
        m_parseErrorMessage = errorMessage;
        stopActiveIndex(StopReason::ParseError);
        return;
    }
    restartStallTimer();
}

bool FrameIndexService::parseOutputLine(const QByteArray &line,
                                        QString *errorMessage)
{
    QByteArray section;
    QHash<QByteArray, QByteArray> values;
    if (!parseCompactLine(line, &section, &values, errorMessage)) {
        return false;
    }

    if (section == "frame") {
        return parseFrameValues(values, errorMessage);
    }

    if (section == "stream" || section == "program/stream") {
        return parseStreamValues(values, errorMessage);
    }

    *errorMessage = tr("ffprobe compact 输出包含未知段：%1")
                        .arg(QString::fromUtf8(section));
    return false;
}

bool FrameIndexService::parseFrameValues(
    const QHash<QByteArray, QByteArray> &values,
    QString *errorMessage)
{
    FrameTimestampCandidate candidate;
    bool hasBestEffortTimestamp = false;
    bool hasBestEffortTime = false;
    bool hasPts = false;
    bool hasPtsTime = false;

    if (!parseOptionalInteger(values,
                              QByteArrayLiteral("best_effort_timestamp"),
                              &candidate.bestEffortTimestamp,
                              &hasBestEffortTimestamp)) {
        *errorMessage = tr("第 %1 帧的 best_effort_timestamp 无效。")
                            .arg(m_frameCandidates.size() + 1);
        return false;
    }
    if (!parseOptionalSeconds(values,
                              QByteArrayLiteral("best_effort_timestamp_time"),
                              &candidate.bestEffortTimeUs,
                              &hasBestEffortTime)) {
        *errorMessage = tr("第 %1 帧的 best_effort_timestamp_time 无效。")
                            .arg(m_frameCandidates.size() + 1);
        return false;
    }
    if (!parseOptionalInteger(values,
                              QByteArrayLiteral("pts"),
                              &candidate.pts,
                              &hasPts)) {
        *errorMessage = tr("第 %1 帧的 pts 无效。")
                            .arg(m_frameCandidates.size() + 1);
        return false;
    }
    if (!parseOptionalSeconds(values,
                              QByteArrayLiteral("pts_time"),
                              &candidate.ptsTimeUs,
                              &hasPtsTime)) {
        *errorMessage = tr("第 %1 帧的 pts_time 无效。")
                            .arg(m_frameCandidates.size() + 1);
        return false;
    }

    if (!hasBestEffortTimestamp
        && !hasBestEffortTime
        && !hasPts
        && !hasPtsTime) {
        *errorMessage = tr("第 %1 帧缺少可用的展示时间戳。")
                            .arg(m_frameCandidates.size() + 1);
        return false;
    }

    m_frameCandidates.append(candidate);
    const qint64 parsedFrameCount = m_frameCandidates.size();
    if (parsedFrameCount == 1
        || parsedFrameCount % kProgressInterval == 0) {
        emit indexProgress(m_activeVideoPath, parsedFrameCount);
    }
    return true;
}

bool FrameIndexService::parseStreamValues(
    const QHash<QByteArray, QByteArray> &values,
    QString *errorMessage)
{
    const auto timeBaseIterator = values.constFind(
        QByteArrayLiteral("time_base"));
    if (timeBaseIterator != values.cend()
        && !timeBaseIterator.value().isEmpty()
        && timeBaseIterator.value() != "N/A"
        && !parseTimeBase(timeBaseIterator.value(),
                          &m_timeBaseNumerator,
                          &m_timeBaseDenominator)) {
        *errorMessage = tr("视频流 time_base 无效。");
        return false;
    }

    bool hasDuration = false;
    qint64 durationUs = 0;
    if (!parseOptionalSeconds(values,
                              QByteArrayLiteral("duration"),
                              &durationUs,
                              &hasDuration)) {
        *errorMessage = tr("视频流 duration 无效。");
        return false;
    }

    m_mediaDurationUs = hasDuration && durationUs > 0 ? durationUs : 0;
    m_hasStreamInfo = true;
    return true;
}

bool FrameIndexService::resolveFrameTimeUs(
    const FrameTimestampCandidate &candidate,
    qint64 *frameTimeUs) const
{
    if (candidate.bestEffortTimestamp != kInvalidTimestamp
        && m_timeBaseNumerator > 0
        && m_timeBaseDenominator > 0
        && convertTimestampToMicroseconds(candidate.bestEffortTimestamp,
                                          m_timeBaseNumerator,
                                          m_timeBaseDenominator,
                                          frameTimeUs)) {
        return true;
    }

    if (candidate.bestEffortTimeUs != kInvalidTimestamp) {
        *frameTimeUs = candidate.bestEffortTimeUs;
        return true;
    }

    if (candidate.pts != kInvalidTimestamp
        && m_timeBaseNumerator > 0
        && m_timeBaseDenominator > 0
        && convertTimestampToMicroseconds(candidate.pts,
                                          m_timeBaseNumerator,
                                          m_timeBaseDenominator,
                                          frameTimeUs)) {
        return true;
    }

    if (candidate.ptsTimeUs != kInvalidTimestamp) {
        *frameTimeUs = candidate.ptsTimeUs;
        return true;
    }

    return false;
}

bool FrameIndexService::finalizeIndex(FrameIndex *frameIndex,
                                      QString *errorMessage) const
{
    if (!m_hasStreamInfo) {
        *errorMessage = tr("ffprobe 输出中缺少视频流信息。");
        return false;
    }

    if (m_frameCandidates.isEmpty()) {
        *errorMessage = tr("ffprobe 输出中没有视频帧。");
        return false;
    }

    QVector<qint64> sourceFrameTimesUs;
    sourceFrameTimesUs.reserve(m_frameCandidates.size());

    for (qsizetype index = 0; index < m_frameCandidates.size(); ++index) {
        const FrameTimestampCandidate &candidate = m_frameCandidates.at(index);
        qint64 frameTimeUs = 0;
        if (!resolveFrameTimeUs(candidate, &frameTimeUs)) {
            *errorMessage = tr("第 %1 帧无法转换为有效的展示时间戳。")
                                .arg(index + 1);
            return false;
        }

        if (!sourceFrameTimesUs.isEmpty()
            && frameTimeUs <= sourceFrameTimesUs.constLast()) {
            *errorMessage = tr("第 %1 帧的展示时间戳重复或倒退。")
                                .arg(index + 1);
            return false;
        }

        sourceFrameTimesUs.append(frameTimeUs);
    }

    const qint64 sourceFirstFrameTimeUs = sourceFrameTimesUs.constFirst();
    QVector<qint64> normalizedFrameTimesUs;
    normalizedFrameTimesUs.reserve(sourceFrameTimesUs.size());

    for (qint64 sourceFrameTimeUs : sourceFrameTimesUs) {
        if (sourceFirstFrameTimeUs < 0
            && sourceFrameTimeUs
                > std::numeric_limits<qint64>::max()
                    + sourceFirstFrameTimeUs) {
            *errorMessage = tr("帧时间戳归一化时发生数值溢出。");
            return false;
        }

        const qint64 normalizedTimeUs = sourceFrameTimeUs
            - sourceFirstFrameTimeUs;
        if (normalizedTimeUs < 0) {
            *errorMessage = tr("帧时间戳归一化后出现负值。");
            return false;
        }
        normalizedFrameTimesUs.append(normalizedTimeUs);
    }

    if (normalizedFrameTimesUs.constFirst() != 0) {
        *errorMessage = tr("第一帧归一化时间不是 0。");
        return false;
    }

    FrameIndex result;
    result.filePath = m_activeVideoPath;
    result.frameTimesUs = std::move(normalizedFrameTimesUs);
    result.sourceFirstFrameTimeUs = sourceFirstFrameTimeUs;
    result.playbackOffsetUs = 0;
    result.mediaDurationUs = m_mediaDurationUs;
    result.isComplete = true;

    *frameIndex = std::move(result);
    return true;
}

QByteArray FrameIndexService::cacheFingerprint(const QString &videoPath) const
{
    if (m_cacheDirectory.isEmpty()) return {};
    const QByteArray media = stableFileFingerprint(videoPath);
    const QByteArray probe = stableFileFingerprint(m_ffprobePath);
    if (media.isEmpty() || probe.isEmpty()) return {};
    return QCryptographicHash::hash(QByteArrayLiteral("videomagic-time-index-default-editlist-v1")
        + media + probe, QCryptographicHash::Sha256);
}

QString FrameIndexService::cacheFilePath(const QString &videoPath) const
{
    const QByteArray key = QFileInfo(videoPath).absoluteFilePath().toCaseFolded().toUtf8();
    return QDir(m_cacheDirectory).filePath(QString::fromLatin1(
        QCryptographicHash::hash(key, QCryptographicHash::Sha256).toHex())
        + QStringLiteral(".vmfi"));
}

bool FrameIndexService::readCachedIndex(const QString &videoPath,
    const QByteArray &fingerprint, FrameIndex *frameIndex) const
{
    QFile file(cacheFilePath(videoPath));
    if (!file.open(QIODevice::ReadOnly) || file.size() < kCacheHeaderBytes + 32
        || file.size() > kCacheHeaderBytes + 32 + qint64(kCacheMaximumFrames) * 8) return false;
    QByteArray payload = file.readAll();
    const QByteArray checksum = payload.last(32);
    payload.chop(32);
    if (QCryptographicHash::hash(payload, QCryptographicHash::Sha256) != checksum) return false;
    QBuffer buffer(&payload);
    if (!buffer.open(QIODevice::ReadOnly)) return false;
    QDataStream input(&buffer);
    input.setVersion(QDataStream::Qt_6_0);
    quint32 magic = 0;
    quint32 version = 0;
    quint32 count = 0;
    QByteArray storedFingerprint(32, '\0');
    FrameIndex result;
    input >> magic >> version;
    if (input.readRawData(storedFingerprint.data(), 32) != 32) return false;
    input >> result.sourceFirstFrameTimeUs >> result.playbackOffsetUs >> result.mediaDurationUs >> count;
    if (magic != kCacheMagic || version != kCacheVersion || storedFingerprint != fingerprint
        || count == 0 || count > kCacheMaximumFrames || result.playbackOffsetUs != 0
        || result.mediaDurationUs < 0 || payload.size() != kCacheHeaderBytes + qint64(count) * 8)
        return false;
    result.frameTimesUs.reserve(count);
    for (quint32 index = 0; index < count; ++index) {
        qint64 timestamp = 0;
        input >> timestamp;
        if ((index == 0 && timestamp != 0)
            || (index > 0 && timestamp <= result.frameTimesUs.constLast())
            || (result.sourceFirstFrameTimeUs > 0
                && timestamp > std::numeric_limits<qint64>::max() - result.sourceFirstFrameTimeUs))
            return false;
        result.frameTimesUs.append(timestamp);
    }
    if (input.status() != QDataStream::Ok || !input.atEnd()) return false;
    result.filePath = videoPath;
    result.isComplete = true;
    *frameIndex = std::move(result);
    return true;
}

void FrameIndexService::writeCachedIndex(const FrameIndex &frameIndex,
    const QByteArray &fingerprint) const
{
    if (fingerprint.size() != 32 || !frameIndex.isComplete || frameIndex.frameTimesUs.isEmpty()
        || frameIndex.frameTimesUs.size() > kCacheMaximumFrames
        || !QDir().mkpath(m_cacheDirectory)) return;
    QByteArray payload;
    QDataStream output(&payload, QIODevice::WriteOnly);
    output.setVersion(QDataStream::Qt_6_0);
    output << kCacheMagic << kCacheVersion;
    output.writeRawData(fingerprint.constData(), 32);
    output << frameIndex.sourceFirstFrameTimeUs << frameIndex.playbackOffsetUs
        << frameIndex.mediaDurationUs << quint32(frameIndex.frameTimesUs.size());
    for (qint64 timestamp : frameIndex.frameTimesUs) output << timestamp;
    if (output.status() != QDataStream::Ok) return;
    const QByteArray checksum = QCryptographicHash::hash(payload, QCryptographicHash::Sha256);
    QSaveFile file(cacheFilePath(frameIndex.filePath));
    if (!file.open(QIODevice::WriteOnly) || file.write(payload) != payload.size()
        || file.write(checksum) != checksum.size() || !file.commit()) return;
    qInfo() << "FRAME_INDEX_CACHE_STORED file=" << frameIndex.filePath
        << "frames=" << frameIndex.frameTimesUs.size();
    const QFileInfoList entries = QDir(m_cacheDirectory).entryInfoList(
        {QStringLiteral("*.vmfi")}, QDir::Files | QDir::NoSymLinks, QDir::Time);
    qint64 retainedBytes = 0;
    for (qsizetype index = 0; index < entries.size(); ++index) {
        retainedBytes += entries.at(index).size();
        if (index >= 64 || retainedBytes > 64 * 1024 * 1024) {
            QFile::remove(entries.at(index).absoluteFilePath());
        }
    }
}

bool FrameIndexService::validateRequest(const QString &videoPath,
                                        QString *absolutePath,
                                        QString *errorMessage) const
{
    const QFileInfo ffprobeFile(m_ffprobePath);
    if (!ffprobeFile.exists() || !ffprobeFile.isFile()) {
        *errorMessage = tr("未找到 ffprobe：%1").arg(m_ffprobePath);
        return false;
    }

    const QFileInfo videoFile(videoPath);
    if (!videoFile.exists() || !videoFile.isFile() || !videoFile.isReadable()) {
        *errorMessage = tr("视频文件不存在、不是普通文件或不可读：%1")
                            .arg(videoPath);
        return false;
    }

    *absolutePath = videoFile.absoluteFilePath();
    return true;
}
