#pragma once

#include <QFrame>
#include <QLineEdit>
#include <QPushButton>
#include <QSlider>
#include <QVariantAnimation>

class AuroraPathEdit final : public QLineEdit
{
public:
    using QLineEdit::QLineEdit;

protected:
    void paintEvent(QPaintEvent *event) override;
};

class AuroraPanel final : public QFrame
{
public:
    using QFrame::QFrame;

protected:
    void resizeEvent(QResizeEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
};

class AuroraSection final : public QPushButton
{
public:
    AuroraSection(const QIcon &icon, const QString &title, QWidget *body, bool expanded);
    void setBusy(bool busy);

protected:
    void paintEvent(QPaintEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;

private:
    QVariantAnimation m_rotation;
};

class CrystalButton final : public QPushButton
{
public:
    enum class Action { Play, Pause, Previous, Next };
    CrystalButton(Action action, const QString &label, QWidget *parent);

protected:
    void paintEvent(QPaintEvent *) override;

private:
    void enterEvent(QEnterEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void hideEvent(QHideEvent *event) override;
    void animateLight(qreal target);
    Action m_action;
    QVariantAnimation m_light;
    qreal m_intensity = 0;
};

class AuroraTimeline final : public QSlider
{
public:
    explicit AuroraTimeline(QWidget *parent);
    void setStepping(bool active)
    {
        if (m_stepping == active) return;
        m_stepping = active;
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override;

private:
    bool m_stepping = false;
};
