// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QDialog>
#include <QMap>

class QLabel;
class QProgressBar;
class QPushButton;

namespace utau::ui {

class FeatureManager;

/// "Features" window: optional extras that are installed or switched on only when wanted.
class FeaturesDialog : public QDialog {
    Q_OBJECT
public:
    FeaturesDialog(FeatureManager* manager, QWidget* parent = nullptr);

private:
    struct Row {
        QLabel* status = nullptr;
        QPushButton* action = nullptr;
        QPushButton* remove = nullptr;
        QProgressBar* bar = nullptr;
    };
    void refresh();
    void onAction(const QString& id);
    void onRemove(const QString& id);

    FeatureManager* m_manager;
    QMap<QString, Row> m_rows;
};

} // namespace utau::ui
