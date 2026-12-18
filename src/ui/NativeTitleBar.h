#pragma once

#include <QtGlobal>

#if defined(Q_OS_WIN) && defined(VIDEOMAGIC_DARK_TITLE_BAR)
#include <QEvent>
#include <QtGui/qwindowdefs.h>
#include <qt_windows.h>
#include <dwmapi.h>

namespace NativeTitleBar
{
inline bool needsUpdate(QEvent::Type type)
{
    return type == QEvent::WinIdChange || type == QEvent::Show || type == QEvent::ThemeChange;
}

inline void applyColors(WId windowId)
{
    if (!windowId) {
        return;
    }

    constexpr DWORD captionColorAttribute = 35;
    constexpr DWORD textColorAttribute = 36;
    constexpr COLORREF defaultColor = 0xffffffffu;
    const auto window = reinterpret_cast<HWND>(windowId);
    const auto setColor = [window](DWORD attribute, COLORREF color) {
        return SUCCEEDED(DwmSetWindowAttribute(window, attribute, &color, sizeof(color)));
    };
    constexpr COLORREF caption = RGB(0x08, 0x17, 0x2e);
    constexpr COLORREF text = RGB(0xef, 0xf8, 0xff);
    HIGHCONTRASTW contrast{};
    contrast.cbSize = sizeof(contrast);
    if (SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(contrast), &contrast, 0)
        && !(contrast.dwFlags & HCF_HIGHCONTRASTON)
        && setColor(captionColorAttribute, caption)
        && setColor(textColorAttribute, text)) {
        return;
    }

    setColor(captionColorAttribute, defaultColor);
    setColor(textColorAttribute, defaultColor);
}
}
#endif