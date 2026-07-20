#pragma once

#include "frame/FrameIndex.h"

#include <QByteArray>
#include <QObject>
#include <QString>

class QProcess;
class QTimer;

class FrameExportService final : public QObject
{
    Q_OBJECT

public:
    explicit FrameExportService(const QString &ffmpegPath,
                                QObject *parent = nullptr);
    ~FrameExportService() override;

    void exportFrame(const FrameIndex &frameIndex,
                     qint64 uiFrameNumber,
                     const QString &outputPath);
    void cancel();
    bool isRunning() const;

signals:
    void exportStarted(const QString &videoPath,
                       qint64 uiFrameNumber,
                       const QString &outputPath);
    void exportProgress(qint64 uiFrameNumber, qint64 outputFrameCount);
    void exportSucceeded(const QString &videoPath,
                         qint64 uiFrameNumber,
                         const QString &outputPath);
    void exportFailed(const QString &videoPath,
                      qint64 uiFrameNumber,
                      const QString &message);
    void exportCanceled(const QString &videoPath, qint64 uiFrameNumber);

private slots:
    void handleStandardOutput();
    void handleStandardError();
    void handleProcessFinished(int exitCode);
    void handleProcessError();
    void handleTimeout();

private:
    struct ExportTask
    {
        QString videoPath;
        QString outputPath;
        QString temporaryOutputPath;
        QString outputSuffix;
        qint64 uiFrameNumber = 0;
        qint64 internalFrameIndex = -1;
    };

    enum class StopReason
    {
        None,
        Canceled,
        Superseded,
        TimedOut,
        ProcessError
    };

    static constexpr int kStallTimeoutMs = 60000;
    static constexpr qsizetype kMaximumStandardErrorBytes = 64 * 1024;

    bool validateRequest(const FrameIndex &frameIndex,
                         qint64 uiFrameNumber,
                         const QString &outputPath,
                         ExportTask *task,
                         QString *errorMessage) const;
    bool createTemporaryOutput(ExportTask *task,
                               QString *errorMessage) const;
    bool commitTemporaryOutput(const ExportTask &task,
                               QString *errorMessage) const;
    void startTask(ExportTask task, quint64 requestId);
    void startPendingTask();
    void finishActiveTask();
    void stopActiveTask(StopReason reason);
    void restartStallTimer();
    void processOutputBuffer(bool processFinalLine);
    bool parseProgressLine(const QByteArray &line);
    void removeTemporaryOutput(const ExportTask &task) const;

    QProcess *m_process = nullptr;
    QTimer *m_timeoutTimer = nullptr;
    QString m_ffmpegPath;
    QString m_processErrorMessage;
    QByteArray m_outputBuffer;
    QByteArray m_standardError;
    ExportTask m_activeTask;
    ExportTask m_pendingTask;
    qint64 m_lastOutputFrameCount = -1;
    quint64 m_requestSequence = 0;
    quint64 m_latestRequestId = 0;
    quint64 m_activeRequestId = 0;
    quint64 m_pendingRequestId = 0;
    StopReason m_stopReason = StopReason::None;
};
