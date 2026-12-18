#pragma once

#include <QDialog>
#include <QString>
#include <QStringList>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLineEdit;

namespace utau::ui {

struct AppSettings {
    int resamplerMode = 0; // 0 = Tainah, 1 = Builtin TD-PSOLA, 2 = External
    QString externalResamplerPath;
    int wavtoolMode = 0;   // 0 = Builtin, 1 = External
    QString externalWavtoolPath;
    int f0Method = 2;      // 2 = DIO (fast), 1 = Harvest (accurate)
    double defaultTempo = 120.0;
    QString defaultFlags;
    bool auditionOnClick = true;
    bool followPlayhead = true;
    bool envelopeLink = true;
    QString singersDir;
    QString lastVoicebankDir;
    QStringList recentProjects;

    static AppSettings load();
    void save() const;
    void addRecentProject(const QString& path);
};

class SettingsDialog : public QDialog {
    Q_OBJECT

public:
    explicit SettingsDialog(const AppSettings& current, QWidget* parent = nullptr);
    AppSettings settings() const;

private:
    AppSettings m_base;

    QComboBox* m_resampCombo = nullptr;
    QLineEdit* m_resampPathEdit = nullptr;
    QComboBox* m_wtCombo = nullptr;
    QLineEdit* m_wtPathEdit = nullptr;
    QComboBox* m_f0Combo = nullptr;
    QDoubleSpinBox* m_defaultTempoSpin = nullptr;
    QLineEdit* m_defaultFlagsEdit = nullptr;
    QCheckBox* m_auditionCheck = nullptr;
    QLineEdit* m_singersDirEdit = nullptr;
};

} // namespace utau::ui
