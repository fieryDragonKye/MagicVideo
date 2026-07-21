#pragma once

#include <QMediaPlayer>
#include <QObject>
#include <QString>

class QAudioOutput;
class QVideoWidget;

class VideoPlayerController final : public QObject
{
    Q_OBJECT

public:
    explicit VideoPlayerController(QObject *parent = nullptr);

    QString videoPath() const;

    void loadVideo(const QString &videoPath);
    void play();
    void pause();
    void stop();
    void setPosition(qint64 position);
    void setVolume(int volume);
    void setMuted(bool muted);
    void setVideoOutput(QVideoWidget *videoWidget);

signals:
    void positionChanged(qint64 position);
    void durationChanged(qint64 duration);
    void playbackStateChanged(QMediaPlayer::PlaybackState state);
    void mediaStatusChanged(QMediaPlayer::MediaStatus status);
    void bufferProgressChanged(float progress);
    void errorOccurred(QMediaPlayer::Error error, const QString &errorMessage);

private:
    QMediaPlayer *m_player = nullptr;
    QAudioOutput *m_audioOutput = nullptr;
    QString m_videoPath;
};
