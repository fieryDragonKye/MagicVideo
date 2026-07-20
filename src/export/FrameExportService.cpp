#include "export/FrameExportService.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QStringList>
#include <QTemporaryFile>
#include <QTimer>
#include <QtGlobal>

namespace
{
QString processErrorText(const QByteArray &standardError,
                         const QString &fallbackMessage)
{
    const QString diagnostic = QString::fromUtf8(standardError).trimmed();
    return diagnostic.isEmpty() ? fallbackMessage : diagnostic;
}

bool isSupportedImageSuffix(const QString &suffix)
{
    return suffix == QStringLiteral("png")
        || suffix == QStringLiteral("jpg")
        || suffix == QStringLiteral("jpeg");
}
}

FrameExportService::FrameExportService(const QString &ffmpegPath,
                                       QObject *parent)
    : QObject(parent)
    , m_process(new QProcess(this))
    , m_timeoutTimer(new QTimer(this))
    , m_ffmpegPath(QFileInfo(ffmpegPath).absoluteFilePath())
{
    m_timeoutTimer->setSingleShot(true);
    m_process->setProcessChannelMode(QProcess::SeparateChannels);

    connect(m_process, &QProcess::readyReadStandardOutput,
            this, &FrameExportService::handleStandardOutput);
    connect(m_process, &QProcess::readyReadStandardError,
            this, &FrameExportService::handleStandardError);
    connect(m_process, &QProcess::finished,
            this, &FrameExportService::handleProcessFinished);
    connect(m_process, &QProcess::errorOccurred,
            this, &FrameExportService::handleProcessError);
    connect(m_timeoutTimer, &QTimer::timeout,
            this, &FrameExportService::handleTimeout);
}

FrameExportService::~FrameExportService()
{
    m_timeoutTimer->stop();
    disconnect(m_process, nullptr, this, nullptr);
    if (m_process->state() != QProcess::NotRunning) {
        m_process->kill();
    }
    delete m_process;
    m_process = nullptr;
    removeTemporaryOutput(m_activeTask);
    removeTemporaryOutput(m_pendingTask);
}

