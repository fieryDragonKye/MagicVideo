#include "ui/PixelPointDialog.h"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QEvent>
#include <QGraphicsPixmapItem>
#include <QGraphicsScene>
#include <QGraphicsView>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QKeyEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollBar>
#include <QShortcut>
#include <QStyle>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWheelEvent>
#include <QtMath>

#include "ui/NativeTitleBar.h"

namespace
{
QIcon fullScreenIcon(const QWidget *widget, bool fullScreen)
{
    QPixmap pixels = widget->style()->standardIcon(fullScreen
        ? QStyle::SP_TitleBarNormalButton : QStyle::SP_TitleBarMaxButton).pixmap(16, 16);
    QPainter painter(&pixels);
    painter.setCompositionMode(QPainter::CompositionMode_SourceIn);
    painter.fillRect(pixels.rect(), QColor(QStringLiteral("#94f7ff")));
    painter.end();
    return QIcon(pixels);
}

class PixelPointView final : public QGraphicsView
{
    Q_OBJECT

public:
    explicit PixelPointView(const QImage &image, QWidget *parent)
        : QGraphicsView(parent)
        , m_scene(this)
    {
        setObjectName(QStringLiteral("pixelPointView"));
        setScene(&m_scene);
        QPixmap pixmap = QPixmap::fromImage(image);
        pixmap.setDevicePixelRatio(1.0);
        m_scene.addPixmap(pixmap)->setTransformationMode(Qt::SmoothTransformation);
        setSceneRect(QRectF(QPointF(), QSizeF(image.size())));
        setBackgroundBrush(QColor(QStringLiteral("#040c1c")));
        setTransformationAnchor(QGraphicsView::NoAnchor);
        setResizeAnchor(QGraphicsView::AnchorViewCenter);
        viewport()->setCursor(Qt::CrossCursor);
        setToolTip(tr("滚轮缩放，按住鼠标中键拖动画面"));
        setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    }

    void fitImage()
    {
        m_fit = true;
        setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        if (!sceneRect().isEmpty()) fitInView(sceneRect(), Qt::KeepAspectRatio);
    }

    void showActualSize()
    {
        const QPointF center = mapToScene(viewport()->rect().center());
        setManualZoom(1.0);
        centerOn(center);
    }

    void setSolidMarkers(bool solid)
    {
        m_solidMarkers = solid;
        viewport()->update();
    }

    const QList<QPoint> &points() const { return m_points; }

    void undoPoint()
    {
        if (m_points.isEmpty()) return;
        m_points.removeLast();
        viewport()->update();
        emit pointsChanged();
    }

    void clearPoints()
    {
        if (m_points.isEmpty()) return;
        m_points.clear();
        viewport()->update();
        emit pointsChanged();
    }

signals:
    void pointsChanged();

protected:
    void resizeEvent(QResizeEvent *event) override
    {
        QGraphicsView::resizeEvent(event);
        if (m_fit && !sceneRect().isEmpty()) fitInView(sceneRect(), Qt::KeepAspectRatio);
    }

    bool event(QEvent *event) override
    {
        const bool handled = QGraphicsView::event(event);
        if (event->type() == QEvent::DevicePixelRatioChange && !m_fit) {
            const QPointF center = mapToScene(viewport()->rect().center());
            setManualZoom(m_zoom);
            centerOn(center);
        }
        return handled;
    }

    void wheelEvent(QWheelEvent *event) override
    {
        const int delta = event->angleDelta().y();
        if (!delta) {
            QGraphicsView::wheelEvent(event);
            return;
        }
        const QPointF cursor = event->position();
        const QPointF anchor = viewportTransform().inverted().map(cursor);
        const qreal current = transform().m11() * viewport()->devicePixelRatioF();
        const qreal zoom = qBound(qMin(0.125, current),
            current * qPow(1.25, delta / 120.0), qMax(8.0, current));
        if (!qFuzzyCompare(current, zoom)) {
            setManualZoom(zoom);
            const QPointF drift = viewportTransform().map(anchor) - cursor;
            horizontalScrollBar()->setValue(horizontalScrollBar()->value() + qRound(drift.x()));
            verticalScrollBar()->setValue(verticalScrollBar()->value() + qRound(drift.y()));
        }
        event->accept();
    }

