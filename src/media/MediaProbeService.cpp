#include "media/MediaProbeService.h"

#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QProcess>
#include <QStringList>
#include <QTimer>
#include <QtGlobal>

#include <cmath>
#include <limits>

namespace
{
double parsePositiveDouble(const QJsonValue &value)
{
    bool isValid = false;
    const double number = value.isDouble()
        ? value.toDouble()
        : value.toString().toDouble(&isValid);

    if (value.isDouble()) {
        isValid = true;
    }

    return isValid && std::isfinite(number) && number > 0.0 ? number : 0.0;
}

qint64 parsePositiveInteger(const QJsonValue &value)
{
    bool isValid = false;
    qint64 number = -1;

    if (value.isDouble()) {
        const double doubleValue = value.toDouble();
        if (std::isfinite(doubleValue)
            && doubleValue > 0.0
            && doubleValue <= static_cast<double>(std::numeric_limits<qint64>::max())) {
            number = static_cast<qint64>(doubleValue);
            isValid = true;
        }
    } else {
        number = value.toString().toLongLong(&isValid);
    }

    return isValid && number > 0 ? number : -1;
}

double parseFrameRate(const QJsonValue &value)
{
    const QString frameRate = value.toString();
    const QStringList parts = frameRate.split(QLatin1Char('/'));
    if (parts.size() != 2) {
        return 0.0;
    }

    bool numeratorValid = false;
    bool denominatorValid = false;
    const double numerator = parts.at(0).toDouble(&numeratorValid);
    const double denominator = parts.at(1).toDouble(&denominatorValid);
    if (!numeratorValid || !denominatorValid || denominator == 0.0) {
        return 0.0;
    }

    const double frameRateValue = numerator / denominator;
    return std::isfinite(frameRateValue) && frameRateValue > 0.0
        ? frameRateValue
        : 0.0;
}

QJsonObject selectPrimaryStream(const QJsonArray &streams, const QString &streamType)
{
    QJsonObject firstStream;

    for (const QJsonValue &streamValue : streams) {
        const QJsonObject stream = streamValue.toObject();
        if (stream.value(QStringLiteral("codec_type")).toString() != streamType) {
            continue;
        }

        const QJsonObject disposition = stream.value(QStringLiteral("disposition")).toObject();
        if (streamType == QStringLiteral("video")
            && disposition.value(QStringLiteral("attached_pic")).toInt() == 1) {
            continue;
        }

        if (firstStream.isEmpty()) {
            firstStream = stream;
        }

        if (disposition.value(QStringLiteral("default")).toInt() == 1) {
            return stream;
        }
    }

    return firstStream;
}

QString processErrorText(const QByteArray &standardError, const QString &fallback)
{
    const QString errorText = QString::fromUtf8(standardError).trimmed();
    return errorText.isEmpty() ? fallback : errorText;
}
}

MediaProbeService::MediaProbeService(const QString &ffprobePath, QObject *parent)
    : QObject(parent)
    , m_process(new QProcess(this))
    , m_timeoutTimer(new QTimer(this))
    , m_ffprobePath(QFileInfo(ffprobePath).absoluteFilePath())
{
    m_timeoutTimer->setSingleShot(true);
    m_process->setProcessChannelMode(QProcess::SeparateChannels);

    connect(m_process, &QProcess::finished,
            this, &MediaProbeService::handleProcessFinished);
    connect(m_process, &QProcess::errorOccurred,
            this, &MediaProbeService::handleProcessError);
    connect(m_timeoutTimer, &QTimer::timeout,
            this, &MediaProbeService::handleTimeout);
}

void MediaProbeService::probe(const QString &videoPath)
{
    const quint64 requestId = ++m_requestSequence;
    m_latestRequestId = requestId;

    QString absolutePath;
    QString errorMessage;
    if (!validateRequest(videoPath, &absolutePath, &errorMessage)) {
        m_pendingVideoPath.clear();
        m_pendingRequestId = 0;
        if (m_process->state() != QProcess::NotRunning) {
            stopActiveProbe(StopReason::Superseded);
        }
        emit probeFailed(videoPath, errorMessage);
        return;
    }

    if (m_process->state() != QProcess::NotRunning) {
        m_pendingVideoPath = absolutePath;
        m_pendingRequestId = requestId;
        if (m_stopReason == StopReason::None) {
            stopActiveProbe(StopReason::Superseded);
        }
        return;
    }

    startProbe(absolutePath, requestId);
}

