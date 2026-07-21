#include "transcode/VideoTranscodeService.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QProcess>
#include <QRegularExpression>
#include <QTimer>
#include <QUuid>

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace
{
constexpr auto kTemporaryDirectoryPrefix = ".videomagic-transcode-";
constexpr qint64 kBaseDurationToleranceUs = 250000;

bool parseStrictInteger(const QString &text, qint64 *value)
{
    if (text.isEmpty()) {
        return false;
    }

    qsizetype digitIndex = 0;
    if (text.front() == QLatin1Char('-')) {
        if (text.size() == 1) {
            return false;
        }
        digitIndex = 1;
    }
    for (; digitIndex < text.size(); ++digitIndex) {
        if (!text.at(digitIndex).isDigit()) {
            return false;
        }
    }

    bool isValid = false;
    const qint64 parsedValue = text.toLongLong(&isValid);
    if (!isValid) {
        return false;
    }
    *value = parsedValue;
    return true;
}

bool parseSecondsToMicroseconds(const QString &text, qint64 *value)
{
    bool isValid = false;
    const double seconds = text.toDouble(&isValid);
    if (!isValid || !std::isfinite(seconds) || seconds < 0.0
        || seconds > static_cast<double>(
                          std::numeric_limits<qint64>::max())
                / 1000000.0) {
        return false;
    }

    const long double microseconds = static_cast<long double>(seconds)
        * 1000000.0L;
    if (microseconds
        > static_cast<long double>(std::numeric_limits<qint64>::max())) {
        return false;
    }
    *value = static_cast<qint64>(std::llround(microseconds));
    return *value >= 0;
}

double parseFrameRate(const QString &text)
{
    const qsizetype separatorIndex = text.indexOf(QLatin1Char('/'));
    if (separatorIndex <= 0 || separatorIndex + 1 >= text.size()) {
        return 0.0;
    }

    bool isNumeratorValid = false;
    bool isDenominatorValid = false;
    const double numerator = text.first(separatorIndex).toDouble(
        &isNumeratorValid);
    const double denominator = text.sliced(separatorIndex + 1).toDouble(
        &isDenominatorValid);
    if (!isNumeratorValid || !isDenominatorValid
        || !std::isfinite(numerator) || !std::isfinite(denominator)
        || numerator <= 0.0 || denominator <= 0.0) {
        return 0.0;
    }
    return numerator / denominator;
}

qint64 jsonInteger(const QJsonValue &value)
{
    if (value.isString()) {
        qint64 parsedValue = -1;
        return parseStrictInteger(value.toString(), &parsedValue)
            ? parsedValue
            : -1;
    }
    if (!value.isDouble()) {
        return -1;
    }
    const double numericValue = value.toDouble();
    if (!std::isfinite(numericValue)
        || numericValue < 0.0
        || numericValue
            > static_cast<double>(std::numeric_limits<qint64>::max())) {
        return -1;
    }
    const qint64 integerValue = static_cast<qint64>(numericValue);
    return static_cast<double>(integerValue) == numericValue
        ? integerValue
        : -1;
}

qint64 durationUs(const QJsonObject &object)
{
    qint64 parsedDurationUs = 0;
    return parseSecondsToMicroseconds(
               object.value(QStringLiteral("duration")).toString(),
               &parsedDurationUs)
        ? parsedDurationUs
        : 0;
}

int normalizedRotation(int rotation)
{
    int normalized = rotation % 360;
    if (normalized < 0) {
        normalized += 360;
    }
    return normalized;
}

bool isRightAngleRotation(int rotation)
{
    const int normalized = normalizedRotation(rotation);
    return normalized == 0 || normalized == 90
        || normalized == 180 || normalized == 270;
}

int effectiveWidth(int width, int height, int rotation)
{
    const int normalized = normalizedRotation(rotation);
    return normalized == 90 || normalized == 270 ? height : width;
}

int effectiveHeight(int width, int height, int rotation)
{
    const int normalized = normalizedRotation(rotation);
    return normalized == 90 || normalized == 270 ? width : height;
}

bool isLikelyVfr(double averageFrameRate, double referenceFrameRate)
{
    return averageFrameRate > 0.0
        && referenceFrameRate > 0.0
        && std::abs(averageFrameRate - referenceFrameRate) > 0.01;
}

bool sampledTimesAreVfr(const QVector<qint64> &frameTimesUs)
{
    qint64 minimumIntervalUs = std::numeric_limits<qint64>::max();
    qint64 maximumIntervalUs = 0;
    int validIntervalCount = 0;
    for (qsizetype index = 1; index < frameTimesUs.size(); ++index) {
        const qint64 intervalUs = frameTimesUs.at(index)
            - frameTimesUs.at(index - 1);
        if (intervalUs <= 0) {
            continue;
        }
        minimumIntervalUs = qMin(minimumIntervalUs, intervalUs);
        maximumIntervalUs = qMax(maximumIntervalUs, intervalUs);
        ++validIntervalCount;
    }
    return validIntervalCount >= 2
        && maximumIntervalUs - minimumIntervalUs > 1000;
}

bool hasEnoughSampledIntervals(const QVector<qint64> &frameTimesUs)
{
    int validIntervalCount = 0;
    for (qsizetype index = 1; index < frameTimesUs.size(); ++index) {
        if (frameTimesUs.at(index) > frameTimesUs.at(index - 1)
            && ++validIntervalCount >= 2) {
            return true;
        }
    }
    return false;
}

qint64 absoluteDifference(qint64 left, qint64 right)
{
    return left >= right ? left - right : right - left;
}

QString processDiagnostic(const QByteArray &standardError,
                          const QString &fallbackMessage)
{
    const QString diagnostic = QString::fromUtf8(standardError).trimmed();
    return diagnostic.isEmpty() ? fallbackMessage : diagnostic;
}

bool pathsEqual(const QString &left, const QString &right)
{
    return QString::compare(QDir::cleanPath(left),
                            QDir::cleanPath(right),
                            Qt::CaseInsensitive) == 0;
}
}

