#include "ui/MainWindow.h"

#include "player/VideoPlayerController.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QSizePolicy>
#include <QSlider>
#include <QTimer>
#include <QVBoxLayout>
#include <QVideoWidget>
#include <QWidget>
#include <QtGlobal>

namespace
{
constexpr int kProgressMaximum = 10000;
constexpr int kDefaultVolume = 100;
}

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent)
    , m_playerController(new VideoPlayerController(this))
{
    setupUi();
    connectUi();
    connectPlayerController();

    m_playerController->setVideoOutput(m_videoWidget);
    m_playerController->setVolume(m_volumeSlider->value());
    updatePlaybackControls();
    setupStartupVerification();
}

void MainWindow::openVideo()
{
    const QString videoPath = QFileDialog::getOpenFileName(
        this,
        tr("选择视频"),
        QString(),
        tr("视频文件 (*.mp4 *.mkv *.avi *.mov *.wmv *.m4v *.webm);;所有文件 (*.*)"));

    if (videoPath.isEmpty()) {
        return;
    }

    const QFileInfo videoFile(videoPath);
    if (!videoFile.exists() || !videoFile.isFile() || !videoFile.isReadable()) {
        QMessageBox::warning(this, tr("无法打开视频"),
                             tr("所选文件不存在、不是普通文件或不可读。"));
        return;
    }

    const QString absolutePath = videoFile.absoluteFilePath();
    m_hasMedia = false;
    m_playbackState = QMediaPlayer::StoppedState;
    m_mediaStatus = QMediaPlayer::LoadingMedia;
    resetPlaybackInfo();
    m_pathEdit->setText(QDir::toNativeSeparators(absolutePath));
    setStatusText(tr("正在加载视频…"));
    updatePlaybackControls();
    m_playerController->loadVideo(absolutePath);
}

void MainWindow::playVideo()
{
    if (!m_hasMedia) {
        return;
    }

    m_playerController->play();
}

void MainWindow::pauseVideo()
{
    if (!m_hasMedia || m_playbackState != QMediaPlayer::PlayingState) {
        return;
    }

    m_playerController->pause();
}

void MainWindow::stopVideo()
{
    if (!m_hasMedia) {
        return;
    }

    m_playerController->stop();
}

void MainWindow::handleMuteToggled(bool muted)
{
    m_playerController->setMuted(muted);
    m_muteButton->setText(muted ? tr("取消静音") : tr("静音"));
}

void MainWindow::handleVolumeChanged(int volume)
{
    m_playerController->setVolume(volume);
}

void MainWindow::handleProgressPressed()
{
    if (m_hasMedia && m_duration > 0) {
        m_isSeeking = true;
    }
}

void MainWindow::handleProgressMoved(int value)
{
    if (!m_isSeeking || m_duration <= 0) {
        return;
    }

    updateTimeLabel(positionFromSlider(value));
}

void MainWindow::handleProgressReleased()
{
    if (!m_isSeeking) {
        return;
    }

    m_isSeeking = false;
    if (!m_hasMedia || m_duration <= 0) {
        return;
    }

    m_position = positionFromSlider(m_progressSlider->value());
    updateTimeLabel(m_position);
    m_playerController->setPosition(m_position);
}

void MainWindow::handlePositionChanged(qint64 position)
{
    m_position = qMax<qint64>(0, position);
    if (m_isSeeking) {
        return;
    }

    m_progressSlider->setValue(sliderFromPosition(m_position));
    updateTimeLabel(m_position);
}

void MainWindow::handleDurationChanged(qint64 duration)
{
    m_duration = qMax<qint64>(0, duration);
    if (m_duration == 0) {
        m_progressSlider->setValue(0);
    }

    if (!m_isSeeking) {
        updateTimeLabel(m_position);
    }

    updatePlaybackControls();
}

void MainWindow::handlePlaybackStateChanged(QMediaPlayer::PlaybackState state)
{
    m_playbackState = state;
    updatePlaybackControls();

    if (!m_hasMedia) {
        return;
    }

    if (m_mediaStatus == QMediaPlayer::EndOfMedia) {
        setStatusText(tr("播放结束"));
        return;
    }

    switch (state) {
    case QMediaPlayer::PlayingState:
        setStatusText(tr("正在播放"));
        break;
    case QMediaPlayer::PausedState:
        setStatusText(tr("已暂停"));
        break;
    case QMediaPlayer::StoppedState:
        setStatusText(tr("已停止"));
        break;
    }
}

