// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QFrame>

class QLabel;
class QProgressBar;

/// Small floating panel shown while notes are resampled: the alias being rendered and a
/// progress bar. Simple on purpose, like the classic UTAU render dialog.
class RenderProgressOverlay : public QFrame {
    Q_OBJECT
public:
    explicit RenderProgressOverlay(QWidget* parent);

    void setProgress(const QString& alias, int done, int total);
    /// Places the panel at the top centre of `host` (in `host`'s coordinates).
    void placeAtTopCenter(QWidget* host, const QRect& area);

private:
    QLabel* m_alias = nullptr;
    QProgressBar* m_bar = nullptr;
};
