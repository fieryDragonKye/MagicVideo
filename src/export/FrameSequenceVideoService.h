#pragma once

#include <QByteArray>
#include <QObject>
#include <QSize>
#include <QString>
#include <QStringList>
#include <QVector>

class QProcess;
class QTimer;

class FrameSequenceVideoService final : public QObject
{
    Q_OBJECT

public:
    explicit FrameSequenceVideoService(const QString &ffmpegPath,
                                       const QString &ffprobePath,
                                       QObject *parent = nullptr);
    ~FrameSequenceVideoService() override;

    void createVideo(const QString &sequenceDirectory,
                     const QString &outputFilePath);
    void cancel();
    bool isRunning() const;

signals:
    void videoCreationStarted(const QString &sequenceDirectory,
                              const QString &outputFilePath,
                              qint64 totalFrames,
                              qint64 totalDurationUs);
    void videoCreationProgress(qint64 encodedFrames,
                               qint64 totalFrames,
                               qint64 outputTimeUs,
                               qint64 totalDurationUs);
    void videoCreationSucceeded(const QString &sequenceDirectory,
                                const QString &outputFilePath,
                                qint64 totalFrames,
                                qint64 expectedDurationUs,
                                qint64 actualDurationUs);
    void videoCreationFailed(const QString &sequenceDirectory,
                             const QString &outputFilePath,
                             const QString &message);
    void videoCreationCanceled(const QString &sequenceDirectory,
                               const QString &outputFilePath);

private slots:
    void validateNextImage();
    void handleStandardOutput();
    void handleStandardError();
    void handleProcessFinished(int exitCode);
    void handleProcessError();
    void handleStallTimeout();
    void handleForceKillTimeout();

private:
    struct FrameEntry
    {
        qint64 uiFrame = 0;
        qint64 internalIndex = -1;
        qint64 sourceTimeUs = 0;
        qint64 sequenceTimeUs = 0;
        qint64 durationUs = 0;
        QString fileName;
        QString absoluteFilePath;
    };

    struct VideoTask
    {
        QString sequenceDirectory;
        QString outputFilePath;
        QString temporaryDirectory;
        QString manifestPath;
        QString encodedWithSentinelPath;
        QString temporaryOutputPath;
        QVector<FrameEntry> frames;
        QSize frameSize;
        qint64 totalDurationUs = 0;
        qint64 minimumFrameDurationUs = 0;
        quint64 requestId = 0;
    };

    struct VideoRequest
    {
        QString sequenceDirectory;
        QString outputFilePath;
        quint64 requestId = 0;
    };

    enum class State
    {
        Idle,
        Encoding,
        Validating,
        Canceling
    };

    enum class ProcessStage
    {
        None,
        EncodingWithSentinel,
        RemovingSentinel,
        ValidatingOutput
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
    static constexpr int kForceKillDelayMs = 1500;
    static constexpr qsizetype kMaximumStandardErrorBytes = 64 * 1024;
    static constexpr qsizetype kMaximumProbeOutputBytes = 1024 * 1024;

    bool validateRequest(const VideoRequest &request,
                         VideoTask *task,
                         QString *errorMessage) const;
    bool readFrameIndexCsv(const QString &csvPath,
                           const QString &sequenceDirectory,
                           VideoTask *task,
                           QString *errorMessage) const;
    bool validateImage(const FrameEntry &frame,
                       QSize *imageSize,
                       QString *errorMessage) const;
    bool createTemporaryDirectory(VideoTask *task,
                                  QString *errorMessage) const;
    bool writeConcatManifest(const VideoTask &task,
                             QString *errorMessage) const;
    bool validateProbeOutput(const VideoTask &task,
                             qint64 *actualDurationUs,
                             QString *errorMessage) const;
    bool commitOutput(VideoTask *task,
                      QString *errorMessage) const;

    void startRequest(const VideoRequest &request);
    void startPendingRequest();
    void startEncoding();
    void startSentinelRemoval();
    void startOutputValidation();
    void startProcess(ProcessStage stage,
                      const QString &program,
                      const QStringList &arguments);
    void finishSuccessfulTask(qint64 actualDurationUs);
    void finishFailedTask(const QString &message);
    void finishStoppedTask();
    void clearActiveTask();
    void stopActiveTask(StopReason reason);
    void restartStallTimer();
    void processProgressBuffer(bool processFinalLine);
    void processProgressLine(const QByteArray &line);
    void finishProgressBlock(const QByteArray &value);
    void updateProgressFromBlock();
    bool removeTemporaryDirectory(const VideoTask &task) const;

    QProcess *m_process = nullptr;
    QTimer *m_imageValidationTimer = nullptr;
    QTimer *m_stallTimer = nullptr;
    QTimer *m_forceKillTimer = nullptr;
    QString m_ffmpegPath;
    QString m_ffprobePath;
    VideoTask m_activeTask;
    VideoRequest m_pendingRequest;
    State m_state = State::Idle;
    ProcessStage m_processStage = ProcessStage::None;
    StopReason m_stopReason = StopReason::None;
    QByteArray m_outputBuffer;
    QByteArray m_probeOutput;
    QByteArray m_standardError;
    QString m_processErrorMessage;
    qsizetype m_imageValidationIndex = 0;
    qint64 m_progressBlockFrame = -1;
    qint64 m_progressBlockOutputTimeUs = -1;
    qint64 m_lastReportedFrame = -1;
    qint64 m_lastReportedOutputTimeUs = -1;
    quint64 m_requestSequence = 0;
    quint64 m_latestRequestId = 0;
    bool m_hasPendingRequest = false;
};
