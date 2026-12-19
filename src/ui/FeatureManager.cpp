// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/FeatureManager.hpp"
#include "ui/Translator.hpp"
#include "core/Archive.hpp"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPointer>
#include <QSaveFile>
#include <QSettings>
#include <QStandardPaths>
#include <QSysInfo>
#include <QThread>

namespace utau::ui {
namespace {

QString dataRoot() {
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
}

/// Catalog key of this machine's download: "aarch64", "x86_64"... on Linux, "macos-aarch64"... on macOS.
QString platformKey() {
    QString a = QSysInfo::currentCpuArchitecture();
    if (a == "arm64") a = QStringLiteral("aarch64");
#ifdef Q_OS_MACOS
    a.prepend("macos-");
#endif
    return a;
}

const char* kManifest = ".utau-rt-feature.json";

} // namespace

FeatureManager::FeatureManager(QObject* parent) : QObject(parent), m_net(new QNetworkAccessManager(this)) {
    loadCatalog();
}

FeatureManager::~FeatureManager() {
    cancel();
}

void FeatureManager::loadCatalog() {
    QFile f(":/features/catalog.json");
    if (!f.open(QIODevice::ReadOnly)) return;
    const QJsonArray list = QJsonDocument::fromJson(f.readAll()).object().value("features").toArray();
    for (const QJsonValue& v : list) {
        const QJsonObject o = v.toObject();
        FeatureInfo info;
        info.id = o.value("id").toString();
        info.kind = o.value("kind").toString();
        info.name = o.value("name").toString();
        info.version = o.value("version").toString();
        info.description = o.value("description").toString();
        info.author = o.value("author").toString();
        info.license = o.value("license").toString();
        info.homepage = o.value("homepage").toString();
        info.requirement = o.value("requirement").toString();
        info.library = o.value("library").toString();
        for (const QJsonValue& r : o.value("requires").toArray()) info.dependencies << r.toString();
        const QJsonObject downloads = o.value("downloads").toObject();
        QJsonObject d = downloads.value(platformKey()).toObject();
        if (d.isEmpty()) d = downloads.value("any").toObject();
        info.url = d.value("url").toString();
        info.sha256 = d.value("sha256").toString().toLower();
        info.size = static_cast<qint64>(d.value("size").toDouble());
        info.strip = d.value("strip").toInt();
        if (d.contains("library")) info.library = d.value("library").toString(); // named differently per system
        // Only https sources with a pinned hash are ever downloaded.
        if (!info.url.startsWith("https://") || info.sha256.size() != 64) info.url.clear();
        if (!info.id.isEmpty() && !info.id.contains('/') && !info.id.contains("..")) m_features << info;
    }
}

const FeatureInfo* FeatureManager::find(const QString& id) const {
    for (const auto& f : m_features) {
        if (f.id == id) return &f;
    }
    return nullptr;
}

QString FeatureManager::installDir(const QString& id) const {
    const FeatureInfo* f = find(id);
    if (f && f->kind == "utau-plugin") return dataRoot() + "/plugins/" + id; // found by the Plugins menu
    return dataRoot() + "/features/" + id;
}

bool FeatureManager::isInstalled(const QString& id) const {
    const FeatureInfo* f = find(id);
    if (!f) return false;
    if (f->kind == "builtin") return QSettings().value("features/" + id + "/enabled", false).toBool();
    // A runtime library built for another system does not count as installed.
    if (!f->library.isEmpty() && !QFile::exists(installDir(id) + "/" + f->library)) return false;
    return QFile::exists(installDir(id) + "/" + kManifest);
}

bool FeatureManager::isAvailable(const QString& id) const {
    const FeatureInfo* f = find(id);
    if (!f) return false;
    if (f->kind == "builtin") return true;
    if (f->url.isEmpty()) return false;
    for (const QString& dep : f->dependencies) {
        if (!isAvailable(dep)) return false;
    }
    return true;
}

QStringList FeatureManager::installPlan(const QString& id) const {
    QStringList plan;
    const FeatureInfo* f = find(id);
    if (!f) return plan;
    for (const QString& dep : f->dependencies) {
        if (isInstalled(dep)) continue;
        for (const QString& sub : installPlan(dep)) {
            if (!plan.contains(sub)) plan << sub;
        }
    }
    if (!isInstalled(id)) plan << id;
    return plan;
}

void FeatureManager::setEnabled(const QString& id, bool on) {
    QSettings().setValue("features/" + id + "/enabled", on);
    emit changed();
}

void FeatureManager::install(const QString& id) {
    if (isBusy()) return;
    const FeatureInfo* f = find(id);
    if (!f) return;
    if (f->kind == "builtin") {
        setEnabled(id, true);
        emit finished(id, true, QString());
        return;
    }
    m_target = id;
    m_queue = installPlan(id);
    startNext();
}

void FeatureManager::cancel() {
    m_queue.clear();
    if (m_reply) {
        QNetworkReply* r = m_reply;
        m_reply = nullptr;
        r->abort();
        r->deleteLater();
    }
    if (m_file) {
        m_file->remove();
        m_file.reset();
    }
}

void FeatureManager::startNext() {
    if (m_queue.isEmpty()) {
        const QString target = m_target;
        m_target.clear();
        emit changed();
        emit finished(target, true, QString());
        return;
    }
    m_current = m_queue.takeFirst();
    const FeatureInfo* f = find(m_current);
    if (!f || f->url.isEmpty()) {
        fail(T("No download for this computer."));
        return;
    }
    QDir().mkpath(dataRoot() + "/features/.downloads");
    m_file = std::make_unique<QFile>(dataRoot() + "/features/.downloads/" + m_current + ".part");
    if (!m_file->open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        fail(T("Cannot write the download."));
        return;
    }
    m_received = 0;

    QNetworkRequest req{QUrl(f->url)};
    req.setHeader(QNetworkRequest::UserAgentHeader, "UTAU-RT");
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    req.setTransferTimeout(60000);
    m_reply = m_net->get(req);
    emit stateChanged(m_target, T("Downloading %1...").arg(f->name));

    const qint64 limit = f->size > 0 ? f->size + f->size / 10 + (1 << 20) : (qint64(1) << 31);
    connect(m_reply, &QNetworkReply::readyRead, this, [this, limit]() {
        if (!m_reply || !m_file) return;
        const QByteArray chunk = m_reply->readAll();
        m_received += chunk.size();
        if (m_received > limit) { // more than the catalog announced: stop rather than fill the disk
            fail(T("The download is larger than expected."));
            return;
        }
        m_file->write(chunk);
    });
    connect(m_reply, &QNetworkReply::downloadProgress, this, [this](qint64 got, qint64 total) {
        const FeatureInfo* cur = find(m_current);
        emit progress(m_target, got, total > 0 ? total : (cur ? cur->size : 0));
    });
    connect(m_reply, &QNetworkReply::finished, this, &FeatureManager::onDownloadFinished);
}

void FeatureManager::onDownloadFinished() {
    QNetworkReply* reply = m_reply;
    if (!reply) return; // cancelled
    m_reply = nullptr;
    reply->deleteLater();
    if (!m_file) return;
    if (reply->error() != QNetworkReply::NoError) {
        fail(T("Download failed: %1").arg(reply->errorString()));
        return;
    }
    m_file->write(reply->readAll());
    m_file->close();
    const FeatureInfo* f = find(m_current);
    QFile check(m_file->fileName());
    QCryptographicHash fileHash(QCryptographicHash::Sha256);
    if (check.open(QIODevice::ReadOnly)) fileHash.addData(&check);
    const QString fileDigest = QString::fromLatin1(fileHash.result().toHex());
    if (!f || fileDigest != f->sha256) {
        fail(T("The download does not match the expected checksum, so it was discarded."));
        return;
    }
    const QString archive = m_file->fileName();
    m_file.reset();
    unpack(*f, archive);
}

void FeatureManager::unpack(const FeatureInfo& f, const QString& archive) {
    emit stateChanged(m_target, T("Installing %1...").arg(f.name));
    const QString dest = installDir(f.id);
    const QString staging = dest + ".partial";
    QDir(staging).removeRecursively();
    QDir().mkpath(staging);
    const FeatureInfo info = f;
    auto error = std::make_shared<std::string>();
    auto ok = std::make_shared<bool>(false);
    QThread* worker = QThread::create([archive, staging, info, error, ok]() {
        *ok = core::extractArchive(archive.toStdString(), staging.toStdString(), *error, info.strip);
    });
    QPointer<FeatureManager> self(this);
    connect(worker, &QThread::finished, this, [self, worker, archive, staging, dest, info, error, ok]() {
        worker->deleteLater();
        QFile::remove(archive);
        if (!self) return;
        if (!*ok) {
            QDir(staging).removeRecursively();
            self->fail(T("Could not unpack: %1").arg(QString::fromStdString(*error)));
            return;
        }
        QSaveFile manifest(staging + "/" + kManifest);
        if (manifest.open(QIODevice::WriteOnly)) {
            QJsonObject o{{"id", info.id}, {"version", info.version}, {"sha256", info.sha256}, {"source", info.url}};
            manifest.write(QJsonDocument(o).toJson());
            manifest.commit();
        }
        QDir(dest).removeRecursively();
        if (!QDir().rename(staging, dest)) {
            QDir(staging).removeRecursively();
            self->fail(T("Could not finish the installation."));
            return;
        }
        self->startNext();
    });
    worker->start();
}

void FeatureManager::fail(const QString& message) {
    const QString target = m_target;
    m_queue.clear();
    if (m_reply) {
        QNetworkReply* r = m_reply;
        m_reply = nullptr;
        r->abort();
        r->deleteLater();
    }
    if (m_file) {
        m_file->remove();
        m_file.reset();
    }
    m_target.clear();
    emit changed();
    emit finished(target, false, message);
}

bool FeatureManager::uninstall(const QString& id, QString& error) {
    const FeatureInfo* f = find(id);
    if (!f) return false;
    if (f->kind == "builtin") {
        setEnabled(id, false);
        return true;
    }
    // Keep libraries that another installed feature still needs.
    for (const auto& other : m_features) {
        if (other.id != id && other.dependencies.contains(id) && isInstalled(other.id)) {
            error = T("%1 is still needed by %2.").arg(f->name, other.name);
            return false;
        }
    }
    const QString dir = installDir(id);
    if (!QFile::exists(dir + "/" + kManifest)) {
        error = T("Not installed by UTAU-RT.");
        return false;
    }
    if (!QDir(dir).removeRecursively()) {
        error = T("Could not remove %1.").arg(dir);
        return false;
    }
    emit changed();
    return true;
}

} // namespace utau::ui