VideoTranscodeService::VideoTranscodeService(
    const QString &ffmpegPath,
    const QString &ffprobePath,
    QObject *parent)
    : QObject(parent)
    , m_process(new QProcess(this))
    , m_stallTimer(new QTimer(this))
    , m_forceKillTimer(new QTimer(this))
    , m_ffmpegPath(QFileInfo(ffmpegPath).absoluteFilePath())
    , m_ffprobePath(QFileInfo(ffprobePath).absoluteFilePath())
{
    m_stallTimer->setSingleShot(true);
    m_forceKillTimer->setSingleShot(true);
    m_process->setProcessChannelMode(QProcess::SeparateChannels);

    connect(m_process, &QProcess::readyReadStandardOutput,
            this, &VideoTranscodeService::handleStandardOutput);
    connect(m_process, &QProcess::readyReadStandardError,
            this, &VideoTranscodeService::handleStandardError);
    connect(m_process, &QProcess::finished,
            this, &VideoTranscodeService::handleProcessFinished);
    connect(m_process, &QProcess::errorOccurred,
            this, &VideoTranscodeService::handleProcessError);
    connect(m_stallTimer, &QTimer::timeout,
            this, &VideoTranscodeService::handleStallTimeout);
    connect(m_forceKillTimer, &QTimer::timeout,
            this, &VideoTranscodeService::handleForceKillTimeout);
}

VideoTranscodeService::~VideoTranscodeService()
{
    m_stallTimer->stop();
    m_forceKillTimer->stop();
    disconnect(m_process, nullptr, this, nullptr);
    if (m_process->state() != QProcess::NotRunning) {
        m_process->kill();
    }
    delete m_process;
    m_process = nullptr;
    removeTemporaryDirectory(m_activeTask);
}

void VideoTranscodeService::transcode(
    const VideoTranscodeRequest &request)
{
    PendingRequest pendingRequest;
    pendingRequest.request = request;
    pendingRequest.requestId = ++m_requestSequence;
    m_latestRequestId = pendingRequest.requestId;

    if (isRunning()) {
        m_pendingRequest = pendingRequest;
        m_hasPendingRequest = true;
        if (m_stopReason == StopReason::None) {
            stopActiveTask(StopReason::Superseded);
        }
        return;
    }

    startRequest(pendingRequest);
}

void VideoTranscodeService::cancel()
{
    m_pendingRequest = PendingRequest{};
    m_hasPendingRequest = false;
    if (!isRunning()) {
        return;
    }
    stopActiveTask(StopReason::Canceled);
}

bool VideoTranscodeService::isRunning() const
{
    return m_state != State::Idle;
}

void VideoTranscodeService::handleStandardOutput()
{
    const QByteArray output = m_process->readAllStandardOutput();
    if (m_stopReason != StopReason::None || output.isEmpty()) {
        return;
    }

    if (m_processStage == ProcessStage::ProbingInput
        || m_processStage == ProcessStage::ValidatingOutput) {
        m_probeOutput.append(output);
        if (m_probeOutput.size() > kMaximumProbeOutputBytes) {
            m_processErrorMessage = tr("ffprobe输出超过1 MiB安全上限。");
            stopActiveTask(StopReason::ProcessError);
            return;
        }
        restartStallTimer();
        return;
    }

    m_outputBuffer.append(output);
    processProgressBuffer(false);
}

void VideoTranscodeService::handleStandardError()
{
    m_standardError.append(m_process->readAllStandardError());
    if (m_standardError.size() > kMaximumStandardErrorBytes) {
        m_standardError.remove(
            0,
            m_standardError.size() - kMaximumStandardErrorBytes);
    }
}

void VideoTranscodeService::handleProcessFinished(int exitCode)
{
    m_stallTimer->stop();
    m_forceKillTimer->stop();
    handleStandardOutput();
    handleStandardError();
    if (m_stopReason == StopReason::None
        && m_processStage == ProcessStage::Encoding) {
        processProgressBuffer(true);
    }

    if (m_stopReason != StopReason::None
        || m_activeTask.requestId != m_latestRequestId) {
        finishStoppedTask();
        return;
    }

    if (m_process->exitStatus() != QProcess::NormalExit || exitCode != 0) {
        QString stageName;
        switch (m_processStage) {
        case ProcessStage::ProbingInput:
            stageName = tr("输入探测");
            break;
        case ProcessStage::Encoding:
            stageName = tr("视频编码");
            break;
        case ProcessStage::ValidatingOutput:
            stageName = tr("输出验证");
            break;
        case ProcessStage::None:
            stageName = tr("外部工具");
            break;
        }
        finishFailedTask(processDiagnostic(
            m_standardError,
            tr("%1异常退出，退出码为%2。")
                .arg(stageName)
                .arg(exitCode)));
        return;
    }

    switch (m_processStage) {
    case ProcessStage::ProbingInput: {
        QString errorMessage;
        if (!parseMediaDescription(m_probeOutput,
                                   &m_activeTask.input,
                                   &errorMessage)
            || !validateInputDescription(&m_activeTask,
                                         &errorMessage)
            || !createTemporaryDirectory(&m_activeTask,
                                         &errorMessage)) {
            finishFailedTask(errorMessage);
            return;
        }
        startEncoding();
        return;
    }
    case ProcessStage::Encoding:
        if (!m_receivedProgressEnd) {
            finishFailedTask(
                tr("FFmpeg正常退出但未收到完整progress=end进度块。"));
            return;
        }
        startOutputValidation();
        return;
    case ProcessStage::ValidatingOutput: {
        MediaDescription outputDescription;
        VideoTranscodeResult result;
        QString errorMessage;
        if (!parseMediaDescription(m_probeOutput,
                                   &outputDescription,
                                   &errorMessage)
            || !validateOutputDescription(m_activeTask,
                                          outputDescription,
                                          &result,
                                          &errorMessage)) {
            finishFailedTask(errorMessage);
            return;
        }
        finishSuccessfulTask(result);
        return;
    }
    case ProcessStage::None:
        finishFailedTask(tr("内部进程阶段无效。"));
        return;
    }
}

