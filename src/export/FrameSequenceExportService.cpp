#include "export/FrameSequenceExportService.h"

#include <QDir>
#include <QFileInfo>
#include <QProcess>
#include <QSaveFile>
#include <QStringConverter>
#include <QStringList>
#include <QTextStream>
#include <QTimer>
#include <QUuid>
#include <QtGlobal>

#include <limits>

namespace
{
constexpr auto kTemporaryDirectoryPrefix = ".videomagic-sequence-";

QString processErrorText(const QByteArray &standardError,
                         const QString &fallbackMessage)
{
    const QString diagnostic = QString::fromUtf8(standardError).trimmed();
    return diagnostic.isEmpty() ? fallbackMessage : diagnostic;
}

bool isDirectoryEmpty(const QString &directoryPath)
{
    const QDir directory(directoryPath);
    return directory.entryList(QDir::AllEntries | QDir::NoDotAndDotDot)
        .isEmpty();
}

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

bool isValidWindowsDirectoryName(const QString &directoryName)
{
    if (directoryName.isEmpty()
        || directoryName.endsWith(QLatin1Char(' '))
        || directoryName.endsWith(QLatin1Char('.'))
        || directoryName.startsWith(
            QString::fromLatin1(kTemporaryDirectoryPrefix))) {
        return false;
    }

    const QString invalidCharacters = QStringLiteral("<>:\"/\\|?*");
    for (const QChar character : invalidCharacters) {
        if (directoryName.contains(character)) {
            return false;
        }
    }

    const QString baseName = directoryName.section(QLatin1Char('.'), 0, 0)
                                 .toUpper();
    const QStringList reservedNames{
        QStringLiteral("CON"), QStringLiteral("PRN"),
        QStringLiteral("AUX"), QStringLiteral("NUL"),
        QStringLiteral("COM1"), QStringLiteral("COM2"),
        QStringLiteral("COM3"), QStringLiteral("COM4"),
        QStringLiteral("COM5"), QStringLiteral("COM6"),
        QStringLiteral("COM7"), QStringLiteral("COM8"),
        QStringLiteral("COM9"), QStringLiteral("LPT1"),
        QStringLiteral("LPT2"), QStringLiteral("LPT3"),
        QStringLiteral("LPT4"), QStringLiteral("LPT5"),
        QStringLiteral("LPT6"), QStringLiteral("LPT7"),
        QStringLiteral("LPT8"), QStringLiteral("LPT9")
    };
    return !reservedNames.contains(baseName);
}
}

FrameSequenceExportService::FrameSequenceExportService(
    const QString &ffmpegPath,
    QObject *parent)
    : QObject(parent)
    , m_process(new QProcess(this))
    , m_timeoutTimer(new QTimer(this))
    , m_ffmpegPath(QFileInfo(ffmpegPath).absoluteFilePath())
{
    m_timeoutTimer->setSingleShot(true);
    m_process->setProcessChannelMode(QProcess::SeparateChannels);

    connect(m_process, &QProcess::readyReadStandardOutput,
            this, &FrameSequenceExportService::handleStandardOutput);
    connect(m_process, &QProcess::readyReadStandardError,
            this, &FrameSequenceExportService::handleStandardError);
    connect(m_process, &QProcess::finished,
            this, &FrameSequenceExportService::handleProcessFinished);
    connect(m_process, &QProcess::errorOccurred,
            this, &FrameSequenceExportService::handleProcessError);
    connect(m_timeoutTimer, &QTimer::timeout,
            this, &FrameSequenceExportService::handleTimeout);
}

FrameSequenceExportService::~FrameSequenceExportService()
{
    m_timeoutTimer->stop();
    disconnect(m_process, nullptr, this, nullptr);
    if (m_process->state() != QProcess::NotRunning) {
        m_process->kill();
    }
    delete m_process;
    m_process = nullptr;
    removeTemporaryDirectory(m_activeTask);
    removeTemporaryDirectory(m_pendingTask);
}