void MediaProbeService::cancel()
{
    m_pendingVideoPath.clear();
    m_pendingRequestId = 0;

    if (m_process->state() == QProcess::NotRunning) {
        return;
    }

    stopActiveProbe(StopReason::Canceled);
}

bool MediaProbeService::isRunning() const
{
    return m_process->state() != QProcess::NotRunning;
}

void MediaProbeService::handleProcessFinished(int exitCode)
{
    m_timeoutTimer->stop();

    const QString videoPath = m_activeVideoPath;
    const quint64 requestId = m_activeRequestId;
    const StopReason stopReason = m_stopReason;
    const QString processErrorMessage = m_processErrorMessage;
    const QByteArray standardOutput = m_process->readAllStandardOutput();
    const QByteArray standardError = m_process->readAllStandardError();
    const QProcess::ExitStatus exitStatus = m_process->exitStatus();

    finishActiveProbe();

    if (stopReason == StopReason::Canceled) {
        emit probeCanceled(videoPath);
        startPendingProbe();
        return;
    }

    if (requestId != m_latestRequestId || stopReason == StopReason::Superseded) {
        startPendingProbe();
        return;
    }

    if (stopReason == StopReason::TimedOut) {
        emit probeFailed(videoPath, tr("媒体信息探测超时。"));
        startPendingProbe();
        return;
    }

    if (stopReason == StopReason::ProcessError) {
        emit probeFailed(videoPath,
                         processErrorText(standardError, processErrorMessage));
        startPendingProbe();
        return;
    }

    if (exitStatus != QProcess::NormalExit || exitCode != 0) {
        emit probeFailed(videoPath,
                         processErrorText(standardError,
                                          tr("ffprobe 异常退出，退出码为 %1。")
                                              .arg(exitCode)));
        startPendingProbe();
        return;
    }

    MediaInfo mediaInfo;
    QString parseError;
    if (!parseMediaInfo(standardOutput, videoPath, &mediaInfo, &parseError)) {
        emit probeFailed(videoPath, parseError);
        startPendingProbe();
        return;
    }

    emit probeSucceeded(mediaInfo);
    startPendingProbe();
}

void MediaProbeService::handleProcessError()
{
    if (m_process->state() == QProcess::NotRunning
        && m_process->error() == QProcess::FailedToStart) {
        m_timeoutTimer->stop();
        const QString videoPath = m_activeVideoPath;
        const quint64 requestId = m_activeRequestId;
        const QString errorMessage = m_process->errorString();
        finishActiveProbe();

        if (requestId == m_latestRequestId) {
            emit probeFailed(videoPath,
                             tr("无法启动 ffprobe：%1").arg(errorMessage));
        }
        startPendingProbe();
        return;
    }

    if (m_stopReason != StopReason::None) {
        return;
    }

    m_processErrorMessage = tr("ffprobe 运行错误：%1")
                                .arg(m_process->errorString());
    stopActiveProbe(StopReason::ProcessError);
}

void MediaProbeService::handleTimeout()
{
    if (m_process->state() == QProcess::NotRunning) {
        return;
    }

    stopActiveProbe(StopReason::TimedOut);
}

void MediaProbeService::startProbe(const QString &videoPath, quint64 requestId)
{
    m_activeVideoPath = videoPath;
    m_activeRequestId = requestId;
    m_processErrorMessage.clear();
    m_stopReason = StopReason::None;

    const QStringList arguments{
        QStringLiteral("-v"),
        QStringLiteral("error"),
        QStringLiteral("-print_format"),
        QStringLiteral("json"),
        QStringLiteral("-show_format"),
        QStringLiteral("-show_streams"),
        videoPath
    };

    m_process->setProgram(m_ffprobePath);
    m_process->setArguments(arguments);
    m_process->start();
    m_timeoutTimer->start(kProbeTimeoutMs);
    emit probeStarted(videoPath);
}

