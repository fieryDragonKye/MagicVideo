#include "export/FrameSequenceVideoService.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QJsonValue>
#include <QProcess>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QStringConverter>
#include <QStringList>
#include <QTextStream>
#include <QTimer>
#include <QUuid>

#include <limits>
#include <utility>

namespace
{
constexpr auto kCsvHeader =
    "ui_frame,internal_index,source_time_us,sequence_time_us,duration_us,file_name";
constexpr auto kTemporaryDirectoryPrefix = ".videomagic-video-";

bool checkedAdd(qint64 left, qint64 right, qint64 *result)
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

bool checkedSubtract(qint64 left, qint64 right, qint64 *result)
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
    if (text.isEmpty() || text.startsWith(QLatin1Char('-'))) {
        return false;
    }

    const qsizetype decimalIndex = text.indexOf(QLatin1Char('.'));
    const QString secondsText = decimalIndex < 0
        ? text
        : text.first(decimalIndex);
    QString fractionText = decimalIndex < 0
        ? QString()
        : text.sliced(decimalIndex + 1);
    if (secondsText.isEmpty() || fractionText.size() > 9) {
        return false;
    }

    qint64 seconds = 0;
    if (!parseStrictInteger(secondsText, &seconds) || seconds < 0) {
        return false;
    }

    for (const QChar character : fractionText) {
        if (!character.isDigit()) {
            return false;
        }
    }

    while (fractionText.size() < 6) {
        fractionText.append(QLatin1Char('0'));
    }
    const QString microsecondText = fractionText.first(6);
    qint64 fractionUs = 0;
    if (!microsecondText.isEmpty()
        && !parseStrictInteger(microsecondText, &fractionUs)) {
        return false;
    }

    if (seconds > std::numeric_limits<qint64>::max() / 1000000) {
        return false;
    }
    const qint64 secondsUs = seconds * 1000000;
    return checkedAdd(secondsUs, fractionUs, value);
}

bool jsonInteger(const QJsonValue &value, qint64 *result)
{
    if (value.isString()) {
        return parseStrictInteger(value.toString(), result);
    }
    if (!value.isDouble()) {
        return false;
    }

    const double numericValue = value.toDouble();
    const qint64 integerValue = value.toInteger(
        std::numeric_limits<qint64>::min());
    if (integerValue == std::numeric_limits<qint64>::min()
        || static_cast<double>(integerValue) != numericValue) {
        return false;
    }
    *result = integerValue;
    return true;
}

QString ffconcatEscapedPath(const QString &path)
{
    QString escapedPath = QDir::fromNativeSeparators(path);
    escapedPath.replace(QLatin1Char('\''), QStringLiteral("'\\''"));
    return escapedPath;
}

QString durationText(qint64 durationUs)
{
    const qint64 seconds = durationUs / 1000000;
    const qint64 microseconds = durationUs % 1000000;
    return QStringLiteral("%1.%2")
        .arg(seconds)
        .arg(microseconds, 6, 10, QLatin1Char('0'));
}

QString processDiagnostic(const QByteArray &standardError,
                          const QString &fallbackMessage)
{
    const QString diagnostic = QString::fromUtf8(standardError).trimmed();
    return diagnostic.isEmpty() ? fallbackMessage : diagnostic;
}
}

FrameSequenceVideoService::FrameSequenceVideoService(
    const QString &ffmpegPath,
    const QString &ffprobePath,
    QObject *parent)
    : QObject(parent)
    , m_process(new QProcess(this))
    , m_imageValidationTimer(new QTimer(this))
    , m_stallTimer(new QTimer(this))
    , m_forceKillTimer(new QTimer(this))
    , m_ffmpegPath(QFileInfo(ffmpegPath).absoluteFilePath())
    , m_ffprobePath(QFileInfo(ffprobePath).absoluteFilePath())
{
    m_imageValidationTimer->setSingleShot(true);
    m_stallTimer->setSingleShot(true);
    m_forceKillTimer->setSingleShot(true);
    m_process->setProcessChannelMode(QProcess::SeparateChannels);

    connect(m_imageValidationTimer, &QTimer::timeout,
            this, &FrameSequenceVideoService::validateNextImage);
    connect(m_process, &QProcess::readyReadStandardOutput,
            this, &FrameSequenceVideoService::handleStandardOutput);
    connect(m_process, &QProcess::readyReadStandardError,
            this, &FrameSequenceVideoService::handleStandardError);
    connect(m_process, &QProcess::finished,
            this, &FrameSequenceVideoService::handleProcessFinished);
    connect(m_process, &QProcess::errorOccurred,
            this, &FrameSequenceVideoService::handleProcessError);
    connect(m_stallTimer, &QTimer::timeout,
            this, &FrameSequenceVideoService::handleStallTimeout);
    connect(m_forceKillTimer, &QTimer::timeout,
            this, &FrameSequenceVideoService::handleForceKillTimeout);
}