void FrameSequenceExportService::exportRange(
    const FrameIndex &frameIndex,
    qint64 startUiFrame,
    qint64 endUiFrame,
    const QString &outputDirectory)
{
    const quint64 requestId = ++m_requestSequence;
    m_latestRequestId = requestId;

    ExportTask task;
    QString errorMessage;
    if (!validateRequest(frameIndex,
                         startUiFrame,
                         endUiFrame,
                         outputDirectory,
                         &task,
                         &errorMessage)) {
        removeTemporaryDirectory(m_pendingTask);
        m_pendingTask = ExportTask{};
        m_pendingRequestId = 0;
        if (m_process->state() != QProcess::NotRunning) {
            stopActiveTask(StopReason::Superseded);
        }
        emit exportFailed(frameIndex.filePath,
                          startUiFrame,
                          endUiFrame,
                          errorMessage);
        return;
    }

    if (m_process->state() != QProcess::NotRunning) {
        m_pendingTask = task;
        m_pendingRequestId = requestId;
        if (m_stopReason == StopReason::None) {
            stopActiveTask(StopReason::Superseded);
        }
        return;
    }

    startTask(task, requestId);
}

void FrameSequenceExportService::cancel()
{
    removeTemporaryDirectory(m_pendingTask);
    m_pendingTask = ExportTask{};
    m_pendingRequestId = 0;

    if (m_process->state() == QProcess::NotRunning) {
        return;
    }

    stopActiveTask(StopReason::Canceled);
}

bool FrameSequenceExportService::isRunning() const
{
    return m_process->state() != QProcess::NotRunning;
}

void FrameSequenceExportService::handleStandardOutput()
{
    const QByteArray output = m_process->readAllStandardOutput();
    if (m_stopReason != StopReason::None) {
        return;
    }

    m_outputBuffer.append(output);
    processOutputBuffer(false);
}

void FrameSequenceExportService::handleStandardError()
{
    m_standardError.append(m_process->readAllStandardError());
    if (m_standardError.size() <= kMaximumStandardErrorBytes) {
        return;
    }

    m_standardError.remove(0,
                           m_standardError.size()
                               - kMaximumStandardErrorBytes);
}

void FrameSequenceExportService::handleProcessFinished(int exitCode)
{
    m_timeoutTimer->stop();
    handleStandardOutput();
    handleStandardError();
    if (m_stopReason == StopReason::None) {
        processOutputBuffer(true);
    }

    const ExportTask task = m_activeTask;
    const quint64 requestId = m_activeRequestId;
    const StopReason stopReason = m_stopReason;
    const QString processErrorMessage = m_processErrorMessage;
    const QByteArray standardError = m_standardError;
    const QProcess::ExitStatus exitStatus = m_process->exitStatus();
    const qint64 lastExportedCount = m_lastExportedCount;
    finishActiveTask();

    if (requestId != m_latestRequestId
        || stopReason == StopReason::Superseded) {
        removeTemporaryDirectory(task);
        startPendingTask();
        return;
    }

    if (stopReason == StopReason::Canceled) {
        removeTemporaryDirectory(task);
        emit exportCanceled(task.videoPath,
                            task.startUiFrame,
                            task.endUiFrame);
        startPendingTask();
        return;
    }

    if (stopReason == StopReason::TimedOut) {
        removeTemporaryDirectory(task);
        emit exportFailed(
            task.videoPath,
            task.startUiFrame,
            task.endUiFrame,
            tr("连续60秒未收到有效帧序列导出进度。"));
        startPendingTask();
        return;
    }

    if (stopReason == StopReason::ProcessError) {
        removeTemporaryDirectory(task);
        emit exportFailed(task.videoPath,
                          task.startUiFrame,
                          task.endUiFrame,
                          processErrorText(standardError,
                                           processErrorMessage));
        startPendingTask();
        return;
    }

    if (exitStatus != QProcess::NormalExit || exitCode != 0) {
        removeTemporaryDirectory(task);
        emit exportFailed(
            task.videoPath,
            task.startUiFrame,
            task.endUiFrame,
            processErrorText(
                standardError,
                tr("ffmpeg异常退出，退出码为%1。").arg(exitCode)));
        startPendingTask();
        return;
    }

    QString finalizeError;
    if (!validateTemporaryOutput(task, &finalizeError)
        || !writeFrameIndexCsv(task, &finalizeError)
        || !commitTemporaryDirectory(task, &finalizeError)) {
        removeTemporaryDirectory(task);
        emit exportFailed(task.videoPath,
                          task.startUiFrame,
                          task.endUiFrame,
                          finalizeError);
        startPendingTask();
        return;
    }

    if (lastExportedCount != task.totalCount) {
        emit exportProgress(task.totalCount,
                            task.totalCount,
                            task.endUiFrame);
    }
    emit exportSucceeded(task.videoPath,
                         task.startUiFrame,
                         task.endUiFrame,
                         task.outputDirectory);
    startPendingTask();
}

