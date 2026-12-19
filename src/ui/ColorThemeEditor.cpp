// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/ColorThemeEditor.hpp"
#include "ui/Translator.hpp"
#include "core/Encoding.hpp"

#include <QCheckBox>
#include <QColorDialog>
#include <QGuiApplication>
#include <QPalette>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QSaveFile>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QStandardPaths>
#include <QVBoxLayout>

#include <algorithm>

namespace utau::ui {

namespace {

constexpr qint64 kMaxIniBytes = 4 * 1024 * 1024; // theme lists and setting.ini are a few KB

QString userThemesPath() {
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/utaucolours.ini";
}

bool readSmallFile(const QString& path, std::string& out) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly) || f.size() > kMaxIniBytes) return false;
    const QByteArray bytes = f.readAll();
    out.assign(bytes.constData(), static_cast<size_t>(bytes.size()));
    return true;
}

bool writeFileAtomically(const QString& path, const std::string& data) {
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly)) return false;
    f.write(data.data(), static_cast<qint64>(data.size()));
    return f.commit();
}

QColor toQColor(uint32_t rgb) {
    return QColor((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF);
}

uint32_t toRgb(const QColor& c) {
    return (static_cast<uint32_t>(c.red()) << 16) | (static_cast<uint32_t>(c.green()) << 8) |
           static_cast<uint32_t>(c.blue());
}

} // namespace

std::vector<core::ColorTheme> loadUserColorThemes() {
    std::string raw;
    if (!readSmallFile(userThemesPath(), raw)) return {};
    auto themes = core::parseColorThemeList(core::toUtf8(raw));
    themes.erase(std::remove_if(themes.begin(), themes.end(), [](const core::ColorTheme& t) {
        return core::isBuiltinColorTheme(t.name);
    }), themes.end());
    return themes;
}

void saveUserColorThemes(const std::vector<core::ColorTheme>& themes) {
    QDir().mkpath(QFileInfo(userThemesPath()).absolutePath());
    writeFileAtomically(userThemesPath(), core::writeColorThemeList(themes));
}

std::vector<core::ColorTheme> allColorThemes() {
    auto themes = core::builtinColorThemes();
    for (auto& t : loadUserColorThemes()) themes.push_back(std::move(t));
    return themes;
}

bool systemIsDark() {
    return QGuiApplication::palette().color(QPalette::Window).lightnessF() < 0.5;
}

QString resolvedColorThemeName(const QString& name) {
    if (!name.isEmpty()) return name;
    return systemIsDark() ? QStringLiteral("Dark") : QStringLiteral("UTAU-RT");
}

core::ColorTheme findColorTheme(const QString& requested) {
    const QString name = resolvedColorThemeName(requested);
    auto themes = allColorThemes();
    for (const auto& t : themes) {
        if (QString::fromStdString(t.name) == name) return t;
    }
    return themes.front();
}

ColorThemeEditor::ColorThemeEditor(const QString& activeTheme, QWidget* parent)
    : QWidget(parent), m_themes(allColorThemes()) {
    auto* root = new QVBoxLayout(this);

    auto* top = new QHBoxLayout();
    top->addWidget(new QLabel(T("Theme:"), this));
    m_combo = new QComboBox(this);
    top->addWidget(m_combo, 1);
    auto* dupBtn = new QPushButton(T("Duplicate"), this);
    m_renameBtn = new QPushButton(T("Rename..."), this);
    m_deleteBtn = new QPushButton(T("Delete"), this);
    top->addWidget(dupBtn);
    top->addWidget(m_renameBtn);
    top->addWidget(m_deleteBtn);
    root->addLayout(top);

    // One row per color: label + swatch button showing the UTAU value (&HBBGGRR).
    auto* scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    auto* gridHost = new QWidget(scroll);
    auto* grid = new QGridLayout(gridHost);
    grid->setColumnStretch(0, 1);
    int row = 0;
    auto addKeys = [&](const std::vector<core::ColorKeyInfo>& keys, const QString& title) {
        auto* header = new QLabel(QString("<b>%1</b>").arg(title), gridHost);
        grid->addWidget(header, row++, 0, 1, 2);
        for (const auto& k : keys) {
            auto* label = new QLabel(T(k.label), gridHost);
            label->setToolTip(QString::fromUtf8(k.key));
            auto* btn = new QPushButton(gridHost);
            btn->setMinimumWidth(130);
            btn->setToolTip(QString::fromUtf8(k.key));
            const std::string key = k.key;
            connect(btn, &QPushButton::clicked, this, [this, key]() { editColor(key); });
            m_swatches[key] = btn;
            grid->addWidget(label, row, 0);
            grid->addWidget(btn, row, 1);
            ++row;
        }
    };
    addKeys(core::utauColorKeys(), T("Piano roll"));
    addKeys(core::extensionColorKeys(), T("Lanes"));
    scroll->setWidget(gridHost);
    root->addWidget(scroll, 1);

    auto* io = new QGridLayout();
    auto* importListBtn = new QPushButton(T("Import themes..."), this);
    auto* exportListBtn = new QPushButton(T("Export themes..."), this);
    auto* importIniBtn = new QPushButton(T("Import setting.ini..."), this);
    auto* applyIniBtn = new QPushButton(T("Apply to setting.ini..."), this);
    importListBtn->setToolTip(T("UTAU Colours / utaucolors theme list"));
    applyIniBtn->setToolTip(T("Writes the colors to a UTAU setting.ini (keeps a .bak)"));
    io->addWidget(importListBtn, 0, 0);
    io->addWidget(exportListBtn, 0, 1);
    io->addWidget(importIniBtn, 1, 0);
    io->addWidget(applyIniBtn, 1, 1);
    root->addLayout(io);

    connect(m_combo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) { refreshSwatches(); });
    connect(dupBtn, &QPushButton::clicked, this, &ColorThemeEditor::onDuplicate);
    connect(m_renameBtn, &QPushButton::clicked, this, &ColorThemeEditor::onRename);
    connect(m_deleteBtn, &QPushButton::clicked, this, &ColorThemeEditor::onDelete);
    connect(importListBtn, &QPushButton::clicked, this, &ColorThemeEditor::onImportList);
    connect(exportListBtn, &QPushButton::clicked, this, &ColorThemeEditor::onExportList);
    connect(importIniBtn, &QPushButton::clicked, this, &ColorThemeEditor::onImportSettingIni);
    connect(applyIniBtn, &QPushButton::clicked, this, &ColorThemeEditor::onApplyToSettingIni);

    rebuildCombo(activeTheme);
}