FrameSequenceVideoService::~FrameSequenceVideoService()
{
    m_imageValidationTimer->stop();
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

void FrameSequenceVideoService::createVideo(
    const QString &sequenceDirectory,
    const QString &outputFilePath)
{
    VideoRequest request;
    request.sequenceDirectory = sequenceDirectory;
    request.outputFilePath = outputFilePath;
    request.requestId = ++m_requestSequence;
    m_latestRequestId = request.requestId;

    if (isRunning()) {
        m_pendingRequest = request;
        m_hasPendingRequest = true;
        if (m_stopReason == StopReason::None) {
            stopActiveTask(StopReason::Superseded);
        }
        return;
    }

    startRequest(request);
}

void FrameSequenceVideoService::cancel()
{
    m_pendingRequest = VideoRequest{};
    m_hasPendingRequest = false;
    if (!isRunning()) {
        return;
    }

    stopActiveTask(StopReason::Canceled);
}

bool FrameSequenceVideoService::isRunning() const
{
    return m_state != State::Idle;
}

void FrameSequenceVideoService::validateNextImage()
{
    if (m_state != State::Validating
        || m_processStage != ProcessStage::None
        || m_stopReason != StopReason::None) {
        return;
    }

    if (m_imageValidationIndex >= m_activeTask.frames.size()) {
        QString errorMessage;
        if (!createTemporaryDirectory(&m_activeTask, &errorMessage)
            || !writeConcatManifest(m_activeTask, &errorMessage)) {
            finishFailedTask(errorMessage);
            return;
        }
        startEncoding();
        return;
    }

    QSize imageSize;
    QString errorMessage;
    const FrameEntry &frame = m_activeTask.frames.at(
        m_imageValidationIndex);
    if (!validateImage(frame, &imageSize, &errorMessage)) {
        finishFailedTask(errorMessage);
        return;
    }

    if (m_imageValidationIndex == 0) {
        m_activeTask.frameSize = imageSize;
    } else if (imageSize != m_activeTask.frameSize) {
        finishFailedTask(
            tr("PNG尺寸不一致：%1为%2×%3，期望%4×%5。")
                .arg(frame.fileName)
                .arg(imageSize.width())
                .arg(imageSize.height())
                .arg(m_activeTask.frameSize.width())
                .arg(m_activeTask.frameSize.height()));
        return;
    }

    ++m_imageValidationIndex;
    m_imageValidationTimer->start(0);
}

void FrameSequenceVideoService::handleStandardOutput()
{
    const QByteArray output = m_process->readAllStandardOutput();
    if (m_stopReason != StopReason::None || output.isEmpty()) {
        return;
    }

    if (m_processStage == ProcessStage::ValidatingOutput) {
        m_probeOutput.append(output);
        if (m_probeOutput.size() > kMaximumProbeOutputBytes) {
            m_processErrorMessage = tr("ffprobe验证输出超过1 MiB安全上限。");
            stopActiveTask(StopReason::ProcessError);
            return;
        }
        restartStallTimer();
        return;
    }

    m_outputBuffer.append(output);
    processProgressBuffer(false);
}

void FrameSequenceVideoService::handleStandardError()
{
    m_standardError.append(m_process->readAllStandardError());
    if (m_standardError.size() <= kMaximumStandardErrorBytes) {
        return;
    }

    m_standardError.remove(0,
                           m_standardError.size()
                               - kMaximumStandardErrorBytes);
}

void FrameSequenceVideoService::handleProcessFinished(int exitCode)
{
    m_stallTimer->stop();
    m_forceKillTimer->stop();
    handleStandardOutput();
    handleStandardError();
    if (m_stopReason == StopReason::None
        && m_processStage != ProcessStage::ValidatingOutput) {
        processProgressBuffer(true);
    }

    if (m_stopReason != StopReason::None
        || m_activeTask.requestId != m_latestRequestId) {
        finishStoppedTask();
        return;
    }

    const QProcess::ExitStatus exitStatus = m_process->exitStatus();
    if (exitStatus != QProcess::NormalExit || exitCode != 0) {
        const QString stageName = m_processStage
                == ProcessStage::ValidatingOutput
            ? tr("ffprobe验证")
            : tr("ffmpeg处理");
        finishFailedTask(processDiagnostic(
            m_standardError,
            tr("%1异常退出，退出码为%2。")
                .arg(stageName)
                .arg(exitCode)));
        return;
    }

    switch (m_processStage) {
    case ProcessStage::EncodingWithSentinel:
        startSentinelRemoval();
        return;
    case ProcessStage::RemovingSentinel:
        startOutputValidation();
        return;
    case ProcessStage::ValidatingOutput: {
        qint64 actualDurationUs = 0;
        QString errorMessage;
        if (!validateProbeOutput(m_activeTask,
                                 &actualDurationUs,
                                 &errorMessage)) {
            finishFailedTask(errorMessage);
            return;
        }
        finishSuccessfulTask(actualDurationUs);
        return;
    }
    case ProcessStage::None:
        finishFailedTask(tr("内部进程阶段无效。"));
        return;
    }
}

void FrameSequenceVideoService::handleProcessError()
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
    m_imageValidationTimer->stop();
    m_stallTimer->stop();
    m_stopReason = StopReason::ProcessError;
    m_state = State::Canceling;
    if (m_process->state() != QProcess::NotRunning) {
        m_process->terminate();
        m_forceKillTimer->start(kForceKillDelayMs);
    }
}

void FrameSequenceVideoService::handleStallTimeout()
{
    if (m_process->state() == QProcess::NotRunning) {
        return;
    }
    stopActiveTask(StopReason::TimedOut);
}

void FrameSequenceVideoService::handleForceKillTimeout()
{
    if (m_process->state() != QProcess::NotRunning) {
        m_process->kill();
    }
}

