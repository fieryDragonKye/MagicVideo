#include "ui/MainWindow.h"

#include "player/VideoPlayerController.h"

#include <QComboBox>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QScrollArea>
#include <QSizePolicy>
#include <QSlider>
#include <QSpinBox>
#include <QSplitter>
#include <QStringList>
#include <QTimer>
#include <QVBoxLayout>
#include <QVideoWidget>
#include <QWidget>
#include <QDebug>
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
    m_isStyleLoaded = loadStyleSheet();
    setupIcons();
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
    m_muteButton->setIcon(loadIcon(
        muted ? QStringLiteral(":/icons/mute.svg")
              : QStringLiteral(":/icons/volume.svg")));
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
    setWindowTitle(tr("视频播放与转码工具 - VideoMagic"));
    setMinimumSize(920, 600);
    resize(1320, 820);

    auto *centralWidget = new QWidget(this);
    centralWidget->setObjectName(QStringLiteral("centralWidget"));
    auto *rootLayout = new QVBoxLayout(centralWidget);
    rootLayout->setContentsMargins(12, 12, 12, 12);
    rootLayout->setSpacing(12);

    auto *contentSplitter = new QSplitter(Qt::Horizontal, centralWidget);
    contentSplitter->setObjectName(QStringLiteral("contentSplitter"));
    contentSplitter->setChildrenCollapsible(false);
    contentSplitter->addWidget(createVideoPanel(contentSplitter));
    contentSplitter->addWidget(createSidePanel(contentSplitter));
    contentSplitter->setStretchFactor(0, 3);
    contentSplitter->setStretchFactor(1, 1);
    contentSplitter->setSizes({880, 360});

    rootLayout->addWidget(createHeader(centralWidget));
    rootLayout->addWidget(contentSplitter, 1);

    setCentralWidget(centralWidget);
}

QFrame *MainWindow::createHeader(QWidget *parentWidget)
{
    auto *headerFrame = new QFrame(parentWidget);
    headerFrame->setObjectName(QStringLiteral("headerFrame"));
    auto *headerLayout = new QHBoxLayout(headerFrame);
    auto *titleLayout = new QVBoxLayout;
    headerLayout->setContentsMargins(16, 10, 16, 10);

    auto *titleLabel = new QLabel(tr("视频播放与转码工具"), headerFrame);
    titleLabel->setObjectName(QStringLiteral("titleLabel"));
    auto *subtitleLabel = new QLabel(
        tr("本地视频基础播放 · 黑金界面阶段"), headerFrame);
    subtitleLabel->setObjectName(QStringLiteral("subtitleLabel"));
    auto *stageLabel = new QLabel(tr("阶段 1D"), headerFrame);
    stageLabel->setObjectName(QStringLiteral("headerBadge"));

    titleLayout->addWidget(titleLabel);
    titleLayout->addWidget(subtitleLabel);
    headerLayout->addLayout(titleLayout);
    headerLayout->addStretch();
    headerLayout->addWidget(stageLabel, 0, Qt::AlignVCenter);

    return headerFrame;
}

QFrame *MainWindow::createVideoPanel(QWidget *parentWidget)
{
    auto *videoPanel = new QFrame(parentWidget);
    videoPanel->setProperty("panel", true);
    videoPanel->setMinimumWidth(540);
    auto *panelLayout = new QVBoxLayout(videoPanel);
    panelLayout->setContentsMargins(14, 14, 14, 14);
    panelLayout->setSpacing(10);

    auto *titleLabel = new QLabel(tr("播放预览"), videoPanel);
    titleLabel->setProperty("role", QStringLiteral("sectionTitle"));
    panelLayout->addWidget(titleLabel);

    setupVideoArea(videoPanel, panelLayout);
    setupControlArea(videoPanel, panelLayout);
    setupPathArea(videoPanel, panelLayout);

    return videoPanel;
}