QString ColorThemeEditor::activeThemeName() const {
    return m_combo->currentData().toString();
}

void ColorThemeEditor::commit() const {
    std::vector<core::ColorTheme> user;
    for (const auto& t : m_themes) {
        if (!core::isBuiltinColorTheme(t.name)) user.push_back(t);
    }
    saveUserColorThemes(user);
}

core::ColorTheme* ColorThemeEditor::current() {
    const int idx = m_combo->currentIndex();
    if (idx == 0) { // Automatic: show (and copy on edit) the theme it currently resolves to
        const std::string name = resolvedColorThemeName(QString()).toStdString();
        for (auto& t : m_themes) {
            if (t.name == name) return &t;
        }
        return m_themes.empty() ? nullptr : &m_themes.front();
    }
    if (idx < 1 || idx > static_cast<int>(m_themes.size())) return nullptr;
    return &m_themes[static_cast<size_t>(idx - 1)];
}

void ColorThemeEditor::rebuildCombo(const QString& select) {
    {
        const QSignalBlocker block(m_combo);
        m_combo->clear();
        m_combo->addItem(T("Automatic (light/dark from system)"), QString());
        for (const auto& t : m_themes) {
            const QString name = QString::fromStdString(t.name);
            m_combo->addItem(name);
            m_combo->setItemData(m_combo->count() - 1, name);
        }
        int idx = 0;
        for (int i = 0; i < m_combo->count(); ++i) {
            if (m_combo->itemData(i).toString() == select) idx = i;
        }
        m_combo->setCurrentIndex(idx);
    }
    refreshSwatches();
}

void ColorThemeEditor::refreshSwatches() {
    const core::ColorTheme* t = current();
    if (!t) return;
    const bool builtin = core::isBuiltinColorTheme(t->name) || m_combo->currentIndex() == 0;
    m_renameBtn->setEnabled(!builtin);
    m_deleteBtn->setEnabled(!builtin);
    for (auto& [key, btn] : m_swatches) {
        const QColor c = toQColor(t->color(key));
        const QColor textColor = c.lightnessF() < 0.5 ? Qt::white : Qt::black;
        btn->setText(QString::fromStdString(core::formatVbColor(t->color(key))));
        btn->setStyleSheet(QString("QPushButton { background: %1; color: %2; border: 1px solid #777; padding: 3px; }")
                               .arg(c.name(), textColor.name()));
    }
}

QString ColorThemeEditor::uniqueName(const QString& base) const {
    auto taken = [&](const QString& n) {
        return std::any_of(m_themes.begin(), m_themes.end(), [&](const core::ColorTheme& t) {
            return QString::fromStdString(t.name) == n;
        });
    };
    if (!taken(base)) return base;
    for (int i = 2;; ++i) {
        const QString n = QString("%1 %2").arg(base).arg(i);
        if (!taken(n)) return n;
    }
}

core::ColorTheme* ColorThemeEditor::editableCurrent() {
    core::ColorTheme* t = current();
    if (!t) return nullptr;
    if (!core::isBuiltinColorTheme(t->name)) return t;
    // Built-in themes stay as shipped: changing one makes a copy and edits that.
    core::ColorTheme copy = *t;
    copy.name = uniqueName(QString::fromStdString(t->name) + " (custom)").toStdString();
    m_themes.push_back(copy);
    rebuildCombo(QString::fromStdString(copy.name));
    return current();
}

void ColorThemeEditor::editColor(const std::string& key) {
    core::ColorTheme* t = current();
    if (!t) return;
    const QColor chosen = QColorDialog::getColor(toQColor(t->color(key)), this, QString::fromStdString(key));
    if (!chosen.isValid()) return;
    if (core::ColorTheme* e = editableCurrent()) {
        e->colors[key] = toRgb(chosen);
        refreshSwatches();
    }
}

