#include <QApplication>
#include <QMainWindow>
#include <QTimer>

#include "player/VideoPlayerController.h"

int main(int argc, char *argv[])
{
    QApplication application(argc, argv);
    VideoPlayerController videoPlayerController(&application);

    QMainWindow window;
    window.setWindowTitle(QStringLiteral("VideoMagic - 1B"));
    window.resize(960, 600);
    window.show();

    const bool isStartupVerification =
        application.arguments().contains(QStringLiteral("--verify-startup"));
    int verificationExitCode = 1;

    if (isStartupVerification) {
        QTimer::singleShot(1000, &window, [&window, &verificationExitCode]() {
            if (window.isVisible() && window.winId() != 0) {
                verificationExitCode = 0;
            }

            window.close();
        });
    }

    const int applicationExitCode = application.exec();
    return isStartupVerification ? verificationExitCode : applicationExitCode;
}
