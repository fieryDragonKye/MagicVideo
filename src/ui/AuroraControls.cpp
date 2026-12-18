#include "ui/AuroraControls.h"

#include <QFileInfo>
#include <QKeyEvent>
#include <QPainter>
#include <QPainterPath>
#include <QResizeEvent>
#include <QStyle>
#include <QStyleOptionSlider>

namespace {
void drawGlow(QPainter &painter, const QPointF &center, qreal radius, QColor color)
{
    QRadialGradient glow(center, radius);
    glow.setColorAt(0, color);
    color.setAlpha(0);
    glow.setColorAt(1, color);
    painter.setPen(Qt::NoPen);
    painter.setBrush(glow);
    painter.drawEllipse(center, radius, radius);
}
}

void AuroraPathEdit::paintEvent(QPaintEvent *event)
{
    // Preserve the full path for selection and copying, even in a narrow window.
    if (hasFocus() || text().isEmpty() || hasSelectedText()) {
        QLineEdit::paintEvent(event);
        return;
    }
    QStyleOptionFrame opt;
    initStyleOption(&opt);
    QPainter p(this);
    style()->drawPrimitive(QStyle::PE_PanelLineEdit, &opt, &p, this);
    const QRect area = style()->subElementRect(QStyle::SE_LineEditContents, &opt, this).adjusted(2, 0, -2, 0);
    p.setPen(palette().color(QPalette::Text));
    p.drawText(area, Qt::AlignLeft | Qt::AlignVCenter,
               fontMetrics().elidedText(QFileInfo(text()).fileName(), Qt::ElideMiddle, area.width()));
}

void AuroraPanel::resizeEvent(QResizeEvent *event)
{
    QFrame::resizeEvent(event);
    // Clip the native child itself so the video shows through the corners.
    QPainterPath outline;
    outline.addRoundedRect(QRectF(rect()), 14, 14);
    setMask(QRegion(outline.toFillPolygon().toPolygon()));
}

void AuroraPanel::paintEvent(QPaintEvent *event)
{
    QFrame::paintEvent(event);
    QPainter p(this);
    const int length = qMin(210, width() / 2);
    QLinearGradient reflection(16, 0, 16 + length, 0);
    reflection.setColorAt(0, Qt::transparent);
    reflection.setColorAt(0.35, QColor(204, 253, 255, 185));
    reflection.setColorAt(1, Qt::transparent);
    p.fillRect(16, 1, length, 1, reflection);
}

AuroraSection::AuroraSection(const QIcon &icon, const QString &title, QWidget *body, bool expanded)
    : QPushButton(icon, title, body->parentWidget())
{
    setProperty("auroraSection", true);
    setCheckable(true);
    setCursor(Qt::PointingHandCursor);
    setIconSize(QSize(20, 20));
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    connect(this, &QPushButton::toggled, body, &QWidget::setVisible);
    setChecked(expanded);
    body->setVisible(expanded);
    m_rotation.setDuration(165);
    m_rotation.setEasingCurve(QEasingCurve::OutCubic);
    connect(&m_rotation, &QVariantAnimation::valueChanged, this, [this] { update(); });
    connect(this, &QPushButton::toggled, this, [this](bool open) {
        const qreal start = m_rotation.state() == QAbstractAnimation::Running
            ? m_rotation.currentValue().toReal() : (open ? 0.0 : 90.0);
        m_rotation.stop();
        if (!isVisible() || !style()->styleHint(QStyle::SH_Widget_Animate, nullptr, this)) return;
        m_rotation.setStartValue(start);
        m_rotation.setEndValue(open ? 90.0 : 0.0);
        m_rotation.start();
    });
}

void AuroraSection::setBusy(bool busy)
{
    if (busy) setChecked(true);
    setDisabled(busy);
}

void AuroraSection::keyPressEvent(QKeyEvent *event)
{
    if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
        if (!event->isAutoRepeat()) click();
        return;
    }
    QPushButton::keyPressEvent(event);
}

