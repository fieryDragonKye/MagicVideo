#pragma once

#include <QByteArray>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVector>

class QProcess;
class QTimer;

struct VideoTranscodeRequest
{
    QString inputFilePath;
    QString outputFilePath;
    int targetWidth = 0;
    int targetHeight = 0;
    double targetFrameRate = 0.0;
};

struct VideoTranscodeResult
{
    QString inputFilePath;
    QString outputFilePath;
    QString containerFormat;
    int inputWidth = 0;
    int inputHeight = 0;
    int outputWidth = 0;
    int outputHeight = 0;
    double outputFrameRate = 0.0;
    qint64 inputDurationUs = 0;
    qint64 outputDurationUs = 0;
    qint64 videoDurationUs = 0;
    qint64 audioDurationUs = 0;
    qint64 outputFrameCount = 0;
    bool inputHasAudio = false;
    bool outputHasAudio = false;
    bool isUpscaling = false;
    bool inputLikelyVfr = false;
    bool outputLikelyVfr = false;
};

Q_DECLARE_METATYPE(VideoTranscodeRequest)
Q_DECLARE_METATYPE(VideoTranscodeResult)

class VideoTranscodeService final : public QObject
{
    Q_OBJECT

public:
    explicit VideoTranscodeService(const QString &ffmpegPath,
                                   const QString &ffprobePath,
                                   QObject *parent = nullptr);
    ~VideoTranscodeService() override;

    void transcode(const VideoTranscodeRequest &request);
    void cancel();
    bool isRunning() const;

signals:
    void transcodeStarted(const VideoTranscodeRequest &request,
                          qint64 totalDurationUs,
                          bool isUpscaling);
    void transcodeProgress(qint64 processedFrames,
                           qint64 outputTimeUs,
                           qint64 totalDurationUs);
    void transcodeSucceeded(const VideoTranscodeRequest &request,
                            const VideoTranscodeResult &result);
    void transcodeFailed(const VideoTranscodeRequest &request,
                         const QString &message);
    void transcodeCanceled(const VideoTranscodeRequest &request);

private slots:
    void handleStandardOutput();
    void handleStandardError();
    void handleProcessFinished(int exitCode);
    void handleProcessError();
    void handleStallTimeout();
    void handleForceKillTimeout();

private:
    struct MediaDescription
    {
        QString containerFormat;
        QString majorBrand;
        QString videoCodec;
        QString pixelFormat;
        QString colorTransfer;
        QString audioCodec;
        int width = 0;
        int height = 0;
        int rotation = 0;
        int audioSampleRate = 0;
        int audioChannels = 0;
        int videoStreamIndex = -1;
        int videoStreamOrdinal = -1;
        int audioStreamOrdinal = -1;
        double averageFrameRate = 0.0;
        double referenceFrameRate = 0.0;
        qint64 durationUs = 0;
        qint64 videoDurationUs = 0;
        qint64 audioDurationUs = 0;
        qint64 videoPacketCount = 0;
        QVector<qint64> sampledVideoFrameTimesUs;
        int videoStreamCount = 0;
        int audioStreamCount = 0;
        bool hasAudio = false;
        bool isLikelyVfr = false;
    };

    struct TranscodeTask
    {
        VideoTranscodeRequest request;
        MediaDescription input;
        QString temporaryDirectory;
        QString temporaryOutputPath;
        quint64 requestId = 0;
        bool isUpscaling = false;
    };

    struct PendingRequest
    {
        VideoTranscodeRequest request;
        quint64 requestId = 0;
    };

    enum class State
    {
        Idle,
        Probing,
        Encoding,
        Validating,
        Canceling
    };

    enum class ProcessStage
    {
        None,
        ProbingInput,
        Encoding,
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

    bool validateRequest(const VideoTranscodeRequest &request,
                         TranscodeTask *task,
                         QString *errorMessage) const;
    bool parseMediaDescription(const QByteArray &probeOutput,
                               MediaDescription *description,
                               QString *errorMessage) const;
    bool validateInputDescription(TranscodeTask *task,
                                  QString *errorMessage) const;
    bool validateOutputDescription(const TranscodeTask &task,
                                   const MediaDescription &output,
                                   VideoTranscodeResult *result,
                                   QString *errorMessage) const;
    bool createTemporaryDirectory(TranscodeTask *task,
                                  QString *errorMessage) const;
    bool commitOutput(TranscodeTask *task,
                      QString *errorMessage) const;
    bool removeTemporaryDirectory(const TranscodeTask &task) const;

    void startRequest(const PendingRequest &request);
    void startPendingRequest();
    void startInputProbe();
    void startEncoding();
    void startOutputValidation();
    void startProcess(ProcessStage stage,
                      const QString &program,
                      const QStringList &arguments);
    QStringList encodingArguments() const;
    QString videoFilter() const;
    void finishSuccessfulTask(const VideoTranscodeResult &result);
    void finishFailedTask(const QString &message);
    void finishStoppedTask();
    void clearActiveTask();
    void stopActiveTask(StopReason reason);
    void restartStallTimer();
    void processProgressBuffer(bool processFinalLine);
    void processProgressLine(const QByteArray &line);
    void finishProgressBlock(const QByteArray &value);
    void updateProgressFromBlock();

    QProcess *m_process = nullptr;
    QTimer *m_stallTimer = nullptr;
    QTimer *m_forceKillTimer = nullptr;
    QString m_ffmpegPath;
    QString m_ffprobePath;
    TranscodeTask m_activeTask;
    PendingRequest m_pendingRequest;
    State m_state = State::Idle;
    ProcessStage m_processStage = ProcessStage::None;
    StopReason m_stopReason = StopReason::None;
    QByteArray m_outputBuffer;
    QByteArray m_probeOutput;
    QByteArray m_standardError;
    QString m_processErrorMessage;
    qint64 m_progressBlockFrame = -1;
    qint64 m_progressBlockOutputTimeUs = -1;
    qint64 m_lastReportedFrame = -1;
    qint64 m_lastReportedOutputTimeUs = -1;
    quint64 m_requestSequence = 0;
    quint64 m_latestRequestId = 0;
    bool m_hasPendingRequest = false;
    bool m_receivedProgressEnd = false;
};