QScrollArea *MainWindow::createSidePanel(QWidget *parentWidget)
{
    auto *scrollArea = new QScrollArea(parentWidget);
    scrollArea->setObjectName(QStringLiteral("sideScrollArea"));
    scrollArea->setWidgetResizable(true);
    scrollArea->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scrollArea->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    scrollArea->setMinimumWidth(300);

    auto *sideContent = new QWidget(scrollArea);
    sideContent->setObjectName(QStringLiteral("sidePanelContent"));
    auto *sideLayout = new QVBoxLayout(sideContent);
    sideLayout->setContentsMargins(4, 0, 4, 0);
    sideLayout->setSpacing(10);
    sideLayout->addWidget(createInfoCard(sideContent));
    sideLayout->addWidget(createTranscodeCard(sideContent));
    sideLayout->addWidget(createExportCard(sideContent));
    sideLayout->addStretch();

    scrollArea->setWidget(sideContent);
    return scrollArea;
}

QFrame *MainWindow::createInfoCard(QWidget *parentWidget)
{
    auto *card = new QFrame(parentWidget);
    card->setProperty("card", true);
    auto *cardLayout = new QVBoxLayout(card);
    auto *infoLayout = new QGridLayout;
    cardLayout->setContentsMargins(12, 12, 12, 12);
    cardLayout->setSpacing(10);
    cardLayout->addWidget(
        createCardHeader(tr("视频信息"), QStringLiteral(":/icons/info.svg"), card));

    const QStringList fieldNames{
        tr("分辨率"), tr("时长"), tr("视频格式"), tr("FPS")
    };
    for (int row = 0; row < fieldNames.size(); ++row) {
        auto *nameLabel = new QLabel(fieldNames.at(row), card);
        nameLabel->setProperty("role", QStringLiteral("muted"));
        auto *valueLabel = new QLabel(QStringLiteral("—"), card);
        valueLabel->setProperty("role", QStringLiteral("value"));
        infoLayout->addWidget(nameLabel, row, 0);
        infoLayout->addWidget(valueLabel, row, 1);
    }

    auto *noticeLabel = new QLabel(tr("详细媒体信息将在后续阶段提供。"), card);
    noticeLabel->setProperty("role", QStringLiteral("muted"));
    noticeLabel->setWordWrap(true);
    cardLayout->addLayout(infoLayout);
    cardLayout->addWidget(noticeLabel);
    return card;
}

QFrame *MainWindow::createTranscodeCard(QWidget *parentWidget)
{
    auto *card = new QFrame(parentWidget);
    card->setProperty("card", true);
    auto *cardLayout = new QVBoxLayout(card);
    auto *formLayout = new QFormLayout;
    cardLayout->setContentsMargins(12, 12, 12, 12);
    cardLayout->setSpacing(10);
    cardLayout->addWidget(
        createCardHeader(tr("转码设置"), QStringLiteral(":/icons/convert.svg"), card));

    auto *formatCombo = new QComboBox(card);
    formatCombo->addItem(QStringLiteral("MP4 (H.264)"));
    formatCombo->setEnabled(false);
    auto *fpsCombo = new QComboBox(card);
    fpsCombo->addItems({tr("原始 FPS"), QStringLiteral("30"), QStringLiteral("60")});
    fpsCombo->setEnabled(false);
    auto *resolutionCombo = new QComboBox(card);
    resolutionCombo->addItems({tr("原始分辨率"), QStringLiteral("1920×1080"), QStringLiteral("3840×2160")});
    resolutionCombo->setEnabled(false);
    formLayout->addRow(tr("输出格式"), formatCombo);
    formLayout->addRow(tr("输出 FPS"), fpsCombo);
    formLayout->addRow(tr("输出分辨率"), resolutionCombo);

    auto *startButton = new QPushButton(tr("开始转码（后续阶段）"), card);
    startButton->setProperty("primary", true);
    startButton->setEnabled(false);
    cardLayout->addLayout(formLayout);
    cardLayout->addWidget(startButton);
    return card;
}