void VideoTranscodeService::handleProcessError()
{
    if (m_process->error() == QProcess::FailedToStart
        && m_process->state() == QProcess::NotRunning) {
        m_stallTimer->stop();
        m_forceKillTimer->stop();
        if (m_stopReason != StopReason::None) {
            finishStoppedTask();
            return;
        }
        finishFailedTask(
            tr("无法启动外部工具：%1").arg(m_process->errorString()));
        return;
    }

    if (m_stopReason != StopReason::None) {
        return;
    }
    m_processErrorMessage = tr("外部工具运行错误：%1")
                                .arg(m_process->errorString());
    stopActiveTask(StopReason::ProcessError);
}

void VideoTranscodeService::handleStallTimeout()
{
    if (m_process->state() != QProcess::NotRunning) {
        stopActiveTask(StopReason::TimedOut);
    }
}

void VideoTranscodeService::handleForceKillTimeout()
{
    if (m_process->state() != QProcess::NotRunning) {
        m_process->kill();
    }
}

bool VideoTranscodeService::validateRequest(
    const VideoTranscodeRequest &request,
    TranscodeTask *task,
    QString *errorMessage) const
{
    const QFileInfo ffmpegInfo(m_ffmpegPath);
    const QFileInfo ffprobeInfo(m_ffprobePath);
    if (!ffmpegInfo.exists() || !ffmpegInfo.isFile()
        || !ffmpegInfo.isReadable()) {
        *errorMessage = tr("ffmpeg不存在、不是普通文件或不可读：%1")
                            .arg(m_ffmpegPath);
        return false;
    }
    if (!ffprobeInfo.exists() || !ffprobeInfo.isFile()
        || !ffprobeInfo.isReadable()) {
        *errorMessage = tr("ffprobe不存在、不是普通文件或不可读：%1")
                            .arg(m_ffprobePath);
        return false;
    }

    const QFileInfo inputInfo(request.inputFilePath);
    if (!inputInfo.exists() || !inputInfo.isFile()
        || !inputInfo.isReadable() || inputInfo.size() <= 0) {
        *errorMessage = tr("输入视频不存在、不可读或为空。");
        return false;
    }
    if (request.outputFilePath.trimmed().isEmpty()) {
        *errorMessage = tr("输出路径不能为空。");
        return false;
    }

    const QString absoluteInputPath = QDir::cleanPath(
        inputInfo.absoluteFilePath());
    const QFileInfo outputInfo(request.outputFilePath);
    const QString absoluteOutputPath = QDir::cleanPath(
        outputInfo.absoluteFilePath());
    if (pathsEqual(absoluteInputPath, absoluteOutputPath)) {
        *errorMessage = tr("输入文件和输出文件不能是同一个文件。");
        return false;
    }

    const QString suffix = outputInfo.suffix().toLower();
    if (suffix != QStringLiteral("mp4")
        && suffix != QStringLiteral("mkv")
        && suffix != QStringLiteral("mov")) {
        *errorMessage = tr("输出后缀只允许.mp4、.mkv或.mov。");
        return false;
    }
    if (QFileInfo::exists(absoluteOutputPath)) {
        *errorMessage = tr("正式输出文件已经存在，服务不会覆盖。");
        return false;
    }
    const QFileInfo outputParentInfo(
        QFileInfo(absoluteOutputPath).absolutePath());
    if (!outputParentInfo.exists() || !outputParentInfo.isDir()
        || !outputParentInfo.isWritable()) {
        *errorMessage = tr("输出父目录不存在、不是目录或不可写。");
        return false;
    }

    const bool keepsResolution = request.targetWidth == 0
        && request.targetHeight == 0;
    if (!keepsResolution) {
        if (request.targetWidth <= 0 || request.targetHeight <= 0) {
            *errorMessage = tr("目标宽高必须同时为0或同时为正数。");
            return false;
        }
        if (request.targetWidth > 3840 || request.targetHeight > 2160) {
            *errorMessage = tr("目标分辨率不得超过3840×2160。");
            return false;
        }
        if (request.targetWidth % 2 != 0
            || request.targetHeight % 2 != 0) {
            *errorMessage = tr("目标宽高必须为偶数。");
            return false;
        }
    }

    if (!std::isfinite(request.targetFrameRate)) {
        *errorMessage = tr("目标帧率不能是NaN或无穷大。");
        return false;
    }
    if (request.targetFrameRate != 0.0
        && (request.targetFrameRate < 1.0
            || request.targetFrameRate > 240.0)) {
        *errorMessage = tr("目标帧率必须为0或位于1～240 FPS。");
        return false;
    }

    task->request = request;
    task->request.inputFilePath = absoluteInputPath;
    task->request.outputFilePath = absoluteOutputPath;
    return true;
}

