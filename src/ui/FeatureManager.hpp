// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>

#include <memory>

class QFile;
class QNetworkAccessManager;
class QNetworkReply;

namespace utau::ui {

/// One entry of the Features catalog (resources/features/catalog.json).
struct FeatureInfo {
    QString id;
    QString kind;          ///< "builtin" (ships with the program, switched on here), "package", "utau-plugin"
    QString name;
    QString version;
    QString description;
    QString author;
    QString license;
    QString homepage;
    QString requirement;   ///< Extra requirement shown to the user (e.g. Wine)
    QString library;       ///< For runtime libraries: path of the .so / .dylib inside the install folder
    QStringList dependencies;
    // Download for this machine; empty url = not available here.
    QString url;
    QString sha256;
    qint64 size = 0;
    int strip = 0;
};

/// Installs optional features on demand so the base program stays small: downloads from the
/// official source named in the catalog, checks the SHA-256 the catalog pins, and unpacks into
/// the user's data folder. Built-in features are only switched on or off.
class FeatureManager : public QObject {
    Q_OBJECT
public:
    explicit FeatureManager(QObject* parent = nullptr);
    ~FeatureManager() override;

    const QList<FeatureInfo>& features() const { return m_features; }
    const FeatureInfo* find(const QString& id) const;

    bool isInstalled(const QString& id) const;  ///< Built-in: switched on. Others: unpacked.
    bool isAvailable(const QString& id) const;  ///< Has a download for this machine (or is built in)
    QString installDir(const QString& id) const;
    /// Not installed dependencies of `id` followed by `id` itself, in install order.
    QStringList installPlan(const QString& id) const;

    void setEnabled(const QString& id, bool on); ///< Built-in features
    void install(const QString& id);             ///< Asynchronous; see signals
    bool uninstall(const QString& id, QString& error);
    void cancel();
    bool isBusy() const { return !m_queue.isEmpty() || m_reply; }
    QString busyId() const { return m_target; }

signals:
    void progress(const QString& id, qint64 received, qint64 total);
    void stateChanged(const QString& id, const QString& status);
    void finished(const QString& id, bool ok, const QString& message);
    void changed(); ///< Something was installed, removed, switched on or off

private:
    void loadCatalog();
    void startNext();
    void onDownloadFinished();
    void unpack(const FeatureInfo& f, const QString& archive);
    void fail(const QString& message);

    QList<FeatureInfo> m_features;
    QNetworkAccessManager* m_net = nullptr;
    QNetworkReply* m_reply = nullptr;
    std::unique_ptr<QFile> m_file;
    qint64 m_received = 0;
    QStringList m_queue;
    QString m_current;
    QString m_target;
};

} // namespace utau::ui
