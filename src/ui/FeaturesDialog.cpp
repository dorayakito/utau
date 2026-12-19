// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/FeaturesDialog.hpp"
#include "ui/FeatureManager.hpp"
#include "ui/Translator.hpp"

#include <QDialogButtonBox>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QLocale>
#include <QMessageBox>
#include <QProgressBar>
#include <QPushButton>
#include <QScrollArea>
#include <QUrl>
#include <QVBoxLayout>

namespace utau::ui {
namespace {

QString sizeText(qint64 bytes) {
    return QLocale().formattedDataSize(bytes, 1, QLocale::DataSizeTraditionalFormat);
}

QString kindText(const QString& kind) {
    if (kind == "builtin") return T("Built in");
    if (kind == "utau-plugin") return T("UTAU plugin");
    return T("Download");
}

} // namespace

FeaturesDialog::FeaturesDialog(FeatureManager* manager, QWidget* parent) : QDialog(parent), m_manager(manager) {
    setWindowTitle(T("Features"));
    resize(640, 620);
    auto* root = new QVBoxLayout(this);
    auto* intro = new QLabel(T("Optional extras. Downloads come from each author's official page and are checked "
                               "before installing."), this);
    intro->setWordWrap(true);
    root->addWidget(intro);

    auto* scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    auto* host = new QWidget(scroll);
    auto* list = new QVBoxLayout(host);
    list->setSpacing(8);

    for (const FeatureInfo& f : manager->features()) {
        auto* card = new QFrame(host);
        card->setFrameShape(QFrame::StyledPanel);
        auto* lay = new QVBoxLayout(card);
        lay->setSpacing(4);

        auto* head = new QHBoxLayout();
        auto* title = new QLabel(QString("<b>%1</b> %2").arg(f.name.toHtmlEscaped(), f.version.toHtmlEscaped()), card);
        head->addWidget(title, 1);
        Row row;
        row.status = new QLabel(card);
        head->addWidget(row.status);
        lay->addLayout(head);

        auto* desc = new QLabel(T(f.description.toUtf8().constData()), card);
        desc->setWordWrap(true);
        lay->addWidget(desc);

        QStringList meta;
        meta << kindText(f.kind) << f.author.toHtmlEscaped() << T("License: %1").arg(f.license.toHtmlEscaped());
        if (f.size > 0) meta << sizeText(f.size);
        if (!f.homepage.isEmpty()) {
            meta << QString("<a href=\"%1\">%2</a>").arg(f.homepage.toHtmlEscaped(), QUrl(f.homepage).host());
        }
        auto* info = new QLabel(meta.join(" · "), card);
        info->setOpenExternalLinks(true);
        info->setWordWrap(true);
        QFont small = info->font();
        small.setPointSizeF(small.pointSizeF() * 0.9);
        info->setFont(small);
        lay->addWidget(info);
        if (!f.requirement.isEmpty()) {
            auto* req = new QLabel(T(f.requirement.toUtf8().constData()), card);
            req->setFont(small);
            req->setWordWrap(true);
            lay->addWidget(req);
        }

        auto* buttons = new QHBoxLayout();
        row.bar = new QProgressBar(card);
        row.bar->setTextVisible(false);
        row.bar->setMaximumHeight(8);
        row.bar->hide();
        buttons->addWidget(row.bar, 1);
        buttons->addStretch();
        row.remove = new QPushButton(card);
        row.action = new QPushButton(card);
        buttons->addWidget(row.remove);
        buttons->addWidget(row.action);
        lay->addLayout(buttons);

        const QString id = f.id;
        connect(row.action, &QPushButton::clicked, this, [this, id]() { onAction(id); });
        connect(row.remove, &QPushButton::clicked, this, [this, id]() { onRemove(id); });
        m_rows.insert(id, row);
        list->addWidget(card);
    }
    list->addStretch();
    scroll->setWidget(host);
    root->addWidget(scroll, 1);

    auto* box = new QDialogButtonBox(QDialogButtonBox::Close, this);
    connect(box, &QDialogButtonBox::rejected, this, &QDialog::reject);
    root->addWidget(box);

    connect(manager, &FeatureManager::changed, this, &FeaturesDialog::refresh);
    connect(manager, &FeatureManager::progress, this, [this](const QString& id, qint64 got, qint64 total) {
        auto it = m_rows.find(id);
        if (it == m_rows.end()) return;
        it->bar->show();
        it->bar->setRange(0, total > 0 ? 1000 : 0);
        if (total > 0) it->bar->setValue(static_cast<int>(got * 1000 / total));
    });
    connect(manager, &FeatureManager::stateChanged, this, [this](const QString& id, const QString& status) {
        auto it = m_rows.find(id);
        if (it != m_rows.end()) it->status->setText(status);
    });
    connect(manager, &FeatureManager::finished, this, [this](const QString& id, bool ok, const QString& message) {
        refresh();
        if (!ok) QMessageBox::warning(this, T("Features"), message);
        Q_UNUSED(id);
    });
    refresh();
}

void FeaturesDialog::refresh() {
    const bool busy = m_manager->isBusy();
    for (auto it = m_rows.begin(); it != m_rows.end(); ++it) {
        const FeatureInfo* f = m_manager->find(it.key());
        if (!f) continue;
        Row& row = it.value();
        const bool builtin = f->kind == "builtin";
        const bool installed = m_manager->isInstalled(f->id);
        const bool available = m_manager->isAvailable(f->id);
        const bool working = busy && m_manager->busyId() == f->id;
        if (!working) row.bar->hide();
        if (working) {
            // status text comes from stateChanged
        } else if (installed) {
            row.status->setText(builtin ? T("On") : T("Installed"));
        } else if (!available) {
            row.status->setText(T("Not available for this computer"));
        } else {
            row.status->setText(builtin ? T("Off") : QString());
        }
        row.action->setText(working ? T("Cancel") : builtin ? (installed ? T("Turn off") : T("Turn on")) : T("Install"));
        row.action->setVisible(working || builtin || (!installed && available));
        row.action->setEnabled(working || !busy);
        row.remove->setText(T("Remove"));
        row.remove->setVisible(!builtin && installed && !working);
        row.remove->setEnabled(!busy);
    }
}

void FeaturesDialog::onAction(const QString& id) {
    const FeatureInfo* f = m_manager->find(id);
    if (!f) return;
    if (m_manager->isBusy()) {
        if (m_manager->busyId() == id) m_manager->cancel();
        refresh();
        return;
    }
    if (f->kind == "builtin") {
        m_manager->setEnabled(id, !m_manager->isInstalled(id));
        return;
    }
    // Everything that will be downloaded, with its source, so nothing is fetched unseen.
    QStringList lines;
    qint64 total = 0;
    for (const QString& step : m_manager->installPlan(id)) {
        const FeatureInfo* s = m_manager->find(step);
        if (!s) continue;
        total += s->size;
        lines << QString("• <b>%1 %2</b> — %3, %4<br>&nbsp;&nbsp;%5")
                     .arg(s->name.toHtmlEscaped(), s->version.toHtmlEscaped(), s->author.toHtmlEscaped(),
                          T("License: %1").arg(s->license.toHtmlEscaped()), s->url.toHtmlEscaped());
    }
    QString text = T("UTAU-RT will download and install:") + "<br><br>" + lines.join("<br>") + "<br><br>" +
                   T("Total: %1").arg(sizeText(total));
    if (f->kind == "utau-plugin") {
        text += "<br><br>" + T("A plugin is a program that runs on your computer with your permissions when you "
                               "use it. Install only plugins you trust.");
    }
    QMessageBox box(QMessageBox::Question, T("Install %1").arg(f->name), text, QMessageBox::Yes | QMessageBox::No, this);
    box.setTextFormat(Qt::RichText);
    if (box.exec() != QMessageBox::Yes) return;
    m_manager->install(id);
    refresh();
}

void FeaturesDialog::onRemove(const QString& id) {
    const FeatureInfo* f = m_manager->find(id);
    if (!f) return;
    if (QMessageBox::question(this, T("Remove %1").arg(f->name), T("Remove %1 from this computer?").arg(f->name)) !=
        QMessageBox::Yes) {
        return;
    }
    QString error;
    if (!m_manager->uninstall(id, error)) QMessageBox::warning(this, T("Features"), error);
    refresh();
}

} // namespace utau::ui