bool VideoTranscodeService::parseMediaDescription(
    const QByteArray &probeOutput,
    MediaDescription *description,
    QString *errorMessage) const
{
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(
        probeOutput, &parseError);
    if (parseError.error != QJsonParseError::NoError
        || !document.isObject()) {
        *errorMessage = tr("ffprobe JSON解析失败：%1")
                            .arg(parseError.errorString());
        return false;
    }

    const QJsonObject root = document.object();
    const QJsonArray streams = root.value(QStringLiteral("streams"))
                                   .toArray();
    int videoOrdinal = 0;
    int audioOrdinal = 0;
    bool hasSelectedVideo = false;
    bool hasSelectedAudio = false;
    for (const QJsonValue &streamValue : streams) {
        const QJsonObject stream = streamValue.toObject();
        const QString codecType = stream.value(
            QStringLiteral("codec_type")).toString();
        if (codecType == QStringLiteral("video")) {
            ++description->videoStreamCount;
            const int width = stream.value(QStringLiteral("width")).toInt();
            const int height = stream.value(QStringLiteral("height")).toInt();
            if (!hasSelectedVideo && width > 0 && height > 0) {
                hasSelectedVideo = true;
                description->videoStreamIndex = stream.value(
                    QStringLiteral("index")).toInt(-1);
                description->videoStreamOrdinal = videoOrdinal;
                description->videoCodec = stream.value(
                    QStringLiteral("codec_name")).toString();
                description->pixelFormat = stream.value(
                    QStringLiteral("pix_fmt")).toString();
                description->colorTransfer = stream.value(
                    QStringLiteral("color_transfer")).toString();
                description->width = width;
                description->height = height;
                description->averageFrameRate = parseFrameRate(
                    stream.value(QStringLiteral("avg_frame_rate"))
                        .toString());
                description->referenceFrameRate = parseFrameRate(
                    stream.value(QStringLiteral("r_frame_rate"))
                        .toString());
                description->videoDurationUs = durationUs(stream);
                description->videoPacketCount = jsonInteger(
                    stream.value(QStringLiteral("nb_read_packets")));
                if (description->videoPacketCount < 0) {
                    description->videoPacketCount = jsonInteger(
                        stream.value(QStringLiteral("nb_frames")));
                }

                const QJsonObject tags = stream.value(
                    QStringLiteral("tags")).toObject();
                bool isRotationValid = false;
                const int tagRotation = tags.value(
                    QStringLiteral("rotate")).toString().toInt(
                        &isRotationValid);
                if (isRotationValid) {
                    description->rotation = tagRotation;
                }
                const QJsonArray sideDataList = stream.value(
                    QStringLiteral("side_data_list")).toArray();
                for (const QJsonValue &sideDataValue : sideDataList) {
                    const QJsonObject sideData = sideDataValue.toObject();
                    if (sideData.contains(QStringLiteral("rotation"))) {
                        description->rotation = sideData.value(
                            QStringLiteral("rotation")).toInt();
                        break;
                    }
                }
            }
            ++videoOrdinal;
            continue;
        }

        if (codecType == QStringLiteral("audio")) {
            ++description->audioStreamCount;
            if (!hasSelectedAudio) {
                hasSelectedAudio = true;
                description->hasAudio = true;
                description->audioStreamOrdinal = audioOrdinal;
                description->audioCodec = stream.value(
                    QStringLiteral("codec_name")).toString();
                description->audioSampleRate = stream.value(
                    QStringLiteral("sample_rate")).toString().toInt();
                description->audioChannels = stream.value(
                    QStringLiteral("channels")).toInt();
                description->audioDurationUs = durationUs(stream);
            }
            ++audioOrdinal;
        }
    }

    const QJsonArray frames = root.value(QStringLiteral("frames"))
                                  .toArray();
    for (const QJsonValue &frameValue : frames) {
        const QJsonObject frame = frameValue.toObject();
        if (frame.value(QStringLiteral("media_type")).toString()
                != QStringLiteral("video")
            || frame.value(QStringLiteral("stream_index")).toInt(-1)
                != description->videoStreamIndex) {
            continue;
        }
        qint64 frameTimeUs = 0;
        QString timeText = frame.value(
            QStringLiteral("best_effort_timestamp_time")).toString();
        if (timeText.isEmpty()) {
            timeText = frame.value(QStringLiteral("pts_time")).toString();
        }
        if (parseSecondsToMicroseconds(timeText, &frameTimeUs)) {
            description->sampledVideoFrameTimesUs.append(frameTimeUs);
        }
    }

    const QJsonObject format = root.value(QStringLiteral("format"))
                                   .toObject();
    description->containerFormat = format.value(
        QStringLiteral("format_name")).toString();
    description->majorBrand = format.value(QStringLiteral("tags"))
                                  .toObject()
                                  .value(QStringLiteral("major_brand"))
                                  .toString();
    description->durationUs = durationUs(format);
    if (description->durationUs <= 0) {
        description->durationUs = description->videoDurationUs;
    }
    description->isLikelyVfr = hasEnoughSampledIntervals(
        description->sampledVideoFrameTimesUs)
        ? sampledTimesAreVfr(description->sampledVideoFrameTimesUs)
        : isLikelyVfr(description->averageFrameRate,
                      description->referenceFrameRate);
    return true;
}

bool VideoTranscodeService::validateInputDescription(
    TranscodeTask *task,
    QString *errorMessage) const
{
    const MediaDescription &input = task->input;
    if (input.videoStreamOrdinal < 0
        || input.width <= 0 || input.height <= 0) {
        *errorMessage = tr("输入文件中没有有效视频流。");
        return false;
    }
    if (input.durationUs <= 0) {
        *errorMessage = tr("输入视频时长缺失或无效。");
        return false;
    }
    const QString transfer = input.colorTransfer.toLower();
    if (transfer == QStringLiteral("smpte2084")
        || transfer == QStringLiteral("arib-std-b67")) {
        *errorMessage = tr("第一版不支持HDR输入，已拒绝HDR到SDR静默转换。");
        return false;
    }
    if (!isRightAngleRotation(input.rotation)) {
        *errorMessage = tr("第一版不支持非90度倍数的视频旋转信息。");
        return false;
    }

    const int inputWidth = effectiveWidth(input.width,
                                          input.height,
                                          input.rotation);
    const int inputHeight = effectiveHeight(input.width,
                                            input.height,
                                            input.rotation);
    const bool keepsResolution = task->request.targetWidth == 0;
    if (keepsResolution
        && (inputWidth % 2 != 0 || inputHeight % 2 != 0)) {
        *errorMessage = tr("保持原分辨率时，奇数宽高无法输出yuv420p。");
        return false;
    }

    if (!keepsResolution) {
        const double scale = std::min(
            static_cast<double>(task->request.targetWidth) / inputWidth,
            static_cast<double>(task->request.targetHeight) / inputHeight);
        task->isUpscaling = scale > 1.0 + 0.000001;
    }
    return true;
}

