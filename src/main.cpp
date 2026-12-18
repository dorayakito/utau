#include "ui/MainWindow.hpp"

#include <QApplication>
#include <QSurfaceFormat>

int main(int argc, char* argv[]) {
    // Unlock VSync / FPS cap for GPU-accelerated Piano Roll rendering
    QSurfaceFormat fmt;
    fmt.setSwapInterval(0);
    fmt.setSamples(4);
    QSurfaceFormat::setDefaultFormat(fmt);

    QApplication app(argc, argv);
    app.setApplicationName("utau-rt");
    app.setApplicationVersion("0.1.0");
    // Matches utau-rt.desktop so the taskbar groups the window under its launcher/icon
    app.setDesktopFileName("utau-rt");
    app.setStyle("Fusion");

    utau::ui::MainWindow window;
    window.show();

    return app.exec();
}
