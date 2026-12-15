#pragma once

#include <QDialog>
#include <QImage>

class QToolButton;

class PixelPointDialog final : public QDialog
{
    Q_OBJECT

public:
    PixelPointDialog(const QImage &image, qint64 frameNumber, QWidget *parent = nullptr);

protected:
    bool event(QEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void changeEvent(QEvent *event) override;

private:
    void toggleFullScreen();
    QToolButton *m_fullScreenButton = nullptr;
    Qt::WindowStates m_windowedState;
    QByteArray m_windowedGeometry;
};