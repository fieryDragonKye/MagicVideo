#pragma once

#include <QIcon>
#include <QMainWindow>
#include <QMediaPlayer>
#include <QString>

class QFrame;
class QLabel;
class QLineEdit;
class QPushButton;
class QScrollArea;
class QSlider;
class QVideoWidget;
class QVBoxLayout;
class VideoPlayerController;

class MainWindow final : public QMainWindow
{
    Q_OBJECT

public:
    explicit MainWindow(QWidget *parent = nullptr);

private slots:
    void openVideo();
    void playVideo();
    void pauseVideo();
    void stopVideo();
    void handleMuteToggled(bool muted);
    void handleVolumeChanged(int volume);
    void handleProgressPressed();
    void handleProgressMoved(int value);
    void handleProgressReleased();
    void handlePositionChanged(qint64 position);
    void handleDurationChanged(qint64 duration);
    void handlePlaybackStateChanged(QMediaPlayer::PlaybackState state);
    void handleMediaStatusChanged(QMediaPlayer::MediaStatus status);
    void handleMediaError(QMediaPlayer::Error error, const QString &errorMessage);

private:
    static QString formatTime(qint64 milliseconds);

    void setupUi();
    QFrame *createHeader(QWidget *parentWidget);
    QFrame *createVideoPanel(QWidget *parentWidget);
    QScrollArea *createSidePanel(QWidget *parentWidget);
    QFrame *createInfoCard(QWidget *parentWidget);
    QFrame *createTranscodeCard(QWidget *parentWidget);
    QFrame *createExportCard(QWidget *parentWidget);
    QWidget *createCardHeader(const QString &title,
                              const QString &iconPath,
                              QWidget *parentWidget);
    void setupVideoArea(QWidget *parentWidget, QVBoxLayout *mainLayout);
    void setupControlArea(QWidget *parentWidget, QVBoxLayout *mainLayout);
    void setupPathArea(QWidget *parentWidget, QVBoxLayout *mainLayout);
    void setupIcons();
    void setupStartupVerification();
    bool loadStyleSheet();
    QIcon loadIcon(const QString &resourcePath) const;
    bool verifyResources() const;
    void connectUi();
    void connectPlayerController();
    void resetPlaybackInfo();
    void updatePlaybackControls();
    void updateTimeLabel(qint64 position);
    void setStatusText(const QString &statusText);
    qint64 positionFromSlider(int sliderValue) const;
    int sliderFromPosition(qint64 position) const;

    VideoPlayerController *m_playerController = nullptr;
    QVideoWidget *m_videoWidget = nullptr;
    QPushButton *m_openButton = nullptr;
    QPushButton *m_playButton = nullptr;
    QPushButton *m_pauseButton = nullptr;
    QPushButton *m_stopButton = nullptr;
    QPushButton *m_muteButton = nullptr;
    QSlider *m_progressSlider = nullptr;
    QSlider *m_volumeSlider = nullptr;
    QLabel *m_timeLabel = nullptr;
    QLineEdit *m_pathEdit = nullptr;
    QLabel *m_statusLabel = nullptr;
    QMediaPlayer::PlaybackState m_playbackState = QMediaPlayer::StoppedState;
    QMediaPlayer::MediaStatus m_mediaStatus = QMediaPlayer::NoMedia;
    qint64 m_position = 0;
    qint64 m_duration = 0;
    bool m_isSeeking = false;
    bool m_hasMedia = false;
    bool m_isStyleLoaded = false;
};
