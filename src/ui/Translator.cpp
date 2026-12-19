// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/Translator.hpp"

#include <QFile>
#include <QHash>
#include <QLocale>
#include <QTranslator>

namespace utau::ui {

namespace {

constexpr LanguageInfo kLanguages[] = {
    {"", "System"},
    {"en", "English"},
    {"pt_BR", "Português (Brasil)"},
    {"ja", "日本語"},
};

/// Looks strings up by their English text, ignoring the context. Escapes in the table:
/// \n (newline), \t (tab) and \\ (backslash).
class TableTranslator final : public QTranslator {
public:
    bool load(const QString& resource) {
        QFile f(resource);
        if (!f.open(QIODevice::ReadOnly)) return false;
        const QString text = QString::fromUtf8(f.readAll());
        for (const QString& line : text.split('\n')) {
            if (line.isEmpty() || line.startsWith('#')) continue;
            const int tab = line.indexOf('\t');
            if (tab <= 0) continue;
            const QString value = unescape(line.mid(tab + 1).trimmed());
            if (!value.isEmpty()) m_table.insert(unescape(line.left(tab)), value);
        }
        return !m_table.isEmpty();
    }

    bool isEmpty() const override { return m_table.isEmpty(); }

    QString translate(const char*, const char* source, const char* = nullptr, int = -1) const override {
        return m_table.value(QString::fromUtf8(source));
    }

private:
    static QString unescape(const QString& s) {
        QString out;
        out.reserve(s.size());
        for (int i = 0; i < s.size(); ++i) {
            if (s[i] == '\\' && i + 1 < s.size()) {
                const QChar n = s[++i];
                out += n == 'n' ? QChar('\n') : n == 't' ? QChar('\t') : n;
            } else {
                out += s[i];
            }
        }
        return out;
    }

    QHash<QString, QString> m_table;
};

} // namespace

const LanguageInfo* languages(int& count) {
    count = static_cast<int>(std::size(kLanguages));
    return kLanguages;
}

void installTranslator(QCoreApplication& app, const QString& code) {
    QString lang = code;
    if (lang.isEmpty()) {
        const QString sys = QLocale::system().name(); // e.g. pt_BR, ja_JP, en_US
        if (sys.startsWith("pt")) lang = "pt_BR";
        else if (sys.startsWith("ja")) lang = "ja";
        else lang = "en";
    }
    if (lang == "en") return;
    auto* translator = new TableTranslator();
    if (translator->load(QString(":/i18n/%1.tsv").arg(lang))) {
        app.installTranslator(translator);
    } else {
        delete translator;
    }
}

} // namespace utau::ui