void FrameExportService::exportFrame(const FrameIndex &frameIndex,
                                     qint64 uiFrameNumber,
                                     const QString &outputPath)
{
    const quint64 requestId = ++m_requestSequence;
    m_latestRequestId = requestId;

    ExportTask task;
    QString errorMessage;
    if (!validateRequest(frameIndex,
                         uiFrameNumber,
                         outputPath,
                         &task,
                         &errorMessage)) {
        m_pendingTask = ExportTask{};
        m_pendingRequestId = 0;
        if (m_process->state() != QProcess::NotRunning) {
            stopActiveTask(StopReason::Superseded);
        }
        emit exportFailed(frameIndex.filePath, uiFrameNumber, errorMessage);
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

void FrameExportService::cancel()
{
    removeTemporaryOutput(m_pendingTask);
    m_pendingTask = ExportTask{};
    m_pendingRequestId = 0;

    if (m_process->state() == QProcess::NotRunning) {
        return;
    }

    stopActiveTask(StopReason::Canceled);
}

bool FrameExportService::isRunning() const
{
    return m_process->state() != QProcess::NotRunning;
}

void FrameExportService::handleStandardOutput()
{
    const QByteArray output = m_process->readAllStandardOutput();
    if (m_stopReason != StopReason::None) {
        return;
    }

    m_outputBuffer.append(output);
    processOutputBuffer(false);
}

void FrameExportService::handleStandardError()
{
    m_standardError.append(m_process->readAllStandardError());
    if (m_standardError.size() <= kMaximumStandardErrorBytes) {
        return;
    }

    m_standardError.remove(0,
                           m_standardError.size()
                               - kMaximumStandardErrorBytes);
}

void FrameExportService::handleProcessFinished(int exitCode)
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
    finishActiveTask();

    if (requestId != m_latestRequestId
        || stopReason == StopReason::Superseded) {
        removeTemporaryOutput(task);
        startPendingTask();
        return;
    }

    if (stopReason == StopReason::Canceled) {
        removeTemporaryOutput(task);
        emit exportCanceled(task.videoPath, task.uiFrameNumber);
        startPendingTask();
        return;
    }

    if (stopReason == StopReason::TimedOut) {
        removeTemporaryOutput(task);
        emit exportFailed(task.videoPath,
                          task.uiFrameNumber,
                          tr("连续60秒未收到有效导出进度。"));
        startPendingTask();
        return;
    }

    if (stopReason == StopReason::ProcessError) {
        removeTemporaryOutput(task);
        emit exportFailed(task.videoPath,
                          task.uiFrameNumber,
                          processErrorText(standardError,
                                           processErrorMessage));
        startPendingTask();
        return;
    }

    if (exitStatus != QProcess::NormalExit || exitCode != 0) {
        removeTemporaryOutput(task);
        emit exportFailed(
            task.videoPath,
            task.uiFrameNumber,
            processErrorText(
                standardError,
                tr("ffmpeg 异常退出，退出码为 %1。").arg(exitCode)));
        startPendingTask();
        return;
    }

    QString finalizeError;
    if (!commitTemporaryOutput(task, &finalizeError)) {
        removeTemporaryOutput(task);
        emit exportFailed(task.videoPath,
                          task.uiFrameNumber,
                          finalizeError);
        startPendingTask();
        return;
    }

    emit exportSucceeded(task.videoPath,
                         task.uiFrameNumber,
                         task.outputPath);
    startPendingTask();
}

void FrameExportService::handleProcessError()
{
    if (m_process->state() == QProcess::NotRunning
        && m_process->error() == QProcess::FailedToStart) {
        m_timeoutTimer->stop();
        const ExportTask task = m_activeTask;
        const quint64 requestId = m_activeRequestId;
        const QString errorMessage = m_process->errorString();
        finishActiveTask();
        removeTemporaryOutput(task);

        if (requestId == m_latestRequestId) {
            emit exportFailed(task.videoPath,
                              task.uiFrameNumber,
                              tr("无法启动 ffmpeg：%1").arg(errorMessage));
        }
        startPendingTask();
        return;
    }

    if (m_stopReason != StopReason::None) {
        return;
    }

    m_processErrorMessage = tr("ffmpeg 运行错误：%1")
                                .arg(m_process->errorString());
    stopActiveTask(StopReason::ProcessError);
}

void FrameExportService::handleTimeout()
{
    if (m_process->state() == QProcess::NotRunning) {
        return;
    }

    stopActiveTask(StopReason::TimedOut);
}

bool FrameExportService::validateRequest(const FrameIndex &frameIndex,
                                         qint64 uiFrameNumber,
                                         const QString &outputPath,
                                         ExportTask *task,
                                         QString *errorMessage) const
{
    if (!frameIndex.isComplete || frameIndex.frameTimesUs.isEmpty()) {
        *errorMessage = tr("精确导出需要完整且非空的帧索引。");
        return false;
    }

    if (!isValidUiFrameNumber(uiFrameNumber, frameIndex)) {
        *errorMessage = tr("UI帧号不在已扫描帧数范围内。");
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

    if (outputPath.trimmed().isEmpty()) {
        *errorMessage = tr("输出图片路径不能为空。");
        return false;
    }

    const QFileInfo outputFile(outputPath);
    const QString outputSuffix = outputFile.suffix().toLower();
    if (!isSupportedImageSuffix(outputSuffix)) {
        *errorMessage = tr("仅支持PNG、JPG和JPEG输出。");
        return false;
    }

    if (outputFile.completeBaseName().isEmpty()) {
        *errorMessage = tr("输出图片文件名无效。");
        return false;
    }

    const QFileInfo outputDirectory(outputFile.absolutePath());
    if (!outputDirectory.exists()
        || !outputDirectory.isDir()
        || !outputDirectory.isWritable()) {
        *errorMessage = tr("输出目录不存在、不是目录或不可写。");
        return false;
    }

    const QString absoluteVideoPath = videoFile.absoluteFilePath();
    const QString absoluteOutputPath = outputFile.absoluteFilePath();
    if (QString::compare(QDir::cleanPath(absoluteVideoPath),
                         QDir::cleanPath(absoluteOutputPath),
                         Qt::CaseInsensitive) == 0) {
        *errorMessage = tr("输出图片路径不能与输入视频路径相同。");
        return false;
    }

    if (outputFile.exists()
        && (!outputFile.isFile() || !outputFile.isWritable())) {
        *errorMessage = tr("现有输出目标不是可写普通文件。");
        return false;
    }

    task->videoPath = absoluteVideoPath;
    task->uiFrameNumber = uiFrameNumber;
    task->internalFrameIndex = toInternalFrameIndex(uiFrameNumber);
    task->outputPath = absoluteOutputPath;
    task->outputSuffix = outputSuffix;
    return true;
}

bool FrameExportService::createTemporaryOutput(
    ExportTask *task,
    QString *errorMessage) const
{
    const QFileInfo outputFile(task->outputPath);
    const QString temporaryTemplate = QDir(outputFile.absolutePath()).filePath(
        QStringLiteral(".%1.videomagic-XXXXXX.%2")
            .arg(outputFile.completeBaseName(), task->outputSuffix));
    QTemporaryFile temporaryFile(temporaryTemplate);
    temporaryFile.setAutoRemove(false);
    if (!temporaryFile.open()) {
        *errorMessage = tr("无法在输出目录创建临时图片：%1")
                            .arg(temporaryFile.errorString());
        return false;
    }

    task->temporaryOutputPath = temporaryFile.fileName();
    temporaryFile.close();
    return true;
}

bool FrameExportService::commitTemporaryOutput(
    const ExportTask &task,
    QString *errorMessage) const
{
    const QFileInfo temporaryFile(task.temporaryOutputPath);
    if (!temporaryFile.exists()
        || !temporaryFile.isFile()
        || temporaryFile.size() <= 0) {
        *errorMessage = tr("ffmpeg未生成有效的临时图片。");
        return false;
    }

    const QFileInfo outputFile(task.outputPath);
    if (outputFile.exists() && !QFile::remove(task.outputPath)) {
        *errorMessage = tr("无法覆盖现有输出图片。");
        return false;
    }

    if (!QFile::rename(task.temporaryOutputPath, task.outputPath)) {
        *errorMessage = tr("无法将临时图片移动到最终输出路径。");
        return false;
    }

    const QFileInfo committedFile(task.outputPath);
    if (!committedFile.exists()
        || !committedFile.isFile()
        || committedFile.size() <= 0) {
        QFile::remove(task.outputPath);
        *errorMessage = tr("最终输出图片校验失败。");
        return false;
    }

    return true;
}

void FrameExportService::startTask(ExportTask task, quint64 requestId)
{
    m_activeTask = task;
    m_activeRequestId = requestId;
    m_processErrorMessage.clear();
    m_outputBuffer.clear();
    m_standardError.clear();
    m_lastOutputFrameCount = -1;
    m_stopReason = StopReason::None;

    QString temporaryError;
    if (!createTemporaryOutput(&m_activeTask, &temporaryError)) {
        const ExportTask failedTask = m_activeTask;
        const quint64 failedRequestId = m_activeRequestId;
        finishActiveTask();
        if (failedRequestId == m_latestRequestId) {
            emit exportFailed(failedTask.videoPath,
                              failedTask.uiFrameNumber,
                              temporaryError);
        }
        startPendingTask();
        return;
    }

    QStringList arguments{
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
        QStringLiteral("select=eq(n\\,%1)")
            .arg(m_activeTask.internalFrameIndex),
        QStringLiteral("-frames:v"),
        QStringLiteral("1"),
        QStringLiteral("-fps_mode"),
        QStringLiteral("passthrough")
    };

    if (m_activeTask.outputSuffix == QStringLiteral("jpg")
        || m_activeTask.outputSuffix == QStringLiteral("jpeg")) {
        arguments.append({QStringLiteral("-q:v"), QStringLiteral("2")});
    }

    arguments.append({QStringLiteral("-y"),
                      m_activeTask.temporaryOutputPath});

    m_process->setProgram(m_ffmpegPath);
    m_process->setArguments(arguments);
    m_process->start();
    m_timeoutTimer->start(kStallTimeoutMs);
    emit exportStarted(m_activeTask.videoPath,
                       m_activeTask.uiFrameNumber,
                       m_activeTask.outputPath);
}

void FrameExportService::startPendingTask()
{
    if (m_pendingRequestId == 0
        || m_pendingRequestId != m_latestRequestId) {
        removeTemporaryOutput(m_pendingTask);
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

void FrameExportService::finishActiveTask()
{
    m_timeoutTimer->stop();
    m_activeTask = ExportTask{};
    m_activeRequestId = 0;
    m_processErrorMessage.clear();
    m_outputBuffer.clear();
    m_standardError.clear();
    m_lastOutputFrameCount = -1;
    m_stopReason = StopReason::None;
}

void FrameExportService::stopActiveTask(StopReason reason)
{
    m_timeoutTimer->stop();
    m_stopReason = reason;
    if (m_process->state() != QProcess::NotRunning) {
        m_process->kill();
    }
}

void FrameExportService::restartStallTimer()
{
    if (m_stopReason == StopReason::None
        && m_process->state() != QProcess::NotRunning) {
        m_timeoutTimer->start(kStallTimeoutMs);
    }
}

void FrameExportService::processOutputBuffer(bool processFinalLine)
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

bool FrameExportService::parseProgressLine(const QByteArray &line)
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

    if (key == "frame") {
        bool isValid = false;
        const qint64 outputFrameCount = value.toLongLong(&isValid);
        if (!isValid || outputFrameCount < 0) {
            return false;
        }

        if (outputFrameCount != m_lastOutputFrameCount) {
            m_lastOutputFrameCount = outputFrameCount;
            emit exportProgress(m_activeTask.uiFrameNumber,
                                outputFrameCount);
        }
        return false;
    }

    return false;
}

void FrameExportService::removeTemporaryOutput(
    const ExportTask &task) const
{
    if (!task.temporaryOutputPath.isEmpty()) {
        QFile::remove(task.temporaryOutputPath);
    }
}