void MainWindow::handleMediaStatusChanged(QMediaPlayer::MediaStatus status)
{
    m_mediaStatus = status;

    switch (status) {
    case QMediaPlayer::NoMedia:
        m_hasMedia = false;
        setStatusText(tr("未加载视频"));
        break;
    case QMediaPlayer::LoadingMedia:
        m_hasMedia = false;
        setStatusText(tr("正在加载视频…"));
        break;
    case QMediaPlayer::LoadedMedia:
        m_hasMedia = true;
        setStatusText(tr("视频已加载"));
        break;
    case QMediaPlayer::StalledMedia:
        m_hasMedia = true;
        setStatusText(tr("播放暂时停滞"));
        break;
    case QMediaPlayer::BufferingMedia:
        m_hasMedia = true;
        setStatusText(tr("正在缓冲…"));
        break;
    case QMediaPlayer::BufferedMedia:
        m_hasMedia = true;
        setStatusText(tr("缓冲完成"));
        break;
    case QMediaPlayer::EndOfMedia:
        m_hasMedia = true;
        setStatusText(tr("播放结束"));
        break;
    case QMediaPlayer::InvalidMedia:
        m_hasMedia = false;
        m_isSeeking = false;
        setStatusText(tr("无法加载所选视频"));
        break;
    }

    updatePlaybackControls();
}

void MainWindow::handleMediaError(QMediaPlayer::Error error, const QString &errorMessage)
{
    m_hasMedia = false;
    m_isSeeking = false;
    updatePlaybackControls();

    const QString message = errorMessage.isEmpty()
        ? tr("媒体播放发生错误，错误代码：%1").arg(static_cast<int>(error))
        : errorMessage;
    setStatusText(message);
    QMessageBox::warning(this, tr("播放错误"), message);
}

QString MainWindow::formatTime(qint64 milliseconds)
{
    const qint64 totalSeconds = qMax<qint64>(0, milliseconds) / 1000;
    const qint64 hours = totalSeconds / 3600;
    const qint64 minutes = (totalSeconds % 3600) / 60;
    const qint64 seconds = totalSeconds % 60;

    if (hours > 0) {
        return QStringLiteral("%1:%2:%3")
            .arg(hours, 2, 10, QLatin1Char('0'))
            .arg(minutes, 2, 10, QLatin1Char('0'))
            .arg(seconds, 2, 10, QLatin1Char('0'));
    }

    return QStringLiteral("%1:%2")
        .arg(minutes, 2, 10, QLatin1Char('0'))
        .arg(seconds, 2, 10, QLatin1Char('0'));
}

void MainWindow::setupUi()
{
    setWindowTitle(QStringLiteral("VideoMagic - 1C"));
    resize(1000, 700);

    auto *centralWidget = new QWidget(this);
    auto *mainLayout = new QVBoxLayout(centralWidget);

    setupVideoArea(centralWidget, mainLayout);
    setupControlArea(centralWidget, mainLayout);
    setupPathArea(centralWidget, mainLayout);

    setCentralWidget(centralWidget);
}

void MainWindow::setupVideoArea(QWidget *parentWidget, QVBoxLayout *mainLayout)
{
    m_videoWidget = new QVideoWidget(parentWidget);
    m_videoWidget->setObjectName(QStringLiteral("videoWidget"));
    m_videoWidget->setMinimumSize(640, 360);
    m_videoWidget->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);

    m_progressSlider = new QSlider(Qt::Horizontal, parentWidget);
    m_progressSlider->setObjectName(QStringLiteral("progressSlider"));
    m_progressSlider->setRange(0, kProgressMaximum);

    m_timeLabel = new QLabel(QStringLiteral("00:00 / 00:00"), parentWidget);
    m_timeLabel->setObjectName(QStringLiteral("timeLabel"));

    mainLayout->addWidget(m_videoWidget, 1);
    mainLayout->addWidget(m_progressSlider);
    mainLayout->addWidget(m_timeLabel, 0, Qt::AlignRight);
}

void MainWindow::setupControlArea(QWidget *parentWidget, QVBoxLayout *mainLayout)
{
    auto *controlLayout = new QHBoxLayout;

    m_openButton = new QPushButton(tr("选择视频"), parentWidget);
    m_playButton = new QPushButton(tr("播放"), parentWidget);
    m_pauseButton = new QPushButton(tr("暂停"), parentWidget);
    m_stopButton = new QPushButton(tr("停止"), parentWidget);
    m_muteButton = new QPushButton(tr("静音"), parentWidget);
    m_muteButton->setCheckable(true);

    auto *volumeLabel = new QLabel(tr("音量"), parentWidget);
    m_volumeSlider = new QSlider(Qt::Horizontal, parentWidget);
    m_volumeSlider->setObjectName(QStringLiteral("volumeSlider"));
    m_volumeSlider->setRange(0, 100);
    m_volumeSlider->setValue(kDefaultVolume);
    m_volumeSlider->setMaximumWidth(180);

    controlLayout->addWidget(m_openButton);
    controlLayout->addWidget(m_playButton);
    controlLayout->addWidget(m_pauseButton);
    controlLayout->addWidget(m_stopButton);
    controlLayout->addSpacing(16);
    controlLayout->addWidget(m_muteButton);
    controlLayout->addWidget(volumeLabel);
    controlLayout->addWidget(m_volumeSlider);
    controlLayout->addStretch();

    mainLayout->addLayout(controlLayout);
}