void FrameSequenceExportService::handleProcessError()
{
    if (m_process->state() == QProcess::NotRunning
        && m_process->error() == QProcess::FailedToStart) {
        m_timeoutTimer->stop();
        const ExportTask task = m_activeTask;
        const quint64 requestId = m_activeRequestId;
        const QString errorMessage = m_process->errorString();
        finishActiveTask();
        removeTemporaryDirectory(task);

        if (requestId == m_latestRequestId) {
            emit exportFailed(task.videoPath,
                              task.startUiFrame,
                              task.endUiFrame,
                              tr("无法启动ffmpeg：%1").arg(errorMessage));
        }
        startPendingTask();
        return;
    }

    if (m_stopReason != StopReason::None) {
        return;
    }

    m_processErrorMessage = tr("ffmpeg运行错误：%1")
                                .arg(m_process->errorString());
    stopActiveTask(StopReason::ProcessError);
}

void FrameSequenceExportService::handleTimeout()
{
    if (m_process->state() == QProcess::NotRunning) {
        return;
    }

    stopActiveTask(StopReason::TimedOut);
}

bool FrameSequenceExportService::validateRequest(
    const FrameIndex &frameIndex,
    qint64 startUiFrame,
    qint64 endUiFrame,
    const QString &outputDirectory,
    ExportTask *task,
    QString *errorMessage) const
{
    if (!frameIndex.isComplete || frameIndex.frameTimesUs.isEmpty()) {
        *errorMessage = tr("精确序列导出需要完整且非空的帧索引。");
        return false;
    }

    if (!isValidUiFrameNumber(startUiFrame, frameIndex)
        || !isValidUiFrameNumber(endUiFrame, frameIndex)) {
        *errorMessage = tr("起始或结束UI帧号不在已扫描范围内。");
        return false;
    }

    if (startUiFrame > endUiFrame) {
        *errorMessage = tr("起始UI帧号不得大于结束UI帧号。");
        return false;
    }

    if (endUiFrame > std::numeric_limits<int>::max()) {
        *errorMessage = tr("UI帧号超过image2序列编号支持范围。");
        return false;
    }

    const QFileInfo ffmpegFile(m_ffmpegPath);
    if (!ffmpegFile.exists()
        || !ffmpegFile.isFile()
        || !ffmpegFile.isReadable()) {
        *errorMessage = tr("ffmpeg不存在、不是普通文件或不可读：%1")
                            .arg(m_ffmpegPath);
        return false;
    }

    const QFileInfo videoFile(frameIndex.filePath);
    if (!videoFile.exists()
        || !videoFile.isFile()
        || !videoFile.isReadable()) {
        *errorMessage = tr("输入视频不存在、不是普通文件或不可读。");
        return false;
    }

    if (outputDirectory.trimmed().isEmpty()) {
        *errorMessage = tr("输出目录不能为空。");
        return false;
    }

    const QFileInfo outputInfo(outputDirectory);
    const QString absoluteOutputDirectory = outputInfo.absoluteFilePath();
    const QFileInfo absoluteOutputInfo(absoluteOutputDirectory);
    if (!isValidWindowsDirectoryName(absoluteOutputInfo.fileName())) {
        *errorMessage = tr("输出目录名称包含Windows不允许的字符或名称。");
        return false;
    }

    const QFileInfo parentInfo(absoluteOutputInfo.absolutePath());
    if (!parentInfo.exists()
        || !parentInfo.isDir()
        || !parentInfo.isWritable()) {
        *errorMessage = tr("输出父目录不存在、不是目录或不可写。");
        return false;
    }

    if (absoluteOutputInfo.exists()) {
        if (!absoluteOutputInfo.isDir()
            || !absoluteOutputInfo.isWritable()) {
            *errorMessage = tr("正式输出路径不是可写目录。");
            return false;
        }
        if (!isDirectoryEmpty(absoluteOutputDirectory)) {
            *errorMessage = tr("正式输出目录必须不存在或为空。");
            return false;
        }
    }

    const qint64 startInternalFrame = toInternalFrameIndex(startUiFrame);
    const qint64 endInternalFrame = toInternalFrameIndex(endUiFrame);
    const qint64 totalCount = endUiFrame - startUiFrame + 1;
    if (totalCount <= 0
        || totalCount > std::numeric_limits<qsizetype>::max()) {
        *errorMessage = tr("导出帧数量无效或过大。");
        return false;
    }

    QVector<qint64> selectedFrameTimes;
    QVector<qint64> selectedFrameDurations;
    selectedFrameTimes.reserve(static_cast<qsizetype>(totalCount));
    selectedFrameDurations.reserve(static_cast<qsizetype>(totalCount));
    qint64 previousFrameTime = -1;
    for (qint64 internalFrame = startInternalFrame;
         internalFrame <= endInternalFrame;
         ++internalFrame) {
        const qint64 frameTime = frameIndex.frameTimesUs.at(
            static_cast<qsizetype>(internalFrame));
        if (frameTime < 0
            || (!selectedFrameTimes.isEmpty()
                && frameTime <= previousFrameTime)) {
            *errorMessage = tr("导出区间包含无效或非递增帧时间戳。");
            return false;
        }

        qint64 sourceTimeUs = 0;
        if (!checkedAdd(frameIndex.sourceFirstFrameTimeUs,
                        frameTime,
                        &sourceTimeUs)) {
            *errorMessage = tr("原始帧时间戳计算发生数值溢出。");
            return false;
        }

        qint64 durationUs = 0;
        const qint64 frameCount = static_cast<qint64>(
            frameIndex.frameTimesUs.size());
        if (internalFrame + 1 < frameCount) {
            const qint64 nextFrameTime = frameIndex.frameTimesUs.at(
                static_cast<qsizetype>(internalFrame + 1));
            if (!checkedSubtract(nextFrameTime,
                                 frameTime,
                                 &durationUs)
                || durationUs <= 0) {
                *errorMessage = tr("无法从下一帧计算有效的帧持续时间。");
                return false;
            }
        } else if (frameIndex.mediaDurationUs > frameTime) {
            if (!checkedSubtract(frameIndex.mediaDurationUs,
                                 frameTime,
                                 &durationUs)
                || durationUs <= 0) {
                *errorMessage = tr("无法从媒体时长计算最后一帧持续时间。");
                return false;
            }
        } else if (internalFrame > 0) {
            const qint64 priorFrameTime = frameIndex.frameTimesUs.at(
                static_cast<qsizetype>(internalFrame - 1));
            if (!checkedSubtract(frameTime,
                                 priorFrameTime,
                                 &durationUs)
                || durationUs <= 0) {
                *errorMessage = tr("无法使用前一帧持续时间作为最后一帧回退值。");
                return false;
            }
        } else {
            *errorMessage = tr("单帧视频缺少有效媒体时长，无法确定帧持续时间。");
            return false;
        }

        selectedFrameTimes.append(frameTime);
        selectedFrameDurations.append(durationUs);
        previousFrameTime = frameTime;
    }

    task->videoPath = videoFile.absoluteFilePath();
    task->outputDirectory = absoluteOutputDirectory;
    task->frameTimesUs = selectedFrameTimes;
    task->frameDurationsUs = selectedFrameDurations;
    task->sourceFirstFrameTimeUs = frameIndex.sourceFirstFrameTimeUs;
    task->startUiFrame = startUiFrame;
    task->endUiFrame = endUiFrame;
    task->startInternalFrame = startInternalFrame;
    task->endInternalFrame = endInternalFrame;
    task->totalCount = totalCount;
    return true;
}

