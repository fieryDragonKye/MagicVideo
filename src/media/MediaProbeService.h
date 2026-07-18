#pragma once

#include "media/MediaInfo.h"

#include <QObject>
#include <QString>

class QProcess;
class QTimer;

class MediaProbeService final : public QObject
{
    Q_OBJECT

public:
    explicit MediaProbeService(const QString &ffprobePath,
                               QObject *parent = nullptr);

    void probe(const QString &videoPath);
    void cancel();
    bool isRunning() const;

signals:
    void probeStarted(const QString &videoPath);
    void probeSucceeded(const MediaInfo &mediaInfo);
    void probeFailed(const QString &videoPath, const QString &message);
    void probeCanceled(const QString &videoPath);

private slots:
    void handleProcessFinished(int exitCode);
    void handleProcessError();
    void handleTimeout();

private:
    enum class StopReason
    {
        None,
        Canceled,
        Superseded,
        TimedOut,
        ProcessError
    };

    static constexpr int kProbeTimeoutMs = 15000;

    void startProbe(const QString &videoPath, quint64 requestId);
    void startPendingProbe();
    void finishActiveProbe();
    void stopActiveProbe(StopReason reason);
    bool validateRequest(const QString &videoPath,
                         QString *absolutePath,
                         QString *errorMessage) const;
    static bool parseMediaInfo(const QByteArray &jsonData,
                               const QString &videoPath,
                               MediaInfo *mediaInfo,
                               QString *errorMessage);

    QProcess *m_process = nullptr;
    QTimer *m_timeoutTimer = nullptr;
    QString m_ffprobePath;
    QString m_activeVideoPath;
    QString m_pendingVideoPath;
    QString m_processErrorMessage;
    quint64 m_requestSequence = 0;
    quint64 m_latestRequestId = 0;
    quint64 m_activeRequestId = 0;
    quint64 m_pendingRequestId = 0;
    StopReason m_stopReason = StopReason::None;
};