bool FrameSequenceVideoService::validateRequest(
    const VideoRequest &request,
    VideoTask *task,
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

    const QFileInfo sequenceInfo(request.sequenceDirectory);
    if (!sequenceInfo.exists() || !sequenceInfo.isDir()
        || !sequenceInfo.isReadable()) {
        *errorMessage = tr("图片序列目录不存在、不是目录或不可读。");
        return false;
    }
    const QString absoluteSequenceDirectory = QDir::cleanPath(
        sequenceInfo.absoluteFilePath());

    if (request.outputFilePath.trimmed().isEmpty()) {
        *errorMessage = tr("输出MP4路径不能为空。");
        return false;
    }
    const QFileInfo outputInfo(request.outputFilePath);
    if (outputInfo.suffix().compare(QStringLiteral("mp4"),
                                    Qt::CaseInsensitive) != 0) {
        *errorMessage = tr("输出文件扩展名必须为.mp4。");
        return false;
    }
    const QString absoluteOutputPath = QDir::cleanPath(
        outputInfo.absoluteFilePath());
    const QFileInfo absoluteOutputInfo(absoluteOutputPath);
    if (absoluteOutputInfo.exists()) {
        *errorMessage = tr("输出MP4已存在，服务不会覆盖现有文件。");
        return false;
    }
    const QFileInfo outputParentInfo(absoluteOutputInfo.absolutePath());
    if (!outputParentInfo.exists() || !outputParentInfo.isDir()
        || !outputParentInfo.isWritable()) {
        *errorMessage = tr("输出父目录不存在、不是目录或不可写。");
        return false;
    }

    task->sequenceDirectory = absoluteSequenceDirectory;
    task->outputFilePath = absoluteOutputPath;
    task->requestId = request.requestId;
    const QString csvPath = QDir(absoluteSequenceDirectory).filePath(
        QStringLiteral("frame_index.csv"));
    return readFrameIndexCsv(csvPath,
                             absoluteSequenceDirectory,
                             task,
                             errorMessage);
}

bool FrameSequenceVideoService::readFrameIndexCsv(
    const QString &csvPath,
    const QString &sequenceDirectory,
    VideoTask *task,
    QString *errorMessage) const
{
    QFile csvFile(csvPath);
    if (!csvFile.open(QIODevice::ReadOnly | QIODevice::Text)) {
        *errorMessage = tr("无法读取frame_index.csv：%1")
                            .arg(csvFile.errorString());
        return false;
    }

    QTextStream stream(&csvFile);
    stream.setEncoding(QStringConverter::Utf8);
    const QString header = stream.readLine();
    if (header != QString::fromLatin1(kCsvHeader)) {
        *errorMessage = tr("frame_index.csv表头不符合5A要求。");
        return false;
    }

    const QRegularExpression fileNamePattern(
        QStringLiteral("^frame_([0-9]{6,})\\.png$"));
    QSet<QString> fileNames;
    qint64 expectedOffsetUs = 0;
    bool hasExpectedOffset = false;
    FrameEntry previousFrame;
    bool hasPreviousFrame = false;

    while (!stream.atEnd()) {
        const QString line = stream.readLine();
        const QStringList fields = line.split(QLatin1Char(','),
                                              Qt::KeepEmptyParts);
        if (fields.size() != 6) {
            *errorMessage = tr("frame_index.csv存在非6列数据行。");
            return false;
        }

        FrameEntry frame;
        if (!parseStrictInteger(fields.at(0), &frame.uiFrame)
            || !parseStrictInteger(fields.at(1), &frame.internalIndex)
            || !parseStrictInteger(fields.at(2), &frame.sourceTimeUs)
            || !parseStrictInteger(fields.at(3), &frame.sequenceTimeUs)
            || !parseStrictInteger(fields.at(4), &frame.durationUs)) {
            *errorMessage = tr("frame_index.csv包含无效或溢出的整数。");
            return false;
        }
        frame.fileName = fields.at(5);

        qint64 convertedUiFrame = 0;
        if (frame.uiFrame <= 0 || frame.internalIndex < 0
            || !checkedAdd(frame.internalIndex, 1, &convertedUiFrame)
            || convertedUiFrame != frame.uiFrame) {
            *errorMessage = tr("UI帧号与内部序号不满足严格+1关系。");
            return false;
        }
        if (frame.sequenceTimeUs < 0 || frame.durationUs <= 0) {
            *errorMessage = tr("序列时间不得为负且帧持续时间必须为正数。");
            return false;
        }

        const QRegularExpressionMatch fileNameMatch =
            fileNamePattern.match(frame.fileName);
        if (!fileNameMatch.hasMatch()
            || frame.fileName.contains(QStringLiteral(".."))
            || frame.fileName.contains(QLatin1Char('/'))
            || frame.fileName.contains(QLatin1Char('\\'))) {
            *errorMessage = tr("PNG文件名不是安全的frame_六位以上数字.png格式。");
            return false;
        }
        qint64 fileUiFrame = 0;
        if (!parseStrictInteger(fileNameMatch.captured(1), &fileUiFrame)
            || fileUiFrame != frame.uiFrame) {
            *errorMessage = tr("PNG文件名中的帧号与ui_frame不一致。");
            return false;
        }
        const QString normalizedFileName = frame.fileName.toCaseFolded();
        if (fileNames.contains(normalizedFileName)) {
            *errorMessage = tr("frame_index.csv包含重复PNG文件名。");
            return false;
        }
        fileNames.insert(normalizedFileName);

        qint64 sourceSequenceOffsetUs = 0;
        if (!checkedSubtract(frame.sourceTimeUs,
                             frame.sequenceTimeUs,
                             &sourceSequenceOffsetUs)) {
            *errorMessage = tr("源时间与序列时间偏移计算溢出。");
            return false;
        }
        if (!hasExpectedOffset) {
            if (frame.sequenceTimeUs != 0) {
                *errorMessage = tr("第一行sequence_time_us必须为0。");
                return false;
            }
            expectedOffsetUs = sourceSequenceOffsetUs;
            hasExpectedOffset = true;
        } else if (sourceSequenceOffsetUs != expectedOffsetUs) {
            *errorMessage = tr("source_time_us与sequence_time_us偏移不恒定。");
            return false;
        }

        if (hasPreviousFrame) {
            qint64 expectedUiFrame = 0;
            qint64 expectedInternalIndex = 0;
            qint64 expectedSequenceTimeUs = 0;
            if (!checkedAdd(previousFrame.uiFrame, 1, &expectedUiFrame)
                || !checkedAdd(previousFrame.internalIndex,
                               1,
                               &expectedInternalIndex)
                || !checkedAdd(previousFrame.sequenceTimeUs,
                               previousFrame.durationUs,
                               &expectedSequenceTimeUs)) {
                *errorMessage = tr("相邻帧连续性计算发生数值溢出。");
                return false;
            }
            if (frame.uiFrame != expectedUiFrame
                || frame.internalIndex != expectedInternalIndex) {
                *errorMessage = tr("CSV帧号或内部序号不连续。");
                return false;
            }
            if (frame.sourceTimeUs <= previousFrame.sourceTimeUs
                || frame.sequenceTimeUs <= previousFrame.sequenceTimeUs) {
                *errorMessage = tr("源时间和序列时间必须严格递增。");
                return false;
            }
            if (frame.sequenceTimeUs != expectedSequenceTimeUs) {
                *errorMessage = tr("相邻sequence_time_us与duration_us不连续。");
                return false;
            }
        }

        frame.absoluteFilePath = QDir(sequenceDirectory).filePath(
            frame.fileName);
        task->frames.append(frame);
        previousFrame = frame;
        hasPreviousFrame = true;
    }

    if (stream.status() != QTextStream::Ok) {
        *errorMessage = tr("读取frame_index.csv时发生文本流错误。");
        return false;
    }
    if (task->frames.isEmpty()) {
        *errorMessage = tr("frame_index.csv没有数据行。");
        return false;
    }

    const FrameEntry &lastFrame = task->frames.constLast();
    if (!checkedAdd(lastFrame.sequenceTimeUs,
                    lastFrame.durationUs,
                    &task->totalDurationUs)
        || task->totalDurationUs <= 0) {
        *errorMessage = tr("序列总时长计算溢出或无效。");
        return false;
    }

    task->minimumFrameDurationUs = std::numeric_limits<qint64>::max();
    for (const FrameEntry &frame : std::as_const(task->frames)) {
        task->minimumFrameDurationUs = qMin(task->minimumFrameDurationUs,
                                            frame.durationUs);
    }
    return true;
}

