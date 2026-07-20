#pragma once

#include "frame/FrameIndex.h"

#include <QByteArray>
#include <QObject>
#include <QString>
#include <QVector>

class QProcess;
class QTimer;

class FrameSequenceExportService final : public QObject
{
    Q_OBJECT

public:
    explicit FrameSequenceExportService(const QString &ffmpegPath,
                                        QObject *parent = nullptr);
    ~FrameSequenceExportService() override;

    void exportRange(const FrameIndex &frameIndex,
                     qint64 startUiFrame,
                     qint64 endUiFrame,
                     const QString &outputDirectory);
    void cancel();
    bool isRunning() const;

signals:
    void exportStarted(const QString &videoPath,
                       qint64 startUiFrame,
                       qint64 endUiFrame,
                       const QString &outputDirectory);
    void exportProgress(qint64 exportedCount,
                        qint64 totalCount,
                        qint64 currentUiFrame);
    void exportSucceeded(const QString &videoPath,
                         qint64 startUiFrame,
                         qint64 endUiFrame,
                         const QString &outputDirectory);
    void exportFailed(const QString &videoPath,
                      qint64 startUiFrame,
                      qint64 endUiFrame,
                      const QString &message);
    void exportCanceled(const QString &videoPath,
                        qint64 startUiFrame,
                        qint64 endUiFrame);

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
        QString outputDirectory;
        QString temporaryDirectory;
        QVector<qint64> frameTimesUs;
        QVector<qint64> frameDurationsUs;
        qint64 sourceFirstFrameTimeUs = 0;
        qint64 startUiFrame = 0;
        qint64 endUiFrame = 0;
        qint64 startInternalFrame = -1;
        qint64 endInternalFrame = -1;
        qint64 totalCount = 0;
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
                         qint64 startUiFrame,
                         qint64 endUiFrame,
                         const QString &outputDirectory,
                         ExportTask *task,
                         QString *errorMessage) const;
    bool createTemporaryDirectory(ExportTask *task,
                                  QString *errorMessage) const;
    bool validateTemporaryOutput(const ExportTask &task,
                                 QString *errorMessage) const;
    bool writeFrameIndexCsv(const ExportTask &task,
                            QString *errorMessage) const;
    bool commitTemporaryDirectory(const ExportTask &task,
                                  QString *errorMessage) const;
    void startTask(ExportTask task, quint64 requestId);
    void startPendingTask();
    void finishActiveTask();
    void stopActiveTask(StopReason reason);
    void restartStallTimer();
    void processOutputBuffer(bool processFinalLine);
    bool parseProgressLine(const QByteArray &line);
    bool removeTemporaryDirectory(const ExportTask &task) const;
    QString frameFileName(qint64 uiFrameNumber) const;

    QProcess *m_process = nullptr;
    QTimer *m_timeoutTimer = nullptr;
    QString m_ffmpegPath;
    QString m_processErrorMessage;
    QByteArray m_outputBuffer;
    QByteArray m_standardError;
    ExportTask m_activeTask;
    ExportTask m_pendingTask;
    qint64 m_lastExportedCount = -1;
    quint64 m_requestSequence = 0;
    quint64 m_latestRequestId = 0;
    quint64 m_activeRequestId = 0;
    quint64 m_pendingRequestId = 0;
    StopReason m_stopReason = StopReason::None;
};