void AuroraSection::paintEvent(QPaintEvent *event)
{
    QPushButton::paintEvent(event);
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.translate(width() - 22, height() / 2);
    painter.setPen(QPen(QColor(163, 223, 251), 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    painter.rotate(m_rotation.state() == QAbstractAnimation::Running
        ? m_rotation.currentValue().toReal() : (isChecked() ? 90.0 : 0.0));
    painter.drawPolyline(QPolygonF{{-2, -5}, {3, 0}, {-2, 5}});
}

CrystalButton::CrystalButton(Action action, const QString &label, QWidget *parent)
    : QPushButton(label, parent), m_action(action)
{
    setAccessibleName(label);
    setCursor(Qt::PointingHandCursor);
    const int extent = action == Action::Play || action == Action::Pause ? 62 : 38;
    setFixedSize(extent, extent);
    m_light.setEasingCurve(QEasingCurve::OutCubic);
    connect(&m_light, &QVariantAnimation::valueChanged, this, [this](const QVariant &value) {
        m_intensity = value.toReal();
        update();
    });
}

void CrystalButton::animateLight(qreal target)
{
    m_light.stop();
    if (!style()->styleHint(QStyle::SH_Widget_Animate, nullptr, this)) {
        m_intensity = target;
        update();
        return;
    }
    m_light.setStartValue(m_intensity);
    m_light.setEndValue(target);
    m_light.setDuration(165);
    m_light.start();
}

void CrystalButton::enterEvent(QEnterEvent *event)
{
    QPushButton::enterEvent(event);
    animateLight(1);
}

void CrystalButton::leaveEvent(QEvent *event)
{
    QPushButton::leaveEvent(event);
    animateLight(0);
}

void CrystalButton::hideEvent(QHideEvent *event)
{
    m_light.stop();
    m_intensity = 0;
    QPushButton::hideEvent(event);
}

void CrystalButton::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.translate(width() / 2.0, height() / 2.0);
    const bool primary = m_action == Action::Play || m_action == Action::Pause;
    const qreal light = isEnabled() ? m_intensity : 0;
    if (hasFocus()) {
        p.setPen(QPen(QColor(214, 252, 255), 1.5));
        p.drawEllipse(QPointF(), width() / 2 - 2, height() / 2 - 2);
    }
    if (isDown()) p.scale(0.92, 0.92);
    if (!isEnabled()) p.setOpacity(0.47);
    if (!primary) {
        if (light > 0) drawGlow(p, {}, 19, QColor(64, 219, 255, qRound(145 * light)));
        if (m_action == Action::Previous) p.scale(-1, 1);
        p.setPen(QPen(QColor(229 - qRound(94 * light), 244, 255), 1.8,
                      Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(Qt::NoBrush);
        p.drawPolygon(QPolygonF{{-7, -7}, {4, 0}, {-7, 7}});
        p.drawLine(8, -7, 8, 7);
        return;
    }

    drawGlow(p, {}, 31, QColor(33, 200, 255, 220));
    p.setPen(QPen(QColor(139, 242, 255, 147 + qRound(108 * light)), 1));
    p.setBrush(Qt::NoBrush);
    p.drawEllipse(QPointF(), 26, 26);
    QRadialGradient lens(-6, -14, 39);
    lens.setColorAt(0, QColor(203, 255, 255));
    lens.setColorAt(0.39, QColor(31 + qRound(60 * light), 209 + qRound(31 * light), 255));
    lens.setColorAt(0.8, QColor(24, 103, 224));
    lens.setColorAt(1, QColor(103, 84, 220));
    p.setPen(QPen(QColor(188, 252, 255), 1.4));
    p.setBrush(lens);
    p.drawEllipse(QPointF(), 23, 23);
    p.setPen(QPen(Qt::white, 1.8, Qt::SolidLine, Qt::RoundCap));
    p.drawArc(QRectF(-20, -20, 40, 40), 73 * 16, 54 * 16);
    p.setPen(QPen(QColor(202, 255, 255), 0.85, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(QColor(5, 30, 73));
    if (m_action == Action::Pause) {
        for (int x : {-8, 3}) p.drawRoundedRect(QRectF(x, -9, 5, 18), 2, 2);
    } else {
        p.drawPolygon(QPolygonF{{-6, -10}, {11, 0}, {-6, 10}});
    }
}

AuroraTimeline::AuroraTimeline(QWidget *parent) : QSlider(Qt::Horizontal, parent)
{
    setFixedHeight(26);
    setAccessibleName(tr("播放进度"));
}

void AuroraTimeline::paintEvent(QPaintEvent *)
{
    QStyleOptionSlider opt;
    initStyleOption(&opt);
    // Use the same style geometry as QSlider's native press and drag handling.
    const QRect handle = style()->subControlRect(QStyle::CC_Slider, &opt, QStyle::SC_SliderHandle, this);
    const QRect groove = style()->subControlRect(QStyle::CC_Slider, &opt, QStyle::SC_SliderGroove, this);
    if (handle.isEmpty() || groove.isEmpty()) return;
    const QPointF center = QRectF(handle).center();
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QRectF track(groove.left(), center.y() - 2, groove.width(), 4);
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(62, 87, 123));
    p.drawRoundedRect(track, 2, 2);
    const bool active = isEnabled() || m_stepping;
    if (active) {
        const qreal start = opt.upsideDown ? track.right() : track.left();
        QLinearGradient beam(start, 0, center.x(), 0);
        beam.setColorAt(0, QColor(73, 130, 255));
        beam.setColorAt(1, QColor(92, 255, 255));
        p.setBrush(beam);
        p.drawRoundedRect(QRectF(start, track.top(), center.x() - start, 4).normalized(), 2, 2);
        drawGlow(p, center, 13, QColor(29, 242, 255, 220));
    }
    p.setPen(QPen(active ? QColor(219, 255, 255) : QColor(113, 139, 166), 1.2));
    p.setBrush(active ? QColor(30, 190, 235) : QColor(71, 94, 126));
    const qreal radius = isSliderDown() || hasFocus() ? 8 : 6.5;
    p.drawEllipse(center, radius, radius);
    if (active) {
        p.setBrush(Qt::white);
        p.drawEllipse(center, 3, 3);
    }
}