bool VideoTranscodeService::validateOutputDescription(
    const TranscodeTask &task,
    const MediaDescription &output,
    VideoTranscodeResult *result,
    QString *errorMessage) const
{
    const qint64 outputFrameCount = output.videoPacketCount > 0
        ? output.videoPacketCount
        : m_lastReportedFrame;
    const QFileInfo temporaryOutputInfo(task.temporaryOutputPath);
    if (output.videoStreamCount != 1
        || output.videoStreamOrdinal < 0
        || outputFrameCount <= 0
        || !temporaryOutputInfo.exists()
        || !temporaryOutputInfo.isFile()
        || temporaryOutputInfo.size() <= 0) {
        *errorMessage = tr("输出必须恰好包含一路非空视频流。");
        return false;
    }
    if (output.videoCodec.compare(QStringLiteral("h264"),
                                  Qt::CaseInsensitive) != 0) {
        *errorMessage = tr("输出视频编码不是H.264。");
        return false;
    }
    if (output.pixelFormat.compare(QStringLiteral("yuv420p"),
                                   Qt::CaseInsensitive) != 0) {
        *errorMessage = tr("输出像素格式不是yuv420p。");
        return false;
    }

    const QString suffix = QFileInfo(task.request.outputFilePath)
                               .suffix().toLower();
    const QString format = output.containerFormat.toLower();
    const QString brand = output.majorBrand.toLower();
    const bool containerMatches = suffix == QStringLiteral("mkv")
        ? format.contains(QStringLiteral("matroska"))
        : format.contains(QStringLiteral("mov"))
            || format.contains(QStringLiteral("mp4"));
    const bool brandMatches = suffix == QStringLiteral("mov")
        ? brand.startsWith(QStringLiteral("qt"))
        : suffix != QStringLiteral("mp4")
            || !brand.startsWith(QStringLiteral("qt"));
    if (!containerMatches || !brandMatches) {
        *errorMessage = tr("输出容器与目标文件后缀不匹配。");
        return false;
    }

    const int inputWidth = effectiveWidth(task.input.width,
                                          task.input.height,
                                          task.input.rotation);
    const int inputHeight = effectiveHeight(task.input.width,
                                            task.input.height,
                                            task.input.rotation);
    if (task.request.targetWidth == 0) {
        if (output.width != inputWidth || output.height != inputHeight) {
            *errorMessage = tr("保持原分辨率任务的输出尺寸发生变化。");
            return false;
        }
    } else {
        if (output.width <= 0 || output.height <= 0
            || output.width > task.request.targetWidth
            || output.height > task.request.targetHeight
            || output.width % 2 != 0 || output.height % 2 != 0) {
            *errorMessage = tr("输出尺寸未满足目标边界和偶数要求。");
            return false;
        }
        const double inputAspect = static_cast<double>(inputWidth)
            / inputHeight;
        const double outputAspect = static_cast<double>(output.width)
            / output.height;
        if (std::abs(inputAspect - outputAspect) / inputAspect > 0.01) {
            *errorMessage = tr("输出尺寸没有保持原始宽高比。");
            return false;
        }
    }

    if (task.request.targetFrameRate > 0.0
        && (output.averageFrameRate <= 0.0
            || std::abs(output.averageFrameRate
                        - task.request.targetFrameRate) > 0.05)) {
        *errorMessage = tr("输出平均帧率未达到指定目标帧率。");
        return false;
    }
    if (task.request.targetFrameRate == 0.0
        && task.input.isLikelyVfr
        && !output.isLikelyVfr) {
        *errorMessage = tr("VFR输入在保持帧率任务中被错误转换为CFR。");
        return false;
    }

    qint64 durationToleranceUs = kBaseDurationToleranceUs;
    if (task.request.targetFrameRate > 0.0) {
        const qint64 twoFramesUs = static_cast<qint64>(std::ceil(
            2000000.0 / task.request.targetFrameRate));
        durationToleranceUs = qMax(durationToleranceUs, twoFramesUs);
    }
    if (output.durationUs <= 0
        || absoluteDifference(output.durationUs, task.input.durationUs)
            > durationToleranceUs) {
        *errorMessage = tr("输出总时长与输入时长差异超过%1毫秒。")
                            .arg(durationToleranceUs / 1000);
        return false;
    }

    if (task.input.hasAudio) {
        if (output.audioStreamCount != 1
            || !output.hasAudio
            || output.audioCodec.compare(QStringLiteral("aac"),
                                         Qt::CaseInsensitive) != 0) {
            *errorMessage = tr("有声输入的输出必须恰好包含一路AAC音频。");
            return false;
        }
        if (output.audioDurationUs > 0 && output.videoDurationUs > 0
            && absoluteDifference(output.audioDurationUs,
                                  output.videoDurationUs)
                > durationToleranceUs) {
            *errorMessage = tr("输出音频与视频时长存在明显错位。");
            return false;
        }
    } else if (output.audioStreamCount != 0 || output.hasAudio) {
        *errorMessage = tr("无音频输入的输出不应包含音频流。");
        return false;
    }

    result->inputFilePath = task.request.inputFilePath;
    result->outputFilePath = task.request.outputFilePath;
    result->containerFormat = output.containerFormat;
    result->inputWidth = inputWidth;
    result->inputHeight = inputHeight;
    result->outputWidth = output.width;
    result->outputHeight = output.height;
    result->outputFrameRate = output.averageFrameRate;
    result->inputDurationUs = task.input.durationUs;
    result->outputDurationUs = output.durationUs;
    result->videoDurationUs = output.videoDurationUs;
    result->audioDurationUs = output.audioDurationUs;
    result->outputFrameCount = outputFrameCount;
    result->inputHasAudio = task.input.hasAudio;
    result->outputHasAudio = output.hasAudio;
    result->isUpscaling = task.isUpscaling;
    result->inputLikelyVfr = task.input.isLikelyVfr;
    result->outputLikelyVfr = output.isLikelyVfr;
    return true;
}