bool FrameSequenceVideoService::validateImage(
    const FrameEntry &frame,
    QSize *imageSize,
    QString *errorMessage) const
{
    const QFileInfo imageInfo(frame.absoluteFilePath);
    if (!imageInfo.exists() || !imageInfo.isFile()
        || !imageInfo.isReadable() || imageInfo.size() <= 0) {
        *errorMessage = tr("PNG不存在、不可读或为空：%1")
                            .arg(frame.fileName);
        return false;
    }

    QImageReader reader(frame.absoluteFilePath);
    reader.setDecideFormatFromContent(true);
    if (!reader.canRead() || reader.format().toLower() != QByteArray("png")) {
        *errorMessage = tr("文件不是可读取的PNG：%1（%2）")
                            .arg(frame.fileName, reader.errorString());
        return false;
    }

    const QImage image = reader.read();
    if (image.isNull()) {
        *errorMessage = tr("PNG解码失败：%1（%2）")
                            .arg(frame.fileName, reader.errorString());
        return false;
    }
    if (image.width() <= 0 || image.height() <= 0
        || image.width() % 2 != 0 || image.height() % 2 != 0) {
        *errorMessage = tr("PNG尺寸必须为正数且宽高均为偶数：%1")
                            .arg(frame.fileName);
        return false;
    }

    *imageSize = image.size();
    return true;
}

bool FrameSequenceVideoService::createTemporaryDirectory(
    VideoTask *task,
    QString *errorMessage) const
{
    const QFileInfo outputInfo(task->outputFilePath);
    QDir outputParent(outputInfo.absolutePath());
    for (int attempt = 0; attempt < 10; ++attempt) {
        const QString temporaryName = QString::fromLatin1(
            kTemporaryDirectoryPrefix)
            + QUuid::createUuid().toString(QUuid::WithoutBraces);
        if (!outputParent.mkdir(temporaryName)) {
            continue;
        }

        task->temporaryDirectory = outputParent.filePath(temporaryName);
        QDir temporaryDirectory(task->temporaryDirectory);
        task->manifestPath = temporaryDirectory.filePath(
            QStringLiteral("sequence.ffconcat"));
        task->encodedWithSentinelPath = temporaryDirectory.filePath(
            QStringLiteral("encoded-with-sentinel.mp4"));
        task->temporaryOutputPath = temporaryDirectory.filePath(
            QStringLiteral("validated-output.mp4"));
        return true;
    }

    *errorMessage = tr("无法在输出父目录中创建唯一临时目录。");
    return false;
}