    void mousePressEvent(QMouseEvent *event) override
    {
        if (event->button() == Qt::MiddleButton && !m_fit) {
            m_panning = true;
            m_panPosition = event->position().toPoint();
            viewport()->setCursor(Qt::ClosedHandCursor);
            event->accept();
            return;
        }
        if (m_panning) {
            event->accept();
            return;
        }
        if (event->button() != Qt::LeftButton || event->modifiers() != Qt::NoModifier) {
            QGraphicsView::mousePressEvent(event);
            return;
        }
        const QPointF point = viewportTransform().inverted().map(event->position());
        const QRectF image = sceneRect();
        if (point.x() >= image.left() && point.x() < image.right()
            && point.y() >= image.top() && point.y() < image.bottom()) {
            m_points.append(QPoint(qFloor(point.x()), qFloor(point.y())));
            viewport()->update();
            emit pointsChanged();
        }
        event->accept();
    }

    void mouseMoveEvent(QMouseEvent *event) override
    {
        if (m_panning && event->buttons().testFlag(Qt::MiddleButton)) {
            const QPoint position = event->position().toPoint();
            const QPoint delta = position - m_panPosition;
            m_panPosition = position;
            horizontalScrollBar()->setValue(horizontalScrollBar()->value() - delta.x());
            verticalScrollBar()->setValue(verticalScrollBar()->value() - delta.y());
            event->accept();
            return;
        }
        stopPanning();
        QGraphicsView::mouseMoveEvent(event);
    }

    void mouseReleaseEvent(QMouseEvent *event) override
    {
        if (m_panning && event->button() == Qt::MiddleButton) {
            stopPanning();
            event->accept();
            return;
        }
        QGraphicsView::mouseReleaseEvent(event);
    }

    void drawForeground(QPainter *painter, const QRectF &) override
    {
        const QTransform transform = viewportTransform();
        painter->save();
        painter->resetTransform();
        painter->setRenderHint(QPainter::Antialiasing);
        const QRectF visible(viewport()->rect());
        const QColor ink(QStringLiteral("#f4d28a"));
        constexpr qreal markerRadius = 2.5;
        for (qsizetype index = 0; index < m_points.size(); ++index) {
            const QPointF center = transform.map(QPointF(m_points.at(index)) + QPointF(0.5, 0.5));
            if (!visible.contains(center)) continue;
            painter->setBrush(m_solidMarkers ? QBrush(ink) : QBrush(Qt::NoBrush));
            painter->setPen(QPen(Qt::black, m_solidMarkers ? 1.0 : 2.0));
            painter->drawEllipse(center, markerRadius, markerRadius);
            if (!m_solidMarkers) {
                painter->setPen(QPen(ink, 1.0));
                painter->drawEllipse(center, markerRadius, markerRadius);
            }

            const QString label = QString::number(index + 1);
            const QFontMetrics metrics(painter->font());
            const qreal width = metrics.horizontalAdvance(label) + 8;
            const qreal height = metrics.height() + 4;
            const qreal rightSide = center.x() + 6;
            const qreal left = qBound(0.0, rightSide + width <= visible.width()
                ? rightSide : center.x() - 6 - width, qMax(0.0, visible.width() - width));
            const qreal top = qBound(0.0, center.y() - height / 2, qMax(0.0, visible.height() - height));
            const QRectF labelRect(left, top, width, height);
            painter->fillRect(labelRect, QColor(16, 17, 18, 232));
            painter->setPen(ink);
            painter->drawText(labelRect, Qt::AlignCenter, label);
        }
        painter->restore();
    }

private:
    void setManualZoom(qreal zoom)
    {
        m_fit = false;
        m_zoom = zoom;
        setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
        setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
        const qreal scale = zoom / viewport()->devicePixelRatioF();
        setTransform(QTransform::fromScale(scale, scale));
    }

    void stopPanning()
    {
        if (!m_panning) return;
        m_panning = false;
        viewport()->setCursor(Qt::CrossCursor);
    }

    QGraphicsScene m_scene;
    QList<QPoint> m_points;
    QPoint m_panPosition;
    qreal m_zoom = 1.0;
    bool m_fit = true;
    bool m_solidMarkers = false;
    bool m_panning = false;
};
}