void MainWindow::setupPathArea(QWidget *parentWidget, QVBoxLayout *mainLayout)
{
    auto *pathLayout = new QHBoxLayout;

    auto *pathLabel = new QLabel(tr("视频路径"), parentWidget);
    m_pathEdit = new QLineEdit(parentWidget);
    m_pathEdit->setObjectName(QStringLiteral("pathEdit"));
    m_pathEdit->setReadOnly(true);
    m_pathEdit->setPlaceholderText(tr("尚未选择视频"));

    pathLayout->addWidget(pathLabel);
    pathLayout->addWidget(m_pathEdit, 1);

    m_statusLabel = new QLabel(tr("未加载视频"), parentWidget);
    m_statusLabel->setObjectName(QStringLiteral("statusLabel"));

    mainLayout->addLayout(pathLayout);
    mainLayout->addWidget(m_statusLabel);
}

void MainWindow::setupStartupVerification()
{
#ifndef NDEBUG
    if (!QCoreApplication::arguments().contains(QStringLiteral("--verify-startup"))) {
        return;
    }

    QTimer::singleShot(1000, this, [this]() {
        if (!isVisible() || winId() == 0) {
            QCoreApplication::exit(1);
            return;
        }

        close();
    });
#endif
}

void MainWindow::connectUi()
{
    connect(m_openButton, &QPushButton::clicked, this, &MainWindow::openVideo);
    connect(m_playButton, &QPushButton::clicked, this, &MainWindow::playVideo);
    connect(m_pauseButton, &QPushButton::clicked, this, &MainWindow::pauseVideo);
    connect(m_stopButton, &QPushButton::clicked, this, &MainWindow::stopVideo);
    connect(m_muteButton, &QPushButton::toggled,
            this, &MainWindow::handleMuteToggled);
    connect(m_volumeSlider, &QSlider::valueChanged,
            this, &MainWindow::handleVolumeChanged);
    connect(m_progressSlider, &QSlider::sliderPressed,
            this, &MainWindow::handleProgressPressed);
    connect(m_progressSlider, &QSlider::sliderMoved,
            this, &MainWindow::handleProgressMoved);
    connect(m_progressSlider, &QSlider::sliderReleased,
            this, &MainWindow::handleProgressReleased);
}

void MainWindow::connectPlayerController()
{
    connect(m_playerController, &VideoPlayerController::positionChanged,
            this, &MainWindow::handlePositionChanged);
    connect(m_playerController, &VideoPlayerController::durationChanged,
            this, &MainWindow::handleDurationChanged);
    connect(m_playerController, &VideoPlayerController::playbackStateChanged,
            this, &MainWindow::handlePlaybackStateChanged);
    connect(m_playerController, &VideoPlayerController::mediaStatusChanged,
            this, &MainWindow::handleMediaStatusChanged);
    connect(m_playerController, &VideoPlayerController::errorOccurred,
            this, &MainWindow::handleMediaError);
}

void MainWindow::resetPlaybackInfo()
{
    m_position = 0;
    m_duration = 0;
    m_isSeeking = false;
    m_progressSlider->setValue(0);
    updateTimeLabel(0);
}

void MainWindow::updatePlaybackControls()
{
    m_playButton->setEnabled(
        m_hasMedia && m_playbackState != QMediaPlayer::PlayingState);
    m_pauseButton->setEnabled(
        m_hasMedia && m_playbackState == QMediaPlayer::PlayingState);
    m_stopButton->setEnabled(
        m_hasMedia && m_playbackState != QMediaPlayer::StoppedState);
    m_progressSlider->setEnabled(m_hasMedia && m_duration > 0);
}

void MainWindow::updateTimeLabel(qint64 position)
{
    m_timeLabel->setText(
        tr("%1 / %2").arg(formatTime(position), formatTime(m_duration)));
}

void MainWindow::setStatusText(const QString &statusText)
{
    m_statusLabel->setText(statusText);
}

qint64 MainWindow::positionFromSlider(int sliderValue) const
{
    if (m_duration <= 0) {
        return 0;
    }

    const double progress = static_cast<double>(sliderValue) / kProgressMaximum;
    return static_cast<qint64>(progress * m_duration);
}

int MainWindow::sliderFromPosition(qint64 position) const
{
    if (m_duration <= 0) {
        return 0;
    }

    const double progress = static_cast<double>(position) / m_duration;
    return qBound(0, static_cast<int>(progress * kProgressMaximum), kProgressMaximum);
}
