#pragma once

#include "frame/FrameIndex.h"

#include <QByteArray>
#include <QHash>
#include <QObject>
#include <QString>
#include <QVector>

#include <limits>

class QProcess;
class QTimer;

class FrameIndexService final : public QObject
{
    Q_OBJECT

public:
    explicit FrameIndexService(const QString &ffprobePath,
                               QObject *parent = nullptr);

    void buildIndex(const QString &videoPath);
    void cancel();
    bool isRunning() const;

signals:
    void indexStarted(const QString &videoPath);
    void indexProgress(const QString &videoPath, qint64 parsedFrameCount);
    void indexSucceeded(const FrameIndex &frameIndex);
    void indexFailed(const QString &videoPath, const QString &message);
    void indexCanceled(const QString &videoPath);

private slots:
    void handleStandardOutput();
    void handleStandardError();
    void handleProcessFinished(int exitCode);
    void handleProcessError();
    void handleTimeout();

private:
#ifdef VIDEOMAGIC_PLAYBACK_TEST_PROBE
    friend class PlaybackBackendSmoke;
#endif
    struct FrameTimestampCandidate
    {
        qint64 bestEffortTimestamp = std::numeric_limits<qint64>::min();
        qint64 bestEffortTimeUs = std::numeric_limits<qint64>::min();
        qint64 pts = std::numeric_limits<qint64>::min();
        qint64 ptsTimeUs = std::numeric_limits<qint64>::min();
    };

    enum class StopReason
    {
        None,
        Canceled,
        Superseded,
        TimedOut,
        ProcessError,
        ParseError
    };

    static constexpr int kStallTimeoutMs = 60000;
    static constexpr qsizetype kMaximumStandardErrorBytes = 64 * 1024;
    static constexpr qint64 kProgressInterval = 100;

    void startIndex(const QString &videoPath, quint64 requestId);
    void startPendingIndex();
    void finishActiveIndex();
    void stopActiveIndex(StopReason reason);
    void restartStallTimer();
    void processOutputBuffer(bool processFinalLine);
    bool parseOutputLine(const QByteArray &line, QString *errorMessage);
    bool parseFrameValues(const QHash<QByteArray, QByteArray> &values,
                          QString *errorMessage);
    bool parseStreamValues(const QHash<QByteArray, QByteArray> &values,
                           QString *errorMessage);
    bool resolveFrameTimeUs(const FrameTimestampCandidate &candidate,
                            qint64 *frameTimeUs) const;
    bool finalizeIndex(FrameIndex *frameIndex, QString *errorMessage) const;
    bool validateRequest(const QString &videoPath,
                         QString *absolutePath,
                         QString *errorMessage) const;
    QByteArray cacheFingerprint(const QString &videoPath) const;
    QString cacheFilePath(const QString &videoPath) const;
    bool readCachedIndex(const QString &videoPath, const QByteArray &fingerprint,
                         FrameIndex *frameIndex) const;
    void writeCachedIndex(const FrameIndex &frameIndex, const QByteArray &fingerprint) const;

    QProcess *m_process = nullptr;
    QTimer *m_timeoutTimer = nullptr;
    QString m_ffprobePath;
    QString m_cacheDirectory;
    QString m_activeVideoPath;
    QString m_pendingVideoPath;
    QString m_processErrorMessage;
    QString m_parseErrorMessage;
    QByteArray m_outputBuffer;
    QByteArray m_standardError;
    QByteArray m_activeCacheFingerprint;
    QVector<FrameTimestampCandidate> m_frameCandidates;
    qint64 m_timeBaseNumerator = 0;
    qint64 m_timeBaseDenominator = 0;
    qint64 m_mediaDurationUs = 0;
    quint64 m_requestSequence = 0;
    quint64 m_latestRequestId = 0;
    quint64 m_activeRequestId = 0;
    quint64 m_pendingRequestId = 0;
    bool m_hasStreamInfo = false;
    bool m_cacheDeliveryPending = false;
    StopReason m_stopReason = StopReason::None;
};