bool FrameSequenceExportService::createTemporaryDirectory(
    ExportTask *task,
    QString *errorMessage) const
{
    const QFileInfo outputInfo(task->outputDirectory);
    QDir parentDirectory(outputInfo.absolutePath());
    for (int attempt = 0; attempt < 10; ++attempt) {
        const QString temporaryName = QString::fromLatin1(
            kTemporaryDirectoryPrefix)
            + QUuid::createUuid().toString(QUuid::WithoutBraces);
        if (!parentDirectory.mkdir(temporaryName)) {
            continue;
        }

        task->temporaryDirectory = parentDirectory.absoluteFilePath(
            temporaryName);
        return true;
    }

    *errorMessage = tr("无法在输出父目录中创建唯一临时目录。");
    return false;
}

bool FrameSequenceExportService::validateTemporaryOutput(
    const ExportTask &task,
    QString *errorMessage) const
{
    const QDir temporaryDirectory(task.temporaryDirectory);
    if (!temporaryDirectory.exists()) {
        *errorMessage = tr("ffmpeg未生成临时帧序列目录。");
        return false;
    }

    const QStringList pngFiles = temporaryDirectory.entryList(
        {QStringLiteral("frame_*.png")}, QDir::Files, QDir::Name);
    if (pngFiles.size() != task.totalCount) {
        *errorMessage = tr("导出图片数量不符：预期%1张，实际%2张。")
                            .arg(task.totalCount)
                            .arg(pngFiles.size());
        return false;
    }

    for (qint64 offset = 0; offset < task.totalCount; ++offset) {
        const qint64 internalFrame = task.startInternalFrame + offset;
        const qint64 uiFrame = toUiFrameNumber(internalFrame);
        const QFileInfo frameFile(temporaryDirectory.filePath(
            frameFileName(uiFrame)));
        if (!frameFile.exists()
            || !frameFile.isFile()
            || frameFile.size() <= 0) {
            *errorMessage = tr("导出图片缺失或为空：%1")
                                .arg(frameFile.fileName());
            return false;
        }
    }

    return true;
}

