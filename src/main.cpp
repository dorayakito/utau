// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/MainWindow.hpp"
#include "ui/Translator.hpp"

#include <QApplication>
#include <QSettings>
#include <QStyle>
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
    // Use the desktop's own style (Breeze on KDE). Fusion only replaces Qt's bare "Windows"
    // fallback, which is what you get without a platform theme.
    if (QApplication::style()->name().compare("windows", Qt::CaseInsensitive) == 0) {
        app.setStyle("Fusion");
    }
    // The language is read before any window exists, so every label is created translated.
    utau::ui::installTranslator(app, QSettings("utau-rt", "utau-rt").value("ui/language").toString());

    utau::ui::MainWindow window;
    window.show();

    return app.exec();
}