void MediaProbeService::startPendingProbe()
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
    startProbe(videoPath, requestId);
}

void MediaProbeService::finishActiveProbe()
{
    m_timeoutTimer->stop();
    m_activeVideoPath.clear();
    m_activeRequestId = 0;
    m_processErrorMessage.clear();
    m_stopReason = StopReason::None;
}

void MediaProbeService::stopActiveProbe(StopReason reason)
{
    m_timeoutTimer->stop();
    m_stopReason = reason;
    m_process->kill();
}

bool MediaProbeService::validateRequest(const QString &videoPath,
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

bool MediaProbeService::parseMediaInfo(const QByteArray &jsonData,
                                       const QString &videoPath,
                                       MediaInfo *mediaInfo,
                                       QString *errorMessage)
{
    QJsonParseError jsonError;
    const QJsonDocument document = QJsonDocument::fromJson(jsonData, &jsonError);
    if (jsonError.error != QJsonParseError::NoError || !document.isObject()) {
        *errorMessage = tr("ffprobe JSON 解析失败：%1")
                            .arg(jsonError.errorString());
        return false;
    }

    const QJsonObject root = document.object();
    const QJsonArray streams = root.value(QStringLiteral("streams")).toArray();
    const QJsonObject videoStream = selectPrimaryStream(streams,
                                                         QStringLiteral("video"));
    if (videoStream.isEmpty()) {
        *errorMessage = tr("ffprobe 输出中没有可用的视频流。");
        return false;
    }

    const QJsonObject audioStream = selectPrimaryStream(streams,
                                                         QStringLiteral("audio"));
    const QJsonObject format = root.value(QStringLiteral("format")).toObject();

    MediaInfo result;
    result.filePath = videoPath;
    result.containerFormat = format.value(QStringLiteral("format_name")).toString();
    result.videoCodec = videoStream.value(QStringLiteral("codec_name")).toString();
    result.audioCodec = audioStream.value(QStringLiteral("codec_name")).toString();
    result.width = videoStream.value(QStringLiteral("width")).toInt();
    result.height = videoStream.value(QStringLiteral("height")).toInt();
    result.averageFps = parseFrameRate(
        videoStream.value(QStringLiteral("avg_frame_rate")));
    result.referenceFps = parseFrameRate(
        videoStream.value(QStringLiteral("r_frame_rate")));

    const double formatDuration = parsePositiveDouble(
        format.value(QStringLiteral("duration")));
    const double videoDuration = parsePositiveDouble(
        videoStream.value(QStringLiteral("duration")));
    const double displayDuration = formatDuration > 0.0
        ? formatDuration
        : videoDuration;
    if (displayDuration > 0.0
        && displayDuration <= static_cast<double>(std::numeric_limits<qint64>::max()) / 1000.0) {
        result.durationMs = qRound64(displayDuration * 1000.0);
    }

    result.overallBitRate = qMax<qint64>(
        0, parsePositiveInteger(format.value(QStringLiteral("bit_rate"))));
    result.videoBitRate = qMax<qint64>(
        0, parsePositiveInteger(videoStream.value(QStringLiteral("bit_rate"))));
    result.audioBitRate = qMax<qint64>(
        0, parsePositiveInteger(audioStream.value(QStringLiteral("bit_rate"))));

    const qint64 reportedFrameCount = parsePositiveInteger(
        videoStream.value(QStringLiteral("nb_frames")));
    if (reportedFrameCount > 0) {
        result.frameCount = reportedFrameCount;
        result.frameCountSource = FrameCountSource::Reported;
    } else {
        const double frameDuration = videoDuration > 0.0
            ? videoDuration
            : formatDuration;
        const double estimatedFrameCount = frameDuration * result.averageFps;
        if (result.averageFps > 0.0
            && frameDuration > 0.0
            && std::isfinite(estimatedFrameCount)
            && estimatedFrameCount <= static_cast<double>(std::numeric_limits<qint64>::max())) {
            result.frameCount = qRound64(estimatedFrameCount);
            result.frameCountSource = FrameCountSource::Estimated;
        }
    }

    *mediaInfo = result;
    return true;
}