bool FrameSequenceVideoService::writeConcatManifest(
    const VideoTask &task,
    QString *errorMessage) const
{
    QSaveFile manifestFile(task.manifestPath);
    if (!manifestFile.open(QIODevice::WriteOnly | QIODevice::Text)) {
        *errorMessage = tr("无法创建FFconcat清单：%1")
                            .arg(manifestFile.errorString());
        return false;
    }

    QTextStream stream(&manifestFile);
    stream.setEncoding(QStringConverter::Utf8);
    stream << "ffconcat version 1.0\n";
    for (const FrameEntry &frame : task.frames) {
        stream << "file '" << ffconcatEscapedPath(frame.absoluteFilePath)
               << "'\n"
               << "option framerate 1000000\n"
               << "duration " << durationText(frame.durationUs) << '\n';
    }

    const FrameEntry &lastFrame = task.frames.constLast();
    stream << "file '" << ffconcatEscapedPath(lastFrame.absoluteFilePath)
           << "'\n"
           << "option framerate 1000000\n";
    stream.flush();
    if (stream.status() != QTextStream::Ok || !manifestFile.commit()) {
        *errorMessage = tr("写入FFconcat清单失败：%1")
                            .arg(manifestFile.errorString());
        return false;
    }
    return true;
}

bool FrameSequenceVideoService::validateProbeOutput(
    const VideoTask &task,
    qint64 *actualDurationUs,
    QString *errorMessage) const
{
    const QFileInfo outputInfo(task.temporaryOutputPath);
    if (!outputInfo.exists() || !outputInfo.isFile()
        || outputInfo.size() <= 0) {
        *errorMessage = tr("临时MP4不存在或为空。");
        return false;
    }

    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(m_probeOutput,
                                                            &parseError);
    if (parseError.error != QJsonParseError::NoError
        || !document.isObject()) {
        *errorMessage = tr("ffprobe验证JSON解析失败：%1")
                            .arg(parseError.errorString());
        return false;
    }

    const QJsonObject root = document.object();
    const QJsonArray streams = root.value(QStringLiteral("streams"))
                                   .toArray();
    int videoStreamCount = 0;
    int audioStreamCount = 0;
    QJsonObject videoStream;
    for (const QJsonValue &streamValue : streams) {
        const QJsonObject stream = streamValue.toObject();
        const QString codecType = stream.value(
            QStringLiteral("codec_type")).toString();
        if (codecType == QStringLiteral("video")) {
            ++videoStreamCount;
            videoStream = stream;
        } else if (codecType == QStringLiteral("audio")) {
            ++audioStreamCount;
        }
    }
    if (videoStreamCount != 1 || audioStreamCount != 0) {
        *errorMessage = tr("输出必须恰好包含1路视频且不包含音频。");
        return false;
    }
    if (videoStream.value(QStringLiteral("codec_name")).toString()
            != QStringLiteral("h264")) {
        *errorMessage = tr("输出视频编码不是H.264。");
        return false;
    }
    if (videoStream.value(QStringLiteral("pix_fmt")).toString()
            != QStringLiteral("yuv420p")) {
        *errorMessage = tr("输出视频像素格式不是yuv420p。");
        return false;
    }
    if (videoStream.value(QStringLiteral("time_base")).toString()
            != QStringLiteral("1/1000000")) {
        *errorMessage = tr("输出视频轨道时基不是1/1000000。");
        return false;
    }

    const QJsonObject format = root.value(QStringLiteral("format"))
                                   .toObject();
    if (!format.value(QStringLiteral("format_name"))
             .toString().split(QLatin1Char(','))
             .contains(QStringLiteral("mp4"))) {
        *errorMessage = tr("输出容器不是MP4。");
        return false;
    }

    qint64 width = 0;
    qint64 height = 0;
    if (!jsonInteger(videoStream.value(QStringLiteral("width")), &width)
        || !jsonInteger(videoStream.value(QStringLiteral("height")),
                        &height)
        || width != task.frameSize.width()
        || height != task.frameSize.height()) {
        *errorMessage = tr("输出视频尺寸与PNG序列不一致。");
        return false;
    }

    qint64 packetCount = 0;
    if (!jsonInteger(videoStream.value(QStringLiteral("nb_read_packets")),
                     &packetCount)
        || packetCount != static_cast<qint64>(task.frames.size())) {
        *errorMessage = tr("输出视频帧包数量不符，可能存在末帧重复或缺失。");
        return false;
    }
    if (videoStream.contains(QStringLiteral("nb_frames"))) {
        qint64 reportedFrameCount = 0;
        if (!jsonInteger(videoStream.value(QStringLiteral("nb_frames")),
                         &reportedFrameCount)
            || reportedFrameCount != packetCount) {
            *errorMessage = tr("输出视频nb_frames与实际帧包数量不一致。");
            return false;
        }
    }

    const QString duration = videoStream.value(
        QStringLiteral("duration")).toString();
    if (!parseSecondsToMicroseconds(duration, actualDurationUs)
        || *actualDurationUs <= 0) {
        *errorMessage = tr("输出视频时长缺失或无效。");
        return false;
    }

    const qint64 durationDifference = *actualDurationUs
            >= task.totalDurationUs
        ? *actualDurationUs - task.totalDurationUs
        : task.totalDurationUs - *actualDurationUs;
    if (durationDifference >= task.minimumFrameDurationUs) {
        *errorMessage = tr("输出时长与CSV总时长误差达到或超过一整帧。");
        return false;
    }

#ifndef NDEBUG
    const QJsonArray decodedFrames = root.value(
        QStringLiteral("frames")).toArray();
    if (decodedFrames.size() != task.frames.size()) {
        *errorMessage = tr("Debug逐帧验证数量与CSV不一致。");
        return false;
    }
    for (qsizetype index = 0; index < decodedFrames.size(); ++index) {
        const QJsonObject decodedFrame = decodedFrames.at(index).toObject();
        qint64 pts = 0;
        qint64 durationUs = 0;
        if (!jsonInteger(decodedFrame.value(QStringLiteral("pts")), &pts)
            || !jsonInteger(decodedFrame.value(
                                QStringLiteral("duration")),
                            &durationUs)
            || pts != task.frames.at(index).sequenceTimeUs
            || durationUs != task.frames.at(index).durationUs) {
            *errorMessage = tr("Debug逐帧PTS或duration与CSV第%1行不一致。")
                                .arg(index + 1);
            return false;
        }
    }
#endif
    return true;
}