bool FrameSequenceExportService::writeFrameIndexCsv(
    const ExportTask &task,
    QString *errorMessage) const
{
    const QString csvPath = QDir(task.temporaryDirectory).filePath(
        QStringLiteral("frame_index.csv"));
    QSaveFile csvFile(csvPath);
    if (!csvFile.open(QIODevice::WriteOnly | QIODevice::Text)) {
        *errorMessage = tr("无法创建帧时间戳清单：%1")
                            .arg(csvFile.errorString());
        return false;
    }

    QTextStream stream(&csvFile);
    stream.setEncoding(QStringConverter::Utf8);
    stream << "ui_frame,internal_index,source_time_us,sequence_time_us,duration_us,file_name\n";
    const qint64 firstFrameTime = task.frameTimesUs.first();
    for (qint64 offset = 0; offset < task.totalCount; ++offset) {
        const qint64 internalFrame = task.startInternalFrame + offset;
        const qint64 uiFrame = toUiFrameNumber(internalFrame);
        const qint64 normalizedTime = task.frameTimesUs.at(
            static_cast<qsizetype>(offset));
        qint64 sourceTime = 0;
        qint64 sequenceTime = 0;
        if (!checkedAdd(task.sourceFirstFrameTimeUs,
                        normalizedTime,
                        &sourceTime)
            || !checkedSubtract(normalizedTime,
                                firstFrameTime,
                                &sequenceTime)) {
            *errorMessage = tr("写入CSV时帧时间戳计算发生数值溢出。");
            csvFile.cancelWriting();
            return false;
        }

        stream << uiFrame << ','
               << internalFrame << ','
               << sourceTime << ','
               << sequenceTime << ','
               << task.frameDurationsUs.at(
                      static_cast<qsizetype>(offset)) << ','
               << frameFileName(uiFrame) << '\n';
    }
    stream.flush();

    if (stream.status() != QTextStream::Ok || !csvFile.commit()) {
        *errorMessage = tr("写入帧时间戳清单失败：%1")
                            .arg(csvFile.errorString());
        return false;
    }

    return true;
}