QFrame *MainWindow::createExportCard(QWidget *parentWidget)
{
    auto *card = new QFrame(parentWidget);
    card->setProperty("card", true);
    auto *cardLayout = new QVBoxLayout(card);
    auto *formLayout = new QFormLayout;
    cardLayout->setContentsMargins(12, 12, 12, 12);
    cardLayout->setSpacing(10);
    cardLayout->addWidget(
        createCardHeader(tr("帧导出"), QStringLiteral(":/icons/export.svg"), card));

    auto *singleFrameSpinBox = new QSpinBox(card);
    singleFrameSpinBox->setRange(1, 1);
    singleFrameSpinBox->setEnabled(false);
    auto *startFrameSpinBox = new QSpinBox(card);
    startFrameSpinBox->setRange(1, 1);
    startFrameSpinBox->setEnabled(false);
    auto *endFrameSpinBox = new QSpinBox(card);
    endFrameSpinBox->setRange(1, 1);
    endFrameSpinBox->setEnabled(false);
    formLayout->addRow(tr("单帧帧号"), singleFrameSpinBox);
    formLayout->addRow(tr("起始帧"), startFrameSpinBox);
    formLayout->addRow(tr("结束帧"), endFrameSpinBox);

    auto *exportButton = new QPushButton(tr("导出帧（后续阶段）"), card);
    exportButton->setEnabled(false);
    cardLayout->addLayout(formLayout);
    cardLayout->addWidget(exportButton);
    return card;
}

QWidget *MainWindow::createCardHeader(const QString &title,
                                      const QString &iconPath,
                                      QWidget *parentWidget)
{
    auto *headerWidget = new QWidget(parentWidget);
    auto *headerLayout = new QHBoxLayout(headerWidget);
    headerLayout->setContentsMargins(0, 0, 0, 0);
    headerLayout->setSpacing(8);

    auto *iconLabel = new QLabel(headerWidget);
    iconLabel->setPixmap(loadIcon(iconPath).pixmap(20, 20));
    auto *titleLabel = new QLabel(title, headerWidget);
    titleLabel->setProperty("role", QStringLiteral("sectionTitle"));
    auto *futureLabel = new QLabel(tr("后续阶段"), headerWidget);
    futureLabel->setProperty("role", QStringLiteral("futureBadge"));

    headerLayout->addWidget(iconLabel);
    headerLayout->addWidget(titleLabel);
    headerLayout->addStretch();
    headerLayout->addWidget(futureLabel);
    return headerWidget;
}

void MainWindow::setupVideoArea(QWidget *parentWidget, QVBoxLayout *mainLayout)
{
    auto *videoFrame = new QFrame(parentWidget);
    videoFrame->setObjectName(QStringLiteral("videoFrame"));
    auto *videoLayout = new QVBoxLayout(videoFrame);
    videoLayout->setContentsMargins(1, 1, 1, 1);

    m_videoWidget = new QVideoWidget(videoFrame);
    m_videoWidget->setObjectName(QStringLiteral("videoWidget"));
    m_videoWidget->setMinimumSize(480, 270);
    m_videoWidget->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    videoLayout->addWidget(m_videoWidget);

    m_progressSlider = new QSlider(Qt::Horizontal, parentWidget);
    m_progressSlider->setObjectName(QStringLiteral("progressSlider"));
    m_progressSlider->setRange(0, kProgressMaximum);

    m_timeLabel = new QLabel(QStringLiteral("00:00 / 00:00"), parentWidget);
    m_timeLabel->setObjectName(QStringLiteral("timeLabel"));

    mainLayout->addWidget(videoFrame, 1);
    mainLayout->addWidget(m_timeLabel, 0, Qt::AlignRight);
    mainLayout->addWidget(m_progressSlider);
}

