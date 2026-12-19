// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// UI translations: English source text -> Portuguese (Brazil) / Japanese, from tables built
// into the executable (resources/i18n/<lang>.tsv). No Qt Linguist tools are needed.

#include <QCoreApplication>
#include <QString>

namespace utau::ui {

/// Translates a UI string (English source text) into the active language.
inline QString T(const char* text) {
    return QCoreApplication::translate("utau", text);
}

/// Languages offered in Settings: code ("" = system), native name.
struct LanguageInfo {
    const char* code;
    const char* nativeName;
};
const LanguageInfo* languages(int& count);

/// Installs the translator for `code` ("" = system language, "en" = none). Call once,
/// before any window is created.
void installTranslator(QCoreApplication& app, const QString& code);

} // namespace utau::ui