bool VideoTranscodeService::createTemporaryDirectory(
    TranscodeTask *task,
    QString *errorMessage) const
{
    const QFileInfo outputInfo(task->request.outputFilePath);
    QDir parentDirectory(outputInfo.absolutePath());
    const QString directoryName = QString::fromLatin1(
        kTemporaryDirectoryPrefix)
        + QUuid::createUuid().toString(QUuid::WithoutBraces);
    const QString temporaryDirectory = parentDirectory.filePath(
        directoryName);
    if (QFileInfo::exists(temporaryDirectory)
        || !parentDirectory.mkdir(directoryName)) {
        *errorMessage = tr("无法创建转码临时目录。");
        return false;
    }

    task->temporaryDirectory = temporaryDirectory;
    task->temporaryOutputPath = QDir(temporaryDirectory).filePath(
        QStringLiteral("temporary.%1").arg(outputInfo.suffix().toLower()));
    return true;
}

bool VideoTranscodeService::commitOutput(TranscodeTask *task,
                                         QString *errorMessage) const
{
    const QFileInfo temporaryInfo(task->temporaryOutputPath);
    if (!temporaryInfo.exists() || !temporaryInfo.isFile()
        || temporaryInfo.size() <= 0) {
        *errorMessage = tr("已验证的转码临时输出不存在或为空。");
        return false;
    }
    if (QFileInfo::exists(task->request.outputFilePath)) {
        *errorMessage = tr("提交前正式输出已出现，服务不会覆盖。");
        return false;
    }
    if (!QFile::rename(task->temporaryOutputPath,
                       task->request.outputFilePath)) {
        *errorMessage = tr("无法将已验证输出提交到正式路径。");
        return false;
    }

    QDir temporaryDirectory(task->temporaryDirectory);
    if (!temporaryDirectory.removeRecursively()) {
        QFile::remove(task->request.outputFilePath);
        *errorMessage = tr("提交后无法清理临时目录，已回滚正式输出。");
        return false;
    }
    task->temporaryDirectory.clear();
    task->temporaryOutputPath.clear();
    return true;
}

bool VideoTranscodeService::removeTemporaryDirectory(
    const TranscodeTask &task) const
{
    if (task.temporaryDirectory.isEmpty()) {
        return true;
    }
    const QFileInfo directoryInfo(task.temporaryDirectory);
    if (!directoryInfo.exists()) {
        return true;
    }
    const QString directoryName = directoryInfo.fileName();
    if (!directoryInfo.isDir()
        || !directoryName.startsWith(QString::fromLatin1(
            kTemporaryDirectoryPrefix))) {
        return false;
    }
    return QDir(task.temporaryDirectory).removeRecursively();
}

void VideoTranscodeService::startRequest(
    const PendingRequest &request)
{
    TranscodeTask task;
    QString errorMessage;
    if (!validateRequest(request.request, &task, &errorMessage)) {
        if (request.requestId == m_latestRequestId) {
            emit transcodeFailed(request.request, errorMessage);
        }
        startPendingRequest();
        return;
    }

    task.requestId = request.requestId;
    m_activeTask = std::move(task);
    m_stopReason = StopReason::None;
    startInputProbe();
}

void VideoTranscodeService::startPendingRequest()
{
    if (!m_hasPendingRequest
        || m_pendingRequest.requestId != m_latestRequestId) {
        m_pendingRequest = PendingRequest{};
        m_hasPendingRequest = false;
        return;
    }
    const PendingRequest request = m_pendingRequest;
    m_pendingRequest = PendingRequest{};
    m_hasPendingRequest = false;
    startRequest(request);
}

void VideoTranscodeService::startInputProbe()
{
    const QStringList arguments{
        QStringLiteral("-v"), QStringLiteral("error"),
        QStringLiteral("-show_streams"),
        QStringLiteral("-show_format"),
        QStringLiteral("-show_frames"),
        QStringLiteral("-read_intervals"), QStringLiteral("%+5"),
        QStringLiteral("-show_entries"),
        QStringLiteral(
            "stream=index,codec_type,codec_name,pix_fmt,width,height,"
            "avg_frame_rate,r_frame_rate,duration,color_transfer,"
            "sample_rate,channels,nb_frames,nb_read_packets:"
            "stream_tags=rotate:stream_side_data=rotation:"
            "frame=stream_index,media_type,best_effort_timestamp_time,pts_time:"
            "format=format_name,duration:format_tags=major_brand"),
        QStringLiteral("-of"), QStringLiteral("json"),
        m_activeTask.request.inputFilePath
    };
    startProcess(ProcessStage::ProbingInput,
                 m_ffprobePath,
                 arguments);
}