void ColorThemeEditor::onDuplicate() {
    const core::ColorTheme* t = current();
    if (!t) return;
    core::ColorTheme copy = *t;
    copy.name = uniqueName(QString::fromStdString(t->name) + " (copy)").toStdString();
    m_themes.push_back(copy);
    rebuildCombo(QString::fromStdString(copy.name));
}

void ColorThemeEditor::onRename() {
    core::ColorTheme* t = current();
    if (!t || core::isBuiltinColorTheme(t->name)) return;
    bool ok = false;
    const QString name = QInputDialog::getText(this, T("Rename Theme"), T("New theme name:"), QLineEdit::Normal,
                                               QString::fromStdString(t->name), &ok).trimmed();
    if (!ok || name.isEmpty() || name == QString::fromStdString(t->name)) return;
    if (name.contains('[') || name.contains(']')) {
        QMessageBox::warning(this, T("Rename Theme"), T("Theme names cannot contain [ or ]."));
        return;
    }
    t->name = uniqueName(name).toStdString();
    rebuildCombo(QString::fromStdString(t->name));
}

void ColorThemeEditor::onDelete() {
    const core::ColorTheme* t = current();
    if (!t || core::isBuiltinColorTheme(t->name)) return;
    if (QMessageBox::question(this, T("Delete Theme"),
                              T("Delete the theme \"%1\"?").arg(QString::fromStdString(t->name))) != QMessageBox::Yes) {
        return;
    }
    m_themes.erase(m_themes.begin() + m_combo->currentIndex());
    rebuildCombo(QString::fromStdString(m_themes.front().name));
}

void ColorThemeEditor::onImportList() {
    const QString path = QFileDialog::getOpenFileName(this, T("Import Theme List"), QString(), T("Theme list (*.ini);;All files (*)"));
    if (path.isEmpty()) return;
    std::string raw;
    if (!readSmallFile(path, raw)) {
        QMessageBox::warning(this, T("Import Theme List"), T("Could not read the file (missing or too large)."));
        return;
    }
    const auto themes = core::parseColorThemeList(core::toUtf8(raw));
    if (themes.empty()) {
        QMessageBox::warning(this, T("Import Theme List"), T("No themes found in this file."));
        return;
    }
    QString last;
    for (core::ColorTheme t : themes) {
        t.name = uniqueName(QString::fromStdString(t.name)).toStdString();
        last = QString::fromStdString(t.name);
        m_themes.push_back(std::move(t));
    }
    rebuildCombo(last);
    QMessageBox::information(this, T("Import Theme List"), T("Imported %1 theme(s).").arg(themes.size()));
}

void ColorThemeEditor::onExportList() {
    const QString path = QFileDialog::getSaveFileName(this, T("Export Theme List"), "utaucolours.ini", T("Theme list (*.ini)"));
    if (path.isEmpty()) return;
    if (!writeFileAtomically(path, core::writeColorThemeList(m_themes))) {
        QMessageBox::warning(this, T("Export Theme List"), T("Could not write the file."));
    }
}

void ColorThemeEditor::onImportSettingIni() {
    const QString path = QFileDialog::getOpenFileName(this, T("Import from UTAU setting.ini"), QString(), T("setting.ini (*.ini);;All files (*)"));
    if (path.isEmpty()) return;
    std::string raw;
    if (!readSmallFile(path, raw)) {
        QMessageBox::warning(this, T("Import from setting.ini"), T("Could not read the file (missing or too large)."));
        return;
    }
    core::ColorTheme t = core::colorThemeFromSettingIni(core::toUtf8(raw), uniqueName("UTAU setting.ini").toStdString());
    if (t.colors.empty()) {
        QMessageBox::warning(this, T("Import from setting.ini"), T("This setting.ini has no COLOR_ entries."));
        return;
    }
    m_themes.push_back(t);
    rebuildCombo(QString::fromStdString(t.name));
}

void ColorThemeEditor::onApplyToSettingIni() {
    const core::ColorTheme* t = current();
    if (!t) return;
    const QString path = QFileDialog::getOpenFileName(this, T("Apply Theme to UTAU setting.ini"), QString(), T("setting.ini (*.ini)"));
    if (path.isEmpty()) return;
    std::string raw;
    if (!readSmallFile(path, raw)) {
        QMessageBox::warning(this, T("Apply to setting.ini"), T("Could not read the file (missing or too large)."));
        return;
    }
    // Keep the original next to it before changing anything.
    if (!writeFileAtomically(path + ".bak", raw) || !writeFileAtomically(path, core::applyColorThemeToSettingIni(raw, *t))) {
        QMessageBox::warning(this, T("Apply to setting.ini"), T("Could not write the file."));
        return;
    }
    QMessageBox::information(this, T("Apply to setting.ini"),
                             T("Theme \"%1\" written to %2.\nThe previous file was kept as %2.bak.")
                                 .arg(QString::fromStdString(t->name), path));
}

} // namespace utau::ui