void MainWindow::setupControlArea(QWidget *parentWidget, QVBoxLayout *mainLayout)
{
    auto *controlLayout = new QHBoxLayout;

    m_playButton = new QPushButton(tr("播放"), parentWidget);
    m_playButton->setObjectName(QStringLiteral("playButton"));
    m_playButton->setProperty("primary", true);
    m_pauseButton = new QPushButton(tr("暂停"), parentWidget);
    m_pauseButton->setObjectName(QStringLiteral("pauseButton"));
    m_stopButton = new QPushButton(tr("停止"), parentWidget);
    m_stopButton->setObjectName(QStringLiteral("stopButton"));
    m_muteButton = new QPushButton(tr("静音"), parentWidget);
    m_muteButton->setObjectName(QStringLiteral("muteButton"));
    m_muteButton->setCheckable(true);

    auto *volumeLabel = new QLabel(tr("音量"), parentWidget);
    m_volumeSlider = new QSlider(Qt::Horizontal, parentWidget);
    m_volumeSlider->setObjectName(QStringLiteral("volumeSlider"));
    m_volumeSlider->setRange(0, 100);
    m_volumeSlider->setValue(kDefaultVolume);
    m_volumeSlider->setMaximumWidth(180);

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
    m_openButton = new QPushButton(tr("浏览…"), parentWidget);
    m_openButton->setObjectName(QStringLiteral("openButton"));
    m_openButton->setProperty("primary", true);

    pathLayout->addWidget(pathLabel);
    pathLayout->addWidget(m_pathEdit, 1);
    pathLayout->addWidget(m_openButton);

    m_statusLabel = new QLabel(tr("未加载视频"), parentWidget);
    m_statusLabel->setObjectName(QStringLiteral("statusLabel"));

    mainLayout->addLayout(pathLayout);
    mainLayout->addWidget(m_statusLabel);
}

void MainWindow::setupIcons()
{
    const QSize iconSize(18, 18);
    m_openButton->setIcon(loadIcon(QStringLiteral(":/icons/browse.svg")));
    m_playButton->setIcon(loadIcon(QStringLiteral(":/icons/play.svg")));
    m_pauseButton->setIcon(loadIcon(QStringLiteral(":/icons/pause.svg")));
    m_stopButton->setIcon(loadIcon(QStringLiteral(":/icons/stop.svg")));
    m_muteButton->setIcon(loadIcon(QStringLiteral(":/icons/volume.svg")));
    m_openButton->setIconSize(iconSize);
    m_playButton->setIconSize(iconSize);
    m_pauseButton->setIconSize(iconSize);
    m_stopButton->setIconSize(iconSize);
    m_muteButton->setIconSize(iconSize);
}

bool MainWindow::loadStyleSheet()
{
    QFile styleFile(QStringLiteral(":/styles/black_gold.qss"));
    if (!styleFile.open(QIODevice::ReadOnly | QIODevice::Text)) {
        qWarning().noquote()
            << tr("无法加载黑金样式：%1").arg(styleFile.errorString());
        return false;
    }

    const QByteArray styleData = styleFile.readAll();
    if (styleData.isEmpty()) {
        qWarning().noquote() << tr("黑金样式资源内容为空。");
        return false;
    }

    setStyleSheet(QString::fromUtf8(styleData));
    return true;
}

QIcon MainWindow::loadIcon(const QString &resourcePath) const
{
    const QIcon icon(resourcePath);
    if (icon.isNull()) {
        qWarning().noquote() << tr("无法加载 SVG 图标：%1").arg(resourcePath);
    }

    return icon;
}

bool MainWindow::verifyResources() const
{
    if (!m_isStyleLoaded) {
        return false;
    }

    const QStringList iconPaths{
        QStringLiteral(":/icons/browse.svg"),
        QStringLiteral(":/icons/play.svg"),
        QStringLiteral(":/icons/pause.svg"),
        QStringLiteral(":/icons/stop.svg"),
        QStringLiteral(":/icons/volume.svg"),
        QStringLiteral(":/icons/mute.svg"),
        QStringLiteral(":/icons/info.svg"),
        QStringLiteral(":/icons/convert.svg"),
        QStringLiteral(":/icons/export.svg")
    };

    for (const QString &iconPath : iconPaths) {
        if (!QFile::exists(iconPath) || loadIcon(iconPath).pixmap(20, 20).isNull()) {
            qWarning().noquote() << tr("图标资源验证失败：%1").arg(iconPath);
            return false;
        }
    }

    return true;
}

void MainWindow::setupStartupVerification()
{
#ifndef NDEBUG
    if (!QCoreApplication::arguments().contains(QStringLiteral("--verify-startup"))) {
        return;
    }

    QTimer::singleShot(1000, this, [this]() {
        if (!isVisible() || winId() == 0 || !verifyResources()) {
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
