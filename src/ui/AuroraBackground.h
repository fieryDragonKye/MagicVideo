#pragma once

#include <QPixmap>
#include <QWidget>

class AuroraBackground final : public QWidget
{
public:
    explicit AuroraBackground(QWidget *parent);

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    QPixmap m_backdrop;
};