void VideoTranscodeService::startEncoding()
{
    const quint64 requestId = m_activeTask.requestId;
    startProcess(ProcessStage::Encoding,
                 m_ffmpegPath,
                 encodingArguments());
    if (m_activeTask.requestId != requestId
        || m_processStage != ProcessStage::Encoding
        || m_stopReason != StopReason::None) {
        return;
    }
    emit transcodeStarted(m_activeTask.request,
                          m_activeTask.input.durationUs,
                          m_activeTask.isUpscaling);
}

void VideoTranscodeService::startOutputValidation()
{
    const QStringList arguments{
        QStringLiteral("-v"), QStringLiteral("error"),
        QStringLiteral("-show_streams"),
        QStringLiteral("-show_format"),
        QStringLiteral("-show_frames"),
        QStringLiteral("-read_intervals"), QStringLiteral("%+5"),
        QStringLiteral("-show_entries"),
        QStringLiteral(
            "stream=index,codec_type,codec_name,pix_fmt,width,height,"
            "avg_frame_rate,r_frame_rate,duration,color_transfer,"
            "sample_rate,channels,nb_frames,nb_read_packets:"
            "stream_tags=rotate:stream_side_data=rotation:"
            "frame=stream_index,media_type,best_effort_timestamp_time,pts_time:"
            "format=format_name,duration:format_tags=major_brand"),
        QStringLiteral("-of"), QStringLiteral("json"),
        m_activeTask.temporaryOutputPath
    };
    startProcess(ProcessStage::ValidatingOutput,
                 m_ffprobePath,
                 arguments);
}

void VideoTranscodeService::startProcess(
    ProcessStage stage,
    const QString &program,
    const QStringList &arguments)
{
    m_processStage = stage;
    switch (stage) {
    case ProcessStage::ProbingInput:
        m_state = State::Probing;
        break;
    case ProcessStage::Encoding:
        m_state = State::Encoding;
        break;
    case ProcessStage::ValidatingOutput:
        m_state = State::Validating;
        break;
    case ProcessStage::None:
        m_state = State::Idle;
        break;
    }
    m_outputBuffer.clear();
    m_probeOutput.clear();
    m_standardError.clear();
    m_processErrorMessage.clear();
    m_progressBlockFrame = -1;
    m_progressBlockOutputTimeUs = -1;
    m_receivedProgressEnd = false;
    m_process->setProgram(program);
    m_process->setArguments(arguments);
    m_process->start();
    m_stallTimer->start(kStallTimeoutMs);
}

QStringList VideoTranscodeService::encodingArguments() const
{
    QStringList arguments{
        QStringLiteral("-v"), QStringLiteral("error"),
        QStringLiteral("-nostdin"),
        QStringLiteral("-progress"), QStringLiteral("pipe:1"),
        QStringLiteral("-nostats"),
        QStringLiteral("-i"), m_activeTask.request.inputFilePath,
        QStringLiteral("-map"),
        QStringLiteral("0:v:%1").arg(
            m_activeTask.input.videoStreamOrdinal)
    };
    if (m_activeTask.input.hasAudio) {
        arguments.append({
            QStringLiteral("-map"),
            QStringLiteral("0:a:%1").arg(
                m_activeTask.input.audioStreamOrdinal)
        });
    }

    const QString filter = videoFilter();
    if (!filter.isEmpty()) {
        arguments.append({QStringLiteral("-vf"), filter});
    }
    arguments.append({
        QStringLiteral("-c:v"), QStringLiteral("libx264"),
        QStringLiteral("-preset"), QStringLiteral("medium"),
        QStringLiteral("-crf"), QStringLiteral("18"),
        QStringLiteral("-pix_fmt"), QStringLiteral("yuv420p"),
        QStringLiteral("-fps_mode"),
        m_activeTask.request.targetFrameRate > 0.0
            ? QStringLiteral("cfr")
            : QStringLiteral("passthrough")
    });
    if (m_activeTask.input.hasAudio) {
        arguments.append({
            QStringLiteral("-c:a"), QStringLiteral("aac"),
            QStringLiteral("-b:a"), QStringLiteral("192k")
        });
    } else {
        arguments.append(QStringLiteral("-an"));
    }
    arguments.append({
        QStringLiteral("-map_metadata"), QStringLiteral("0")
    });

    const QString suffix = QFileInfo(m_activeTask.request.outputFilePath)
                               .suffix().toLower();
    if (suffix == QStringLiteral("mp4")
        || suffix == QStringLiteral("mov")) {
        arguments.append({
            QStringLiteral("-movflags"), QStringLiteral("+faststart")
        });
    }
    arguments.append({
        QStringLiteral("-y"), m_activeTask.temporaryOutputPath
    });
    return arguments;
}

QString VideoTranscodeService::videoFilter() const
{
    QStringList filters;
    if (m_activeTask.request.targetWidth > 0) {
        filters.append(
            QStringLiteral(
                "scale=%1:%2:force_original_aspect_ratio=decrease:"
                "force_divisible_by=2")
                .arg(m_activeTask.request.targetWidth)
                .arg(m_activeTask.request.targetHeight));
    }
    if (m_activeTask.request.targetFrameRate > 0.0) {
        filters.append(
            QStringLiteral("fps=%1").arg(
                m_activeTask.request.targetFrameRate,
                0,
                'g',
                12));
    }
    return filters.join(QLatin1Char(','));
}

void VideoTranscodeService::finishSuccessfulTask(
    const VideoTranscodeResult &result)
{
    QString errorMessage;
    if (!commitOutput(&m_activeTask, &errorMessage)) {
        finishFailedTask(errorMessage);
        return;
    }

    const VideoTranscodeRequest request = m_activeTask.request;
    if (m_lastReportedFrame != result.outputFrameCount
        || m_lastReportedOutputTimeUs != result.inputDurationUs) {
        emit transcodeProgress(result.outputFrameCount,
                               result.inputDurationUs,
                               result.inputDurationUs);
    }
    clearActiveTask();
    emit transcodeSucceeded(request, result);
    startPendingRequest();
}