PixelPointDialog::PixelPointDialog(const QImage &image, qint64 frameNumber, QWidget *parent)
    : QDialog(parent)
{
    setObjectName(QStringLiteral("pixelPointDialog"));
    setWindowTitle(tr("像素标点"));
    setMinimumSize(480, 360);
    resize(900, 640);
    setStyleSheet(QStringLiteral(R"(
        QDialog#pixelPointDialog {
            background: qlineargradient(x1:0,y1:0,x2:1,y2:0.72,stop:0 #164566,
                stop:0.36 #0b1d38,stop:0.75 #101934,stop:1 #2a2356);
        }
        QLabel, QCheckBox { color: #e2f4ff; background: transparent; }
        QLabel#pixelFrameInfo { color: #a2f5ff; font-weight: 600; }
        QGraphicsView#pixelPointView { border: 1px solid #486683; border-top-color: #76b7cd; }
        QPushButton, QToolButton {
            color: #e8f8ff; background: rgba(110,185,255,28); padding: 5px 9px;
            border: 1px solid #486989; border-radius: 8px;
        }
        QPushButton:hover, QToolButton:hover { background: #215580; border-color: #8ef4ff; }
        QPushButton:pressed, QToolButton:pressed { background: #112746; }
        QPushButton#pixelPointCopy:enabled {
            color: #071e3c; font-weight: 600; border-color: #a2f6ff;
            background: qlineargradient(x1:0,y1:0,x2:1,y2:0,stop:0 #83f6ff,stop:1 #82b5ff);
        }
        QPushButton#pixelPointCopy:pressed { background: #4bc3ed; }
        QPushButton:disabled { color: #99aac5; background: #17243e; border-color: #354665; }
        QPushButton:focus, QToolButton:focus, QPlainTextEdit:focus { border-color: #adf6ff; }
        QPlainTextEdit {
            background: rgba(3,14,37,192); color: #d9f7ff; border: 1px solid #435b83;
            border-radius: 9px; padding: 4px 7px; font: 14px "Consolas";
            selection-background-color: #23588d; selection-color: white;
        }
    )"));

    auto *layout = new QVBoxLayout(this);
    auto *toolbar = new QHBoxLayout;
    auto *frameInfo = new QLabel(tr("第 %1 帧 · %2 × %3 px")
        .arg(frameNumber).arg(image.width()).arg(image.height()), this);
    frameInfo->setObjectName(QStringLiteral("pixelFrameInfo"));
    toolbar->addWidget(frameInfo);
    toolbar->addStretch();
    auto *fit = new QToolButton(this);
    fit->setObjectName(QStringLiteral("pixelPointFit"));
    fit->setText(tr("适应窗口"));
    toolbar->addWidget(fit);
    auto *actualSize = new QToolButton(this);
    actualSize->setObjectName(QStringLiteral("pixelPointActualSize"));
    actualSize->setText(QStringLiteral("1:1"));
    actualSize->setToolTip(tr("原始像素大小"));
    actualSize->setAccessibleName(tr("原始像素大小"));
    toolbar->addWidget(actualSize);
    auto *solid = new QCheckBox(tr("实心点"), this);
    solid->setObjectName(QStringLiteral("pixelPointSolid"));
    toolbar->addWidget(solid);
    m_fullScreenButton = new QToolButton(this);
    m_fullScreenButton->setObjectName(QStringLiteral("pixelPointFullScreen"));
    m_fullScreenButton->setIcon(fullScreenIcon(this, false));
    m_fullScreenButton->setToolTip(tr("全屏（F11）"));
    m_fullScreenButton->setAccessibleName(tr("全屏"));
    connect(m_fullScreenButton, &QToolButton::clicked, this, &PixelPointDialog::toggleFullScreen);
    toolbar->addWidget(m_fullScreenButton);
    layout->addLayout(toolbar);

    auto *fullScreenShortcut = new QShortcut(QKeySequence(Qt::Key_F11), this);
    fullScreenShortcut->setAutoRepeat(false);
    connect(fullScreenShortcut, &QShortcut::activated, this, &PixelPointDialog::toggleFullScreen);

    auto *view = new PixelPointView(image, this);
    layout->addWidget(view, 1);
    connect(fit, &QToolButton::clicked, view, &PixelPointView::fitImage);
    connect(actualSize, &QToolButton::clicked, view, &PixelPointView::showActualSize);
    connect(solid, &QCheckBox::toggled, view, &PixelPointView::setSolidMarkers);

    auto *output = new QPlainTextEdit(QStringLiteral("[]"), this);
    output->setObjectName(QStringLiteral("pixelPointOutput"));
    output->setAccessibleName(tr("像素坐标"));
    output->setReadOnly(true);
    output->setMaximumHeight(68);
    layout->addWidget(output);

    auto *actions = new QHBoxLayout;
    auto *undo = new QPushButton(tr("撤销"), this);
    undo->setObjectName(QStringLiteral("pixelPointUndo"));
    auto *clear = new QPushButton(tr("清空"), this);
    clear->setObjectName(QStringLiteral("pixelPointClear"));
    auto *copy = new QPushButton(tr("复制坐标"), this);
    copy->setObjectName(QStringLiteral("pixelPointCopy"));
    undo->setEnabled(false);
    clear->setEnabled(false);
    copy->setEnabled(false);
    actions->addWidget(undo);
    actions->addWidget(clear);
    actions->addStretch();
    auto *status = new QLabel(this);
    actions->addWidget(status);
    actions->addWidget(copy);
    layout->addLayout(actions);

    connect(undo, &QPushButton::clicked, view, &PixelPointView::undoPoint);
    connect(clear, &QPushButton::clicked, view, &PixelPointView::clearPoints);
    connect(view, &PixelPointView::pointsChanged, this, [view, output, undo, clear, copy, status] {
        QJsonArray coordinates;
        for (const QPoint &point : view->points()) {
            coordinates.append(QStringLiteral("%1,%2").arg(point.x()).arg(point.y()));
        }
        output->setPlainText(QString::fromUtf8(QJsonDocument(coordinates).toJson(QJsonDocument::Compact)));
        undo->setEnabled(!coordinates.isEmpty());
        clear->setEnabled(!coordinates.isEmpty());
        copy->setEnabled(!coordinates.isEmpty());
        status->clear();
    });
    connect(copy, &QPushButton::clicked, this, [output, status] {
        QApplication::clipboard()->setText(output->toPlainText());
        status->setText(tr("已复制"));
    });
}

bool PixelPointDialog::event(QEvent *event)
{
#if defined(Q_OS_WIN) && defined(VIDEOMAGIC_DARK_TITLE_BAR)
    if (NativeTitleBar::needsUpdate(event->type()) || event->type() == QEvent::WindowStateChange) {
        const bool handled = QDialog::event(event);
        QTimer::singleShot(0, this, [this] {
            if (isVisible() && !isFullScreen()) NativeTitleBar::applyColors(internalWinId());
        });
        return handled;
    }
#endif
    return QDialog::event(event);
}

void PixelPointDialog::keyPressEvent(QKeyEvent *event)
{
    if (event->key() == Qt::Key_Escape && event->modifiers() == Qt::NoModifier
        && (isFullScreen() || event->isAutoRepeat())) {
        if (!event->isAutoRepeat()) toggleFullScreen();
        event->accept();
        return;
    }
    QDialog::keyPressEvent(event);
}

void PixelPointDialog::changeEvent(QEvent *event)
{
    QDialog::changeEvent(event);
    if (event->type() == QEvent::WindowStateChange && m_fullScreenButton) {
        const bool fullScreen = isFullScreen();
        m_fullScreenButton->setIcon(fullScreenIcon(this, fullScreen));
        m_fullScreenButton->setToolTip(fullScreen ? tr("退出全屏（F11 或 Esc）") : tr("全屏（F11）"));
        m_fullScreenButton->setAccessibleName(fullScreen ? tr("退出全屏") : tr("全屏"));
    }
}

void PixelPointDialog::toggleFullScreen()
{
    if (!isFullScreen()) {
        m_windowedState = windowState();
        m_windowedGeometry = saveGeometry();
        showFullScreen();
    } else if (m_windowedState.testFlag(Qt::WindowMaximized)) {
        showMaximized();
    } else {
        showNormal();
        if (!m_windowedGeometry.isEmpty()) restoreGeometry(m_windowedGeometry);
    }
}

#include "PixelPointDialog.moc"