bool FrameSequenceVideoService::commitOutput(
    VideoTask *task,
    QString *errorMessage) const
{
    const QFileInfo outputInfo(task->outputFilePath);
    const QFileInfo temporaryOutputInfo(task->temporaryOutputPath);
    const QFileInfo outputParentInfo(outputInfo.absolutePath());
    if (!outputParentInfo.exists() || !outputParentInfo.isDir()
        || !outputParentInfo.isWritable()) {
        *errorMessage = tr("提交时输出父目录不可用。");
        return false;
    }
    if (QFileInfo::exists(task->outputFilePath)) {
        *errorMessage = tr("提交时正式输出文件已出现，拒绝覆盖。");
        return false;
    }
    if (temporaryOutputInfo.absolutePath().compare(
            task->temporaryDirectory,
            Qt::CaseInsensitive) != 0
        || outputInfo.absolutePath().compare(
            outputParentInfo.absoluteFilePath(),
            Qt::CaseInsensitive) != 0) {
        *errorMessage = tr("临时文件或正式输出路径边界验证失败。");
        return false;
    }

    if (!QFile::rename(task->temporaryOutputPath,
                       task->outputFilePath)) {
        *errorMessage = tr("无法将完整临时MP4提交为正式输出文件。");
        return false;
    }
    if (!removeTemporaryDirectory(*task)) {
        QFile::remove(task->outputFilePath);
        *errorMessage = tr("提交后无法清理服务临时目录，已回滚输出。");
        return false;
    }
    task->temporaryDirectory.clear();
    return true;
}

void FrameSequenceVideoService::startRequest(
    const VideoRequest &request)
{
    VideoTask task;
    QString errorMessage;
    if (!validateRequest(request, &task, &errorMessage)) {
        if (request.requestId == m_latestRequestId) {
            emit videoCreationFailed(
                QFileInfo(request.sequenceDirectory).absoluteFilePath(),
                QFileInfo(request.outputFilePath).absoluteFilePath(),
                errorMessage);
        }
        startPendingRequest();
        return;
    }

    m_activeTask = std::move(task);
    m_state = State::Validating;
    m_processStage = ProcessStage::None;
    m_stopReason = StopReason::None;
    m_imageValidationIndex = 0;
    m_imageValidationTimer->start(0);
}

void FrameSequenceVideoService::startPendingRequest()
{
    if (!m_hasPendingRequest
        || m_pendingRequest.requestId != m_latestRequestId) {
        m_pendingRequest = VideoRequest{};
        m_hasPendingRequest = false;
        return;
    }

    const VideoRequest pendingRequest = m_pendingRequest;
    m_pendingRequest = VideoRequest{};
    m_hasPendingRequest = false;
    startRequest(pendingRequest);
}

void FrameSequenceVideoService::startEncoding()
{
    qint64 frameCountWithSentinel = 0;
    if (!checkedAdd(static_cast<qint64>(m_activeTask.frames.size()),
                    1,
                    &frameCountWithSentinel)) {
        finishFailedTask(tr("编码帧数量计算溢出。"));
        return;
    }

    const QStringList arguments{
        QStringLiteral("-v"), QStringLiteral("error"),
        QStringLiteral("-nostdin"),
        QStringLiteral("-progress"), QStringLiteral("pipe:1"),
        QStringLiteral("-nostats"),
        QStringLiteral("-f"), QStringLiteral("concat"),
        QStringLiteral("-safe"), QStringLiteral("0"),
        QStringLiteral("-i"), m_activeTask.manifestPath,
        QStringLiteral("-map"), QStringLiteral("0:v:0"),
        QStringLiteral("-an"),
        QStringLiteral("-c:v"), QStringLiteral("libx264"),
        QStringLiteral("-preset"), QStringLiteral("medium"),
        QStringLiteral("-crf"), QStringLiteral("18"),
        QStringLiteral("-bf"), QStringLiteral("0"),
        QStringLiteral("-pix_fmt"), QStringLiteral("yuv420p"),
        QStringLiteral("-fps_mode"), QStringLiteral("vfr"),
        QStringLiteral("-video_track_timescale"),
        QStringLiteral("1000000"),
        QStringLiteral("-movflags"), QStringLiteral("+faststart"),
        QStringLiteral("-frames:v"),
        QString::number(frameCountWithSentinel),
        QStringLiteral("-y"), m_activeTask.encodedWithSentinelPath
    };
    startProcess(ProcessStage::EncodingWithSentinel,
                 m_ffmpegPath,
                 arguments);
    emit videoCreationStarted(
        m_activeTask.sequenceDirectory,
        m_activeTask.outputFilePath,
        static_cast<qint64>(m_activeTask.frames.size()),
        m_activeTask.totalDurationUs);
}