bool FrameSequenceExportService::commitTemporaryDirectory(
    const ExportTask &task,
    QString *errorMessage) const
{
    const QFileInfo outputInfo(task.outputDirectory);
    const QFileInfo temporaryInfo(task.temporaryDirectory);
    QDir parentDirectory(outputInfo.absolutePath());
    const QFileInfo parentInfo(parentDirectory.absolutePath());
    if (!parentInfo.exists()
        || !parentInfo.isDir()
        || !parentInfo.isWritable()) {
        *errorMessage = tr("提交时输出父目录不可用。");
        return false;
    }

    bool removedEmptyOutputDirectory = false;
    const QFileInfo currentOutputInfo(task.outputDirectory);
    if (currentOutputInfo.exists()) {
        if (!currentOutputInfo.isDir()
            || !currentOutputInfo.isWritable()
            || !isDirectoryEmpty(task.outputDirectory)) {
            *errorMessage = tr("提交时正式输出目录已变为非空或不可写。");
            return false;
        }
        if (!parentDirectory.rmdir(outputInfo.fileName())) {
            *errorMessage = tr("无法准备已有的空输出目录。");
            return false;
        }
        removedEmptyOutputDirectory = true;
    }

    if (!parentDirectory.rename(temporaryInfo.fileName(),
                                outputInfo.fileName())) {
        if (removedEmptyOutputDirectory) {
            parentDirectory.mkdir(outputInfo.fileName());
        }
        *errorMessage = tr("无法将完整临时目录提交为正式输出目录。");
        return false;
    }

    return true;
}

void FrameSequenceExportService::startTask(ExportTask task,
                                           quint64 requestId)
{
    m_activeTask = task;
    m_activeRequestId = requestId;
    m_processErrorMessage.clear();
    m_outputBuffer.clear();
    m_standardError.clear();
    m_lastExportedCount = -1;
    m_stopReason = StopReason::None;

    QString temporaryError;
    if (!createTemporaryDirectory(&m_activeTask, &temporaryError)) {
        const ExportTask failedTask = m_activeTask;
        const quint64 failedRequestId = m_activeRequestId;
        finishActiveTask();
        if (failedRequestId == m_latestRequestId) {
            emit exportFailed(failedTask.videoPath,
                              failedTask.startUiFrame,
                              failedTask.endUiFrame,
                              temporaryError);
        }
        startPendingTask();
        return;
    }

    const QString outputPattern = QDir(m_activeTask.temporaryDirectory)
                                      .filePath(
                                          QStringLiteral("frame_%06d.png"));
    const QStringList arguments{
        QStringLiteral("-v"),
        QStringLiteral("error"),
        QStringLiteral("-nostdin"),
        QStringLiteral("-progress"),
        QStringLiteral("pipe:1"),
        QStringLiteral("-nostats"),
        QStringLiteral("-i"),
        m_activeTask.videoPath,
        QStringLiteral("-map"),
        QStringLiteral("0:v:0"),
        QStringLiteral("-vf"),
        QStringLiteral("select=between(n\\,%1\\,%2)")
            .arg(m_activeTask.startInternalFrame)
            .arg(m_activeTask.endInternalFrame),
        QStringLiteral("-frames:v"),
        QString::number(m_activeTask.totalCount),
        QStringLiteral("-fps_mode"),
        QStringLiteral("passthrough"),
        QStringLiteral("-start_number"),
        QString::number(m_activeTask.startUiFrame),
        QStringLiteral("-y"),
        outputPattern
    };

    m_process->setProgram(m_ffmpegPath);
    m_process->setArguments(arguments);
    m_process->start();
    m_timeoutTimer->start(kStallTimeoutMs);
    emit exportStarted(m_activeTask.videoPath,
                       m_activeTask.startUiFrame,
                       m_activeTask.endUiFrame,
                       m_activeTask.outputDirectory);
}

