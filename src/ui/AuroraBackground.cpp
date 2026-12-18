#include "ui/AuroraBackground.h"

#include <QPainter>
#include <QPainterPath>

AuroraBackground::AuroraBackground(QWidget *parent) : QWidget(parent)
{
    setAttribute(Qt::WA_OpaquePaintEvent);
}

void AuroraBackground::paintEvent(QPaintEvent *)
{
    // Cache only the decoration, never the native player surface or its frames.
    const qreal scale = devicePixelRatioF();
    const QSize pixels = size() * scale;
    if (m_backdrop.size() != pixels || m_backdrop.devicePixelRatio() != scale) {
        m_backdrop = QPixmap(pixels);
        m_backdrop.setDevicePixelRatio(scale);
        m_backdrop.fill(QColor(5, 12, 32));
        QPainter sky(&m_backdrop);
        sky.setRenderHint(QPainter::Antialiasing);
        sky.scale(width() / 1600.0, height() / 1000.0);
        const QRectF bounds(0, 0, 1600, 1000);
        const auto glow = [&](QPointF center, qreal radius, QColor color) {
            QRadialGradient light(center, radius);
            light.setColorAt(0, color);
            color.setAlpha(0);
            light.setColorAt(1, color);
            sky.fillRect(bounds, light);
        };
        glow({150, -90}, 630, QColor(0, 171, 223, 165));
        glow({60, 875}, 550, QColor(0, 189, 218, 135));
        glow({820, 1110}, 630, QColor(41, 96, 245, 179));
        glow({1570, 740}, 780, QColor(145, 67, 255, 185));

        const auto ribbon = [&](const QPainterPath &path, QColor tint) {
            QLinearGradient shine(0, 0, 1600, 0);
            shine.setColorAt(0, tint);
            shine.setColorAt(0.42, QColor(81, 177, 255, 18));
            shine.setColorAt(1, QColor(213, 158, 255, 104));
            for (int i = 0; i < 18; ++i) {
                sky.setOpacity(0.15 * (18 - i) / 18.0);
                sky.setPen(QPen(shine, 2 + i * 4));
                sky.drawPath(path.translated(0, i * 2));
            }
            sky.setOpacity(1);
            sky.setPen(QPen(shine, 1.25));
            sky.drawPath(path);
        };
        QPainterPath top(QPointF(-10, -58));
        top.cubicTo(420, -64, 435, 266, 1000, -110);
        ribbon(top, QColor(78, 238, 255, 104));
        QPainterPath bottom(QPointF(-10, 970));
        bottom.cubicTo(480, 710, 680, 1230, 1610, 468);
        ribbon(bottom, QColor(78, 238, 255, 160));
    }
    QPainter painter(this);
    painter.drawPixmap(0, 0, m_backdrop);
}