void FrameSequenceVideoService::startSentinelRemoval()
{
    const QStringList arguments{
        QStringLiteral("-v"), QStringLiteral("error"),
        QStringLiteral("-nostdin"),
        QStringLiteral("-progress"), QStringLiteral("pipe:1"),
        QStringLiteral("-nostats"),
        QStringLiteral("-i"), m_activeTask.encodedWithSentinelPath,
        QStringLiteral("-map"), QStringLiteral("0:v:0"),
        QStringLiteral("-an"),
        QStringLiteral("-c:v"), QStringLiteral("copy"),
        QStringLiteral("-frames:v"),
        QString::number(m_activeTask.frames.size()),
        QStringLiteral("-video_track_timescale"),
        QStringLiteral("1000000"),
        QStringLiteral("-movflags"), QStringLiteral("+faststart"),
        QStringLiteral("-y"), m_activeTask.temporaryOutputPath
    };
    startProcess(ProcessStage::RemovingSentinel,
                 m_ffmpegPath,
                 arguments);
}

void FrameSequenceVideoService::startOutputValidation()
{
    QStringList arguments{
        QStringLiteral("-v"), QStringLiteral("error"),
        QStringLiteral("-count_packets"),
        QStringLiteral("-show_streams"),
        QStringLiteral("-show_format")
    };
#ifndef NDEBUG
    arguments.append(QStringLiteral("-show_frames"));
#endif
    QString entries = QStringLiteral(
        "stream=codec_type,codec_name,pix_fmt,width,height,nb_frames,nb_read_packets,duration,time_base:format=format_name,duration");
#ifndef NDEBUG
    entries.append(QStringLiteral(":frame=pts,duration"));
#endif
    arguments.append({QStringLiteral("-show_entries"),
                      entries,
                      QStringLiteral("-of"),
                      QStringLiteral("json"),
                      m_activeTask.temporaryOutputPath});
    startProcess(ProcessStage::ValidatingOutput,
                 m_ffprobePath,
                 arguments);
}

void FrameSequenceVideoService::startProcess(
    ProcessStage stage,
    const QString &program,
    const QStringList &arguments)
{
    m_processStage = stage;
    m_state = stage == ProcessStage::ValidatingOutput
        ? State::Validating
        : State::Encoding;
    m_outputBuffer.clear();
    m_probeOutput.clear();
    m_standardError.clear();
    m_processErrorMessage.clear();
    m_progressBlockFrame = -1;
    m_progressBlockOutputTimeUs = -1;
    m_process->setProgram(program);
    m_process->setArguments(arguments);
    m_process->start();
    m_stallTimer->start(kStallTimeoutMs);
}

void FrameSequenceVideoService::finishSuccessfulTask(
    qint64 actualDurationUs)
{
    QString errorMessage;
    if (!commitOutput(&m_activeTask, &errorMessage)) {
        finishFailedTask(errorMessage);
        return;
    }

    const VideoTask task = m_activeTask;
    if (m_lastReportedFrame
            != static_cast<qint64>(task.frames.size())
        || m_lastReportedOutputTimeUs != task.totalDurationUs) {
        emit videoCreationProgress(
            static_cast<qint64>(task.frames.size()),
            static_cast<qint64>(task.frames.size()),
            task.totalDurationUs,
            task.totalDurationUs);
    }
    clearActiveTask();
    emit videoCreationSucceeded(task.sequenceDirectory,
                                task.outputFilePath,
                                static_cast<qint64>(task.frames.size()),
                                task.totalDurationUs,
                                actualDurationUs);
    startPendingRequest();
}

void FrameSequenceVideoService::finishFailedTask(
    const QString &message)
{
    const VideoTask task = m_activeTask;
    const bool isLatestRequest = task.requestId == m_latestRequestId;
    removeTemporaryDirectory(task);
    clearActiveTask();
    if (isLatestRequest) {
        emit videoCreationFailed(task.sequenceDirectory,
                                 task.outputFilePath,
                                 message);
    }
    startPendingRequest();
}

void FrameSequenceVideoService::finishStoppedTask()
{
    const VideoTask task = m_activeTask;
    const StopReason stopReason = m_stopReason;
    const ProcessStage processStage = m_processStage;
    const QString processErrorMessage = m_processErrorMessage;
    const QByteArray standardError = m_standardError;
    const bool isLatestRequest = task.requestId == m_latestRequestId;
    removeTemporaryDirectory(task);
    clearActiveTask();

    if (isLatestRequest && stopReason == StopReason::Canceled) {
        emit videoCreationCanceled(task.sequenceDirectory,
                                   task.outputFilePath);
    } else if (isLatestRequest && stopReason == StopReason::TimedOut) {
        const QString message = processStage
                == ProcessStage::ValidatingOutput
            ? tr("连续60秒未收到输出验证数据。")
            : tr("连续60秒未收到合法的FFmpeg progress=continue进度块。");
        emit videoCreationFailed(task.sequenceDirectory,
                                 task.outputFilePath,
                                 message);
    } else if (isLatestRequest
               && stopReason == StopReason::ProcessError) {
        emit videoCreationFailed(
            task.sequenceDirectory,
            task.outputFilePath,
            processDiagnostic(standardError, processErrorMessage));
    }
    startPendingRequest();
}