void VideoTranscodeService::finishFailedTask(const QString &message)
{
    const TranscodeTask task = m_activeTask;
    const bool isLatestRequest = task.requestId == m_latestRequestId;
    removeTemporaryDirectory(task);
    clearActiveTask();
    if (isLatestRequest) {
        emit transcodeFailed(task.request, message);
    }
    startPendingRequest();
}

void VideoTranscodeService::finishStoppedTask()
{
    const TranscodeTask task = m_activeTask;
    const StopReason stopReason = m_stopReason;
    const ProcessStage processStage = m_processStage;
    const QString processErrorMessage = m_processErrorMessage;
    const bool isLatestRequest = task.requestId == m_latestRequestId;
    removeTemporaryDirectory(task);
    clearActiveTask();

    if (isLatestRequest && stopReason == StopReason::Canceled) {
        emit transcodeCanceled(task.request);
    } else if (isLatestRequest && stopReason == StopReason::TimedOut) {
        const QString message = processStage == ProcessStage::Encoding
            ? tr("连续60秒未收到合法的FFmpeg progress=continue进度块。")
            : tr("连续60秒未收到ffprobe输出数据。");
        emit transcodeFailed(task.request, message);
    } else if (isLatestRequest
               && stopReason == StopReason::ProcessError) {
        emit transcodeFailed(
            task.request,
            processErrorMessage.isEmpty()
                ? tr("外部工具运行失败。")
                : processErrorMessage);
    }
    startPendingRequest();
}

void VideoTranscodeService::clearActiveTask()
{
    m_stallTimer->stop();
    m_forceKillTimer->stop();
    m_activeTask = TranscodeTask{};
    m_state = State::Idle;
    m_processStage = ProcessStage::None;
    m_stopReason = StopReason::None;
    m_outputBuffer.clear();
    m_probeOutput.clear();
    m_standardError.clear();
    m_processErrorMessage.clear();
    m_progressBlockFrame = -1;
    m_progressBlockOutputTimeUs = -1;
    m_lastReportedFrame = -1;
    m_lastReportedOutputTimeUs = -1;
    m_receivedProgressEnd = false;
}

void VideoTranscodeService::stopActiveTask(StopReason reason)
{
    if (!isRunning() || m_stopReason != StopReason::None) {
        return;
    }
    m_stopReason = reason;
    m_stallTimer->stop();
    m_state = State::Canceling;
    if (m_process->state() == QProcess::NotRunning) {
        finishStoppedTask();
        return;
    }
    m_process->terminate();
    m_forceKillTimer->start(kForceKillDelayMs);
}

void VideoTranscodeService::restartStallTimer()
{
    if (m_stopReason == StopReason::None
        && m_process->state() != QProcess::NotRunning) {
        m_stallTimer->start(kStallTimeoutMs);
    }
}

void VideoTranscodeService::processProgressBuffer(bool processFinalLine)
{
    while (true) {
        const qsizetype newlineIndex = m_outputBuffer.indexOf('\n');
        if (newlineIndex < 0) {
            break;
        }
        QByteArray line = m_outputBuffer.first(newlineIndex);
        m_outputBuffer.remove(0, newlineIndex + 1);
        if (line.endsWith('\r')) {
            line.chop(1);
        }
        processProgressLine(line);
    }

    if (processFinalLine && !m_outputBuffer.isEmpty()) {
        QByteArray line = m_outputBuffer;
        m_outputBuffer.clear();
        if (line.endsWith('\r')) {
            line.chop(1);
        }
        processProgressLine(line);
    }
}

void VideoTranscodeService::processProgressLine(const QByteArray &line)
{
    if (line.isEmpty()) {
        return;
    }
    const qsizetype separatorIndex = line.indexOf('=');
    if (separatorIndex <= 0) {
        return;
    }
    const QByteArray key = line.first(separatorIndex);
    const QByteArray value = line.sliced(separatorIndex + 1);
    if (key == "frame") {
        bool isValid = false;
        const qint64 frame = value.toLongLong(&isValid);
        m_progressBlockFrame = isValid && frame >= 0 ? frame : -1;
    } else if (key == "out_time_us") {
        bool isValid = false;
        const qint64 outputTimeUs = value.toLongLong(&isValid);
        m_progressBlockOutputTimeUs = isValid && outputTimeUs >= 0
            ? outputTimeUs
            : -1;
    } else if (key == "progress") {
        finishProgressBlock(value);
    }
}

void VideoTranscodeService::finishProgressBlock(const QByteArray &value)
{
    if (value == "continue") {
        if (m_progressBlockFrame >= 0
            && m_progressBlockOutputTimeUs >= 0) {
            updateProgressFromBlock();
            restartStallTimer();
        }
    } else if (value == "end") {
        m_receivedProgressEnd = true;
        if (m_progressBlockFrame >= 0
            && m_progressBlockOutputTimeUs >= 0) {
            updateProgressFromBlock();
        }
        m_stallTimer->stop();
    }
    m_progressBlockFrame = -1;
    m_progressBlockOutputTimeUs = -1;
}

void VideoTranscodeService::updateProgressFromBlock()
{
    const qint64 safeFrame = qMax<qint64>(0, m_progressBlockFrame);
    const qint64 safeOutputTimeUs = qBound<qint64>(
        0,
        m_progressBlockOutputTimeUs,
        m_activeTask.input.durationUs);
    if (safeFrame == m_lastReportedFrame
        && safeOutputTimeUs == m_lastReportedOutputTimeUs) {
        return;
    }
    m_lastReportedFrame = safeFrame;
    m_lastReportedOutputTimeUs = safeOutputTimeUs;
    emit transcodeProgress(safeFrame,
                           safeOutputTimeUs,
                           m_activeTask.input.durationUs);
}
