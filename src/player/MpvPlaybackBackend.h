#pragma once

#include <QHash>
#include <QElapsedTimer>
#include <QImage>
#include <QJsonObject>
#include "player/PlaybackTypes.h"
#include <QObject>
#include <QString>
#include <QtGui/qwindowdefs.h>

#include <atomic>
#include <optional>

struct mpv_handle;
struct mpv_event_property;
class QTimer;

class MpvPlaybackBackend final : public QObject
{
    Q_OBJECT

public:
    explicit MpvPlaybackBackend(QObject *parent = nullptr);
    ~MpvPlaybackBackend() override;

    bool initialize(WId windowId);
    void shutdown();
    void loadVideo(const QString &path);
    void play();
    void pause();
    void stop();
    bool stepFrame(int direction);
    bool locateIndexedSourceFrame(qint64 ordinal);
    bool locatePausedSourceFrame();
    void cancelIndexedSourceFrame();
    QJsonObject confirmedSourceFrame() const;
    bool sourceFrameMatches(const QJsonObject &expected) const;
    QSize sourceFramePixelSize() const;
    quint64 requestSourceFrameImage(const QJsonObject &expected);
    void cancelSourceFrameImage();
    bool isSourceFrameImagePending() const;
    void setPosition(qint64 milliseconds);
    void setPositionUs(qint64 microseconds);
    void setVolume(int volume);
    void setMuted(bool muted);

signals:
    void positionChanged(qint64 position);
    void timeSeekCommandsDrained();
    void durationChanged(qint64 duration);
    void playbackStateChanged(PlaybackTypes::PlaybackState state);
    void mediaStatusChanged(PlaybackTypes::MediaStatus status);
    void errorOccurred(PlaybackTypes::Error error, const QString &message);
    void sourceFrameIdentityChanged(const QJsonObject &identity);
    void sourceFrameLocationFailed(const QString &message);
    void sourceFrameIndexProgress(qint64 frames);
    void sourceFrameImageFinished(quint64 ticket, const QImage &image,
        const QJsonObject &expected, const QJsonObject &after, int error);
#ifdef VIDEOMAGIC_PLAYBACK_TEST_PROBE
    void sourceFrameImageCopied(quint64 ticket, bool hasImage);
#endif

private:
#ifdef VIDEOMAGIC_PLAYBACK_DIAGNOSTICS
    friend class MainWindow;
#endif
#ifdef VIDEOMAGIC_PLAYBACK_TEST_PROBE
    friend class PlaybackBackendSmoke;
#endif
    enum Property : quint64 { Position = 1, Duration, Paused, EndReached, Seeking };
    enum class RequestKind { Load, Control, Seek, Setting };
    struct Request
    {
        RequestKind kind = RequestKind::Setting;
        quint64 generation = 0;
        quint64 controlSequence = 0;
        QString action;
    };

    static void wakeup(void *context);
    void processEvents();
    bool observeProperties();
    void startPendingLoad();
    void submitPendingSeek();
    void submitPendingFrameStep();
    void applyPlaybackState();
    void publishPlaybackState();
    void handleProperty(quint64 propertyId, const mpv_event_property &property);
    void handleReply(quint64 requestId, int error);
    void setFlag(const char *name, bool value, const QString &action,
                 RequestKind kind = RequestKind::Setting);
    quint64 sendCommand(const char **arguments, const QString &action,
                        RequestKind kind);
    void reportError(const QString &action, int error);
    bool isCurrentMedia() const;
    bool beginIndexedSourceFrame(qint64 ordinal);
    void clearIndexedSourceFrame();
    void pollIndexedSourceFrame();
    bool indexedBuildStalled(qint64 frames, qint64 elapsedMs);
    QByteArray sourceIndexCacheFingerprint() const;
    QString sourceIndexCachePath() const;
    QByteArray readSourceIndexCache() const;
    bool restoreSourceIndexCache(const QJsonObject &index);
    void saveSourceIndexCache();
    void handleSourceFrameImageReply(quint64 ticket, int error, void *data);
    QJsonObject indexedProperty(const char *name) const;
    QJsonObject indexedCommand(const QStringList &arguments, int *error);
    static qint64 millisecondsFromSeconds(double seconds);

    mpv_handle *m_handle = nullptr;
    std::atomic_bool m_dispatchQueued = false;
    QHash<quint64, Request> m_requests;
    QHash<quint64, Property> m_propertyObservers;
    std::optional<QString> m_pendingLoad;
    std::optional<qint64> m_pendingSeek;
    std::optional<int> m_pendingFrameStep;
    quint64 m_nextRequestId = 1;
    quint64 m_nextObserverId = 1;
    quint64 m_generation = 0;
    quint64 m_loadingGeneration = 0;
    quint64 m_entryGeneration = 0;
    quint64 m_controlSequence = 0;
    quint64 m_activeSeekRequestId = 0;
    qint64 m_entryId = -1;
    bool m_loadInProgress = false;
    bool m_mediaLoaded = false;
    bool m_wantsPlaying = false;
    bool m_isPaused = true;
    bool m_isStopped = true;
    bool m_endReached = false;
    QTimer *m_indexedTimer = nullptr;
    QElapsedTimer m_indexedClock;
    QJsonObject m_sourceFrameIdentity;
    int m_indexedPhase = 0;
    quint64 m_indexedGeneration = 0;
    quint64 m_indexedRequest = 0;
    qint64 m_indexedFile = -1;
    qint64 m_indexedOrdinal = -1;
    qint64 m_indexedStream = -1;
    qint64 m_indexedBuildFrames = 0;
    qint64 m_indexedBuildProgressMs = 0;
    QJsonObject m_pausedFrame;
    QString m_sourceCacheDirectory;
    QString m_sourceCacheVideo;
    QByteArray m_sourceCacheEngine;
    QByteArray m_sourceCacheMedia;
    QByteArray m_sourceCacheFingerprint;
    qint64 m_sourceCacheStream = -1;
    qint64 m_sourceCacheSavedFrames = 0;
    bool m_sourceCacheAttempted = false;
    quint64 m_imageTicket = 0;
    quint64 m_imageEpoch = 0;
    quint64 m_imageRequestEpoch = 0;
    QJsonObject m_imageExpected;
};