void FrameSequenceVideoService::clearActiveTask()
{
    m_imageValidationTimer->stop();
    m_stallTimer->stop();
    m_forceKillTimer->stop();
    m_activeTask = VideoTask{};
    m_state = State::Idle;
    m_processStage = ProcessStage::None;
    m_stopReason = StopReason::None;
    m_outputBuffer.clear();
    m_probeOutput.clear();
    m_standardError.clear();
    m_processErrorMessage.clear();
    m_imageValidationIndex = 0;
    m_progressBlockFrame = -1;
    m_progressBlockOutputTimeUs = -1;
    m_lastReportedFrame = -1;
    m_lastReportedOutputTimeUs = -1;
}

void FrameSequenceVideoService::stopActiveTask(StopReason reason)
{
    if (!isRunning()) {
        return;
    }

    m_imageValidationTimer->stop();
    m_stallTimer->stop();
    m_stopReason = reason;
    m_state = State::Canceling;
    if (m_process->state() == QProcess::NotRunning) {
        finishStoppedTask();
        return;
    }

    m_process->terminate();
    m_forceKillTimer->start(kForceKillDelayMs);
}

void FrameSequenceVideoService::restartStallTimer()
{
    if (m_stopReason == StopReason::None
        && m_process->state() != QProcess::NotRunning) {
        m_stallTimer->start(kStallTimeoutMs);
    }
}

void FrameSequenceVideoService::processProgressBuffer(
    bool processFinalLine)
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
        processProgressLine(line);
    }

    if (!processFinalLine || m_stopReason != StopReason::None
        || m_outputBuffer.isEmpty()) {
        return;
    }

    QByteArray line = m_outputBuffer;
    m_outputBuffer.clear();
    if (line.endsWith('\r')) {
        line.chop(1);
    }
    processProgressLine(line);
}

void FrameSequenceVideoService::processProgressLine(
    const QByteArray &line)
{
    const qsizetype separatorIndex = line.indexOf('=');
    if (separatorIndex <= 0) {
        return;
    }

    const QByteArray key = line.first(separatorIndex).trimmed();
    const QByteArray value = line.sliced(separatorIndex + 1).trimmed();
    if (key == "progress") {
        finishProgressBlock(value);
        return;
    }

    bool isValid = false;
    if (key == "frame") {
        const qint64 frame = value.toLongLong(&isValid);
        m_progressBlockFrame = isValid && frame >= 0 ? frame : -1;
    } else if (key == "out_time_us") {
        const qint64 outputTimeUs = value.toLongLong(&isValid);
        m_progressBlockOutputTimeUs = isValid && outputTimeUs >= 0
            ? outputTimeUs
            : -1;
    }
}

void FrameSequenceVideoService::finishProgressBlock(
    const QByteArray &value)
{
    const bool isLegalBlock = m_progressBlockFrame >= 0;
    if (isLegalBlock) {
        updateProgressFromBlock();
    }
    if (value == "continue" && isLegalBlock) {
        restartStallTimer();
    } else if (value == "end" && isLegalBlock) {
        m_stallTimer->stop();
    }

    m_progressBlockFrame = -1;
    m_progressBlockOutputTimeUs = -1;
}

void FrameSequenceVideoService::updateProgressFromBlock()
{
    const qint64 totalFrames = static_cast<qint64>(
        m_activeTask.frames.size());
    const qint64 encodedFrames = qBound<qint64>(
        0, m_progressBlockFrame, totalFrames);
    const qint64 outputTimeUs = m_progressBlockOutputTimeUs >= 0
        ? qBound<qint64>(0,
                         m_progressBlockOutputTimeUs,
                         m_activeTask.totalDurationUs)
        : m_lastReportedOutputTimeUs;
    const qint64 nonRegressingFrame = qMax(encodedFrames,
                                            m_lastReportedFrame);
    const qint64 nonRegressingTime = qMax(outputTimeUs,
                                          m_lastReportedOutputTimeUs);
    if (nonRegressingFrame == m_lastReportedFrame
        && nonRegressingTime == m_lastReportedOutputTimeUs) {
        return;
    }

    m_lastReportedFrame = nonRegressingFrame;
    m_lastReportedOutputTimeUs = nonRegressingTime;
    emit videoCreationProgress(m_lastReportedFrame,
                               totalFrames,
                               qMax<qint64>(0,
                                            m_lastReportedOutputTimeUs),
                               m_activeTask.totalDurationUs);
}

bool FrameSequenceVideoService::removeTemporaryDirectory(
    const VideoTask &task) const
{
    if (task.temporaryDirectory.isEmpty()) {
        return true;
    }

    const QFileInfo temporaryInfo(task.temporaryDirectory);
    const QFileInfo outputInfo(task.outputFilePath);
    if (!temporaryInfo.fileName().startsWith(
            QString::fromLatin1(kTemporaryDirectoryPrefix))
        || temporaryInfo.absolutePath().compare(
               outputInfo.absolutePath(),
               Qt::CaseInsensitive) != 0) {
        return false;
    }
    if (!temporaryInfo.exists()) {
        return true;
    }
    return QDir(task.temporaryDirectory).removeRecursively();
}