void FrameSequenceExportService::startPendingTask()
{
    if (m_pendingRequestId == 0
        || m_pendingRequestId != m_latestRequestId) {
        removeTemporaryDirectory(m_pendingTask);
        m_pendingTask = ExportTask{};
        m_pendingRequestId = 0;
        return;
    }

    ExportTask task = m_pendingTask;
    const quint64 requestId = m_pendingRequestId;
    m_pendingTask = ExportTask{};
    m_pendingRequestId = 0;
    startTask(task, requestId);
}

void FrameSequenceExportService::finishActiveTask()
{
    m_timeoutTimer->stop();
    m_activeTask = ExportTask{};
    m_activeRequestId = 0;
    m_processErrorMessage.clear();
    m_outputBuffer.clear();
    m_standardError.clear();
    m_lastExportedCount = -1;
    m_stopReason = StopReason::None;
}

void FrameSequenceExportService::stopActiveTask(StopReason reason)
{
    m_timeoutTimer->stop();
    m_stopReason = reason;
    if (m_process->state() != QProcess::NotRunning) {
        m_process->kill();
    }
}

void FrameSequenceExportService::restartStallTimer()
{
    if (m_stopReason == StopReason::None
        && m_process->state() != QProcess::NotRunning) {
        m_timeoutTimer->start(kStallTimeoutMs);
    }
}

void FrameSequenceExportService::processOutputBuffer(bool processFinalLine)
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
        if (parseProgressLine(line)) {
            restartStallTimer();
        }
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
    if (parseProgressLine(line)) {
        restartStallTimer();
    }
}

bool FrameSequenceExportService::parseProgressLine(const QByteArray &line)
{
    const qsizetype separatorIndex = line.indexOf('=');
    if (separatorIndex <= 0) {
        return false;
    }

    const QByteArray key = line.first(separatorIndex).trimmed();
    const QByteArray value = line.sliced(separatorIndex + 1).trimmed();
    if (key == "progress") {
        return value == "continue";
    }

    if (key != "frame") {
        return false;
    }

    bool isValid = false;
    const qint64 reportedCount = value.toLongLong(&isValid);
    if (!isValid || reportedCount < 0) {
        return false;
    }

    const qint64 exportedCount = qBound<qint64>(
        0, reportedCount, m_activeTask.totalCount);
    if (exportedCount == m_lastExportedCount) {
        return false;
    }

    m_lastExportedCount = exportedCount;
    const qint64 currentUiFrame = exportedCount > 0
        ? qBound(m_activeTask.startUiFrame,
                 m_activeTask.startUiFrame + exportedCount - 1,
                 m_activeTask.endUiFrame)
        : m_activeTask.startUiFrame;
    emit exportProgress(exportedCount,
                        m_activeTask.totalCount,
                        currentUiFrame);
    return false;
}

bool FrameSequenceExportService::removeTemporaryDirectory(
    const ExportTask &task) const
{
    if (task.temporaryDirectory.isEmpty()) {
        return true;
    }

    const QFileInfo temporaryInfo(task.temporaryDirectory);
    const QFileInfo outputInfo(task.outputDirectory);
    if (!temporaryInfo.fileName().startsWith(
            QString::fromLatin1(kTemporaryDirectoryPrefix))
        || QString::compare(temporaryInfo.absolutePath(),
                            outputInfo.absolutePath(),
                            Qt::CaseInsensitive) != 0) {
        return false;
    }

    if (!temporaryInfo.exists()) {
        return true;
    }
    return QDir(task.temporaryDirectory).removeRecursively();
}

QString FrameSequenceExportService::frameFileName(
    qint64 uiFrameNumber) const
{
    return QStringLiteral("frame_%1.png")
        .arg(uiFrameNumber, 6, 10, QLatin1Char('0'));
}
