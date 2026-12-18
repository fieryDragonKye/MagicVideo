#include "ui/PixelPointDialog.h"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QGraphicsView>
#include <QLineF>
#include <QMouseEvent>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollBar>
#include <QTest>
#include <QToolButton>
#include <QWheelEvent>

#if defined(Q_OS_WIN) && defined(VIDEOMAGIC_DARK_TITLE_BAR)
#include <QOperatingSystemVersion>
#include <qt_windows.h>
#include <dwmapi.h>
#endif

namespace
{
void clickViewport(QGraphicsView *view, const QPointF &position)
{
    QWidget *viewport = view->viewport();
    const QPointF global = viewport->mapToGlobal(position);
    QMouseEvent press(QEvent::MouseButtonPress, position, global,
        Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QMouseEvent release(QEvent::MouseButtonRelease, position, global,
        Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(viewport, &press);
    QApplication::sendEvent(viewport, &release);
}

void clickSource(QGraphicsView *view, const QPointF &position)
{
    clickViewport(view, view->viewportTransform().map(position));
}
}

class PixelPointDialogTest final : public QObject
{
    Q_OBJECT

private slots:
    void sourceCoordinatesAndCopy();
    void actualSizeKeepsPoints();
    void fullScreenKeepsPoints();
    void zoomAndPanKeepCoordinates();
    void markerStylesKeepCoordinates();
#if defined(Q_OS_WIN) && defined(VIDEOMAGIC_DARK_TITLE_BAR)
    void nativeTitleBarStaysDark();
#endif
};

void PixelPointDialogTest::sourceCoordinatesAndCopy()
{
    QImage image(1920, 1080, QImage::Format_RGB32);
    image.fill(Qt::darkGray);
    image.setDevicePixelRatio(2.0);
    PixelPointDialog dialog(image, 42);
    dialog.resize(720, 660);
    dialog.show();
    QApplication::processEvents();

    auto *view = dialog.findChild<QGraphicsView *>(QStringLiteral("pixelPointView"));
    auto *output = dialog.findChild<QPlainTextEdit *>(QStringLiteral("pixelPointOutput"));
    auto *copy = dialog.findChild<QPushButton *>(QStringLiteral("pixelPointCopy"));
    auto *undo = dialog.findChild<QPushButton *>(QStringLiteral("pixelPointUndo"));
    auto *clear = dialog.findChild<QPushButton *>(QStringLiteral("pixelPointClear"));
    QVERIFY(view && output && copy && undo && clear);
    QCOMPARE(view->sceneRect(), QRectF(0, 0, 1920, 1080));
    QVERIFY(!copy->isEnabled());
    const QRectF drawn = view->viewportTransform().mapRect(view->sceneRect());
    QVERIFY(drawn.top() > 8);
    clickViewport(view, QPointF(drawn.center().x(), drawn.top() - 5));
    clickSource(view, QPointF(1920.5, 540.5));
    QCOMPARE(output->toPlainText(), QStringLiteral("[]"));

    clickSource(view, QPointF(0.5, 0.5));
    clickSource(view, QPointF(1919.5, 0.5));
    clickSource(view, QPointF(960.5, 540.5));
    clickSource(view, QPointF(0.5, 1079.5));
    clickSource(view, QPointF(1919.5, 1079.5));
    const QString coordinates = QStringLiteral("[\"0,0\",\"1919,0\",\"960,540\",\"0,1079\",\"1919,1079\"]");
    QCOMPARE(output->toPlainText(), coordinates);
    QTest::mouseClick(copy, Qt::LeftButton);
    QCOMPARE(QApplication::clipboard()->text(), coordinates);
    QTest::mouseClick(undo, Qt::LeftButton);
    QCOMPARE(output->toPlainText(), QStringLiteral("[\"0,0\",\"1919,0\",\"960,540\",\"0,1079\"]"));
    QTest::mouseClick(clear, Qt::LeftButton);
    QCOMPARE(output->toPlainText(), QStringLiteral("[]"));
    QVERIFY(!copy->isEnabled());
}

void PixelPointDialogTest::actualSizeKeepsPoints()
{
    QImage image(1920, 1080, QImage::Format_RGB32);
    image.fill(Qt::darkGray);
    PixelPointDialog dialog(image, 1);
    dialog.show();
    QApplication::processEvents();
    auto *view = dialog.findChild<QGraphicsView *>(QStringLiteral("pixelPointView"));
    auto *output = dialog.findChild<QPlainTextEdit *>(QStringLiteral("pixelPointOutput"));
    auto *actualSize = dialog.findChild<QToolButton *>(QStringLiteral("pixelPointActualSize"));
    auto *fit = dialog.findChild<QToolButton *>(QStringLiteral("pixelPointFit"));
    QVERIFY(view && output && actualSize && fit);

    clickSource(view, QPointF(960.5, 540.5));
    QTest::mouseClick(actualSize, Qt::LeftButton);
    QApplication::processEvents();
    QVERIFY(qAbs(view->transform().m11() * view->viewport()->devicePixelRatioF() - 1.0) < 0.000001);
    QCOMPARE(output->toPlainText(), QStringLiteral("[\"960,540\"]"));
    QVERIFY(view->horizontalScrollBar()->maximum() > view->horizontalScrollBar()->minimum());
    QVERIFY(view->verticalScrollBar()->maximum() > view->verticalScrollBar()->minimum());
    view->horizontalScrollBar()->setValue(view->horizontalScrollBar()->maximum());
    view->verticalScrollBar()->setValue(view->verticalScrollBar()->maximum());
    const QPointF nearBottomRight(1850.5, 1030.5);
    QVERIFY(QRectF(view->viewport()->rect()).contains(view->viewportTransform().map(nearBottomRight)));
    clickSource(view, nearBottomRight);
    QTest::mouseClick(fit, Qt::LeftButton);
    dialog.resize(560, 460);
    QApplication::processEvents();
    clickSource(view, QPointF(120.5, 80.5));
    QCOMPARE(output->toPlainText(), QStringLiteral("[\"960,540\",\"1850,1030\",\"120,80\"]"));
}

void PixelPointDialogTest::fullScreenKeepsPoints()
{
    QImage image(1280, 720, QImage::Format_RGB32);
    image.fill(Qt::darkGray);
    QWidget player;
    player.showFullScreen();
    PixelPointDialog dialog(image, 23, &player);
    dialog.resize(620, 460);
    dialog.open();
    QApplication::processEvents();
    auto *view = dialog.findChild<QGraphicsView *>(QStringLiteral("pixelPointView"));
    auto *output = dialog.findChild<QPlainTextEdit *>(QStringLiteral("pixelPointOutput"));
    auto *fullScreen = dialog.findChild<QToolButton *>(QStringLiteral("pixelPointFullScreen"));
    QVERIFY(view && output && fullScreen);
    const QSize windowedSize = dialog.size();
    const QPointF sourceCenter(640.5, 360.5);
    clickSource(view, sourceCenter);

    QTest::mouseClick(fullScreen, Qt::LeftButton);
    QTRY_VERIFY(dialog.isFullScreen());
    QVERIFY(player.isFullScreen());
    QVERIFY(QApplication::activeModalWidget() == &dialog);
    QCOMPARE(output->toPlainText(), QStringLiteral("[\"640,360\"]"));
    clickSource(view, sourceCenter);
    QTest::keyClick(view, Qt::Key_Escape);
    QTRY_VERIFY(!dialog.isFullScreen());
    QVERIFY(dialog.isVisible());
    QVERIFY(player.isFullScreen());
    QCOMPARE(dialog.size(), windowedSize);
    QCOMPARE(output->toPlainText(), QStringLiteral("[\"640,360\",\"640,360\"]"));
    QTest::keyClick(view, Qt::Key_F11);
    QTRY_VERIFY(dialog.isFullScreen());
    QTest::keyClick(view, Qt::Key_F11);
    QTRY_VERIFY(!dialog.isFullScreen());
    QVERIFY(player.isFullScreen());
    QCOMPARE(output->toPlainText(), QStringLiteral("[\"640,360\",\"640,360\"]"));
}

void PixelPointDialogTest::zoomAndPanKeepCoordinates()
{
    QImage image(1920, 1080, QImage::Format_RGB32);
    image.fill(Qt::darkGray);
    PixelPointDialog dialog(image, 23);
    dialog.resize(620, 460);
    dialog.show();
    QApplication::processEvents();
    auto *view = dialog.findChild<QGraphicsView *>(QStringLiteral("pixelPointView"));
    auto *output = dialog.findChild<QPlainTextEdit *>(QStringLiteral("pixelPointOutput"));
    QVERIFY(view && output);
    QWidget *viewport = view->viewport();
    const QPointF target(1120.5, 460.5);
    clickSource(view, target);
    const QPointF anchor = view->viewportTransform().map(target);
    const qreal fitScale = view->transform().m11();
    QWheelEvent zoom(anchor, viewport->mapToGlobal(anchor), QPoint(), QPoint(0, 480),
        Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
    QApplication::sendEvent(viewport, &zoom);
    QVERIFY(view->transform().m11() > 2 * fitScale);
    QVERIFY(QLineF(view->viewportTransform().map(target), anchor).length() <= 2);

    const QPointF beforePan = view->viewportTransform().map(target);
    const QPointF afterPan = beforePan - QPointF(33, 29);
    QMouseEvent press(QEvent::MouseButtonPress, beforePan, viewport->mapToGlobal(beforePan),
        Qt::MiddleButton, Qt::MiddleButton, Qt::NoModifier);
    QMouseEvent move(QEvent::MouseMove, afterPan, viewport->mapToGlobal(afterPan),
        Qt::NoButton, Qt::MiddleButton, Qt::NoModifier);
    QMouseEvent release(QEvent::MouseButtonRelease, afterPan, viewport->mapToGlobal(afterPan),
        Qt::MiddleButton, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(viewport, &press);
    QApplication::sendEvent(viewport, &move);
    QApplication::sendEvent(viewport, &release);
    QVERIFY(QLineF(view->viewportTransform().map(target), afterPan).length() <= 2);
    QCOMPARE(output->toPlainText(), QStringLiteral("[\"1120,460\"]"));
    clickSource(view, target);
    QCOMPARE(output->toPlainText(), QStringLiteral("[\"1120,460\",\"1120,460\"]"));
}

void PixelPointDialogTest::markerStylesKeepCoordinates()
{
    QImage image(640, 360, QImage::Format_RGB32);
    const QColor background(Qt::darkGray);
    image.fill(background);
    PixelPointDialog dialog(image, 23);
    dialog.show();
    QApplication::processEvents();
    auto *view = dialog.findChild<QGraphicsView *>(QStringLiteral("pixelPointView"));
    auto *output = dialog.findChild<QPlainTextEdit *>(QStringLiteral("pixelPointOutput"));
    auto *solid = dialog.findChild<QCheckBox *>(QStringLiteral("pixelPointSolid"));
    QVERIFY(view && output && solid && !solid->isChecked());
    const QPointF target(320.5, 180.5);
    const QPointF center = view->viewportTransform().map(target);
    const auto sample = [view](const QPointF &point) {
        const QPixmap pixels = view->viewport()->grab();
        return pixels.toImage().pixelColor((point * pixels.devicePixelRatio()).toPoint());
    };
    const QColor untouchedCenter = sample(center);
    const QPointF outside = center - QPointF(5, 0);
    const QColor untouchedOutside = sample(outside);
    const auto sameColor = [](const QColor &first, const QColor &second) {
        return first.isValid() && second.isValid() && first.alpha() == second.alpha()
            && qAbs(first.red() - second.red()) <= 3
            && qAbs(first.green() - second.green()) <= 3
            && qAbs(first.blue() - second.blue()) <= 3;
    };
    clickSource(view, target);
    QVERIFY(sameColor(sample(center), untouchedCenter));
    solid->setChecked(true);
    QVERIFY(sameColor(sample(center), QColor(QStringLiteral("#f4d28a"))));
    QVERIFY(sameColor(sample(outside), untouchedOutside));
    QCOMPARE(output->toPlainText(), QStringLiteral("[\"320,180\"]"));
}

#if defined(Q_OS_WIN) && defined(VIDEOMAGIC_DARK_TITLE_BAR)
void PixelPointDialogTest::nativeTitleBarStaysDark()
{
    if (QGuiApplication::platformName() != QStringLiteral("windows")
        || QOperatingSystemVersion::current() < QOperatingSystemVersion::Windows11) {
        QSKIP("Requires the Windows 11 desktop");
    }
    HIGHCONTRASTW contrast{};
    contrast.cbSize = sizeof(contrast);
    if (!SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(contrast), &contrast, 0)
        || (contrast.dwFlags & HCF_HIGHCONTRASTON)) {
        QSKIP("System contrast colors take precedence");
    }

    QImage image(640, 360, QImage::Format_RGB32);
    image.fill(Qt::darkGray);
    PixelPointDialog dialog(image, 23);
    dialog.resize(620, 460);
    dialog.show();
    QVERIFY(QTest::qWaitForWindowActive(&dialog));
    auto *button = dialog.findChild<QToolButton *>(QStringLiteral("pixelPointFullScreen"));
    QVERIFY(button);

    const auto window = [&dialog] { return reinterpret_cast<HWND>(dialog.internalWinId()); };
    const auto style = [&window] { return GetWindowLongPtrW(window(), GWL_STYLE); };
    const auto raiseForCapture = [&window] {
        return SetWindowPos(window(), HWND_TOPMOST, 0, 0, 0, 0,
            SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
    };
    const auto captionColor = [&window] {
        RECT frame{};
        POINT client{};
        if (FAILED(DwmFlush()) || FAILED(DwmGetWindowAttribute(window(), DWMWA_EXTENDED_FRAME_BOUNDS,
                                             &frame, sizeof(frame)))
            || !ClientToScreen(window(), &client) || client.y <= frame.top) {
            return QColor();
        }
        const POINT sample{(frame.left + frame.right) / 2, (frame.top + client.y) / 2};
        if (GetAncestor(WindowFromPoint(sample), GA_ROOT) != window()) return QColor();

        const HDC desktop = GetDC(nullptr);
        if (!desktop) return QColor();
        const COLORREF pixel = GetPixel(desktop, sample.x, sample.y);
        ReleaseDC(nullptr, desktop);
        if (pixel == CLR_INVALID) return QColor();
        return QColor(GetRValue(pixel), GetGValue(pixel), GetBValue(pixel));
    };

    const QColor charcoal(QStringLiteral("#08172e"));
    const LONG_PTR windowedStyle = style();
    QVERIFY((windowedStyle & WS_CAPTION) == WS_CAPTION);
    QVERIFY(raiseForCapture());
    QTRY_COMPARE(captionColor(), charcoal);
    QTest::mouseClick(button, Qt::LeftButton);
    QTRY_VERIFY(dialog.isFullScreen());
    QTRY_VERIFY((style() & WS_CAPTION) == 0);
    QTest::keyClick(&dialog, Qt::Key_Escape);
    QTRY_VERIFY(!dialog.isFullScreen());
    QCOMPARE(style(), windowedStyle);
    QVERIFY(raiseForCapture());
    QTRY_COMPARE(captionColor(), charcoal);
}
#endif

QTEST_MAIN(PixelPointDialogTest)
#include "PixelPointDialogTest.moc"