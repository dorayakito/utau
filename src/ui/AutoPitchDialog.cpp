// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/AutoPitchDialog.hpp"
#include "ui/Translator.hpp"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGridLayout>
#include <QLabel>
#include <QPushButton>
#include <QSettings>
#include <QSignalBlocker>
#include <QSlider>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <iterator>

namespace utau::ui {
namespace {

constexpr int kNoLimit = 405; ///< Last step of the limit slider: off
constexpr int kCustomPreset = -1;

struct Preset {
    const char* name;
    core::autopitch::Shape shape;
};

const Preset kPresets[] = {
    {"Subtle", {1.0, 0.25, 0.40, 0.40, 0.40, 25.0, 60.0}},
    {"Natural", {1.0, 0.45, 0.65, 0.70, 0.60, 12.0, 120.0}},
    {"Expressive", {1.0, 0.80, 1.20, 1.50, 1.00, 0.0, 250.0}},
    {"Model original", {1.0, 1.0, 1.0, 1.0, 1.0, 0.0, 0.0}},
};
constexpr int kDefaultPreset = 1;

int pct(double v) { return static_cast<int>(std::lround(v * 100.0)); }

} // namespace

AutoPitchDialog::AutoPitchDialog(int selectedCount, QWidget* parent) : QDialog(parent) {
    setWindowTitle(T("AutoPitch"));
    auto* root = new QVBoxLayout(this);
    auto* intro = new QLabel(T("Adjust the curve before applying it. The piano roll shows the result as you go."), this);
    intro->setWordWrap(true);
    root->addWidget(intro);

    auto* form = new QFormLayout();
    m_scope = new QComboBox(this);
    m_scope->addItem(T("Whole layer"), false);
    if (selectedCount > 0) m_scope->addItem(T("Selected notes (%1)").arg(selectedCount), true);
    // The piano roll always keeps one note selected, so a single one is not taken as a choice.
    m_scope->setCurrentIndex(selectedCount > 1 ? 1 : 0);
    form->addRow(T("Apply to:"), m_scope);
    m_preset = new QComboBox(this);
    for (int i = 0; i < static_cast<int>(std::size(kPresets)); ++i) m_preset->addItem(T(kPresets[i].name), i);
    m_preset->addItem(T("Custom"), kCustomPreset);
    form->addRow(T("Style:"), m_preset);
    root->addLayout(form);

    auto* grid = new QGridLayout();
    grid->setColumnStretch(1, 1);
    const auto percent = [](int v) { return QString("%1%").arg(v); };
    m_amount = addSlider(grid, T("Overall amount:"), T("Scales the whole curve."), 0, 150, percent);
    m_phraseStart = addSlider(grid, T("Phrase start:"), T("The rise into the first note after a silence."), 0, 150, percent);
    m_transitions = addSlider(grid, T("Transitions:"), T("Dips and overshoots where one note changes to the next."), 0, 150, percent);
    m_sustain = addSlider(grid, T("Sustain:"), T("Movement in the middle of held notes."), 0, 150, percent);
    m_phraseEnd = addSlider(grid, T("Phrase end:"), T("The fall of the last note before a silence."), 0, 150, percent);
    m_smooth = addSlider(grid, T("Smoothing:"), T("Rounds off fast changes."), 0, 80,
                         [](int v) { return v == 0 ? T("Off") : QString("%1 ms").arg(v); });
    m_limit = addSlider(grid, T("Maximum deviation:"), T("Compresses whatever strays further than this from the note."), 20,
                        kNoLimit, [](int v) { return v >= kNoLimit ? T("Off") : QString("±%1 ct").arg(v); });
    root->addLayout(grid);

    auto* box = new QDialogButtonBox(this);
    m_listen = box->addButton(T("Listen"), QDialogButtonBox::ActionRole);
    m_listen->setAutoDefault(false);
    auto* apply = box->addButton(T("Apply"), QDialogButtonBox::AcceptRole);
    apply->setDefault(true);
    box->addButton(T("Cancel"), QDialogButtonBox::RejectRole);
    root->addWidget(box);
    setMinimumWidth(440);

    QSettings qs("utau-rt", "utau-rt");
    core::autopitch::Shape s = kPresets[kDefaultPreset].shape;
    const auto read = [&](const char* key, double& v, double lo, double hi) {
        const double x = qs.value(QString("autopitch/") + key, v).toDouble();
        if (std::isfinite(x)) v = std::clamp(x, lo, hi);
    };
    read("amount", s.amount, 0.0, 1.5);
    read("phraseStart", s.phraseStart, 0.0, 1.5);
    read("transitions", s.transitions, 0.0, 1.5);
    read("sustain", s.sustain, 0.0, 1.5);
    read("phraseEnd", s.phraseEnd, 0.0, 1.5);
    read("smoothMs", s.smoothMs, 0.0, 80.0);
    read("limitCents", s.limitCents, 0.0, 400.0);
    setShape(s);

    connect(m_scope, &QComboBox::currentIndexChanged, this, &AutoPitchDialog::shapeChanged);
    connect(m_preset, &QComboBox::currentIndexChanged, this, [this]() {
        const int i = m_preset->currentData().toInt();
        if (i == kCustomPreset) return;
        setShape(kPresets[i].shape);
        emit shapeChanged();
    });
    connect(m_listen, &QPushButton::clicked, this, &AutoPitchDialog::listenClicked);
    connect(box, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(box, &QDialogButtonBox::rejected, this, &QDialog::reject);
}

QSlider* AutoPitchDialog::addSlider(QGridLayout* grid, const QString& label, const QString& tip, int min, int max,
                                    const std::function<QString(int)>& format) {
    const int row = grid->rowCount();
    auto* name = new QLabel(label, this);
    auto* slider = new QSlider(Qt::Horizontal, this);
    auto* value = new QLabel(this);
    name->setToolTip(tip);
    slider->setToolTip(tip);
    slider->setAccessibleName(label);
    slider->setRange(min, max);
    slider->setPageStep(10);
    value->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    value->setMinimumWidth(value->fontMetrics().horizontalAdvance("±400 ct") + 4);
    value->setText(format(slider->value()));
    grid->addWidget(name, row, 0);
    grid->addWidget(slider, row, 1);
    grid->addWidget(value, row, 2);
    connect(slider, &QSlider::valueChanged, this, [this, value, format](int v) {
        value->setText(format(v));
        onEdited();
    });
    return slider;
}

core::autopitch::Shape AutoPitchDialog::shape() const {
    core::autopitch::Shape s;
    s.amount = m_amount->value() / 100.0;
    s.phraseStart = m_phraseStart->value() / 100.0;
    s.transitions = m_transitions->value() / 100.0;
    s.sustain = m_sustain->value() / 100.0;
    s.phraseEnd = m_phraseEnd->value() / 100.0;
    s.smoothMs = m_smooth->value();
    s.limitCents = m_limit->value() >= kNoLimit ? 0.0 : m_limit->value();
    return s;
}

bool AutoPitchDialog::onlySelected() const { return m_scope->currentData().toBool(); }

void AutoPitchDialog::setPlaying(bool playing) { m_listen->setText(playing ? T("Stop") : T("Listen")); }

void AutoPitchDialog::saveShape() const {
    const core::autopitch::Shape s = shape();
    QSettings qs("utau-rt", "utau-rt");
    qs.setValue("autopitch/amount", s.amount);
    qs.setValue("autopitch/phraseStart", s.phraseStart);
    qs.setValue("autopitch/transitions", s.transitions);
    qs.setValue("autopitch/sustain", s.sustain);
    qs.setValue("autopitch/phraseEnd", s.phraseEnd);
    qs.setValue("autopitch/smoothMs", s.smoothMs);
    qs.setValue("autopitch/limitCents", s.limitCents);
}

void AutoPitchDialog::setShape(const core::autopitch::Shape& s) {
    m_updating = true;
    m_amount->setValue(pct(s.amount));
    m_phraseStart->setValue(pct(s.phraseStart));
    m_transitions->setValue(pct(s.transitions));
    m_sustain->setValue(pct(s.sustain));
    m_phraseEnd->setValue(pct(s.phraseEnd));
    m_smooth->setValue(static_cast<int>(std::lround(s.smoothMs)));
    m_limit->setValue(s.limitCents <= 0.0 ? kNoLimit : static_cast<int>(std::lround(s.limitCents)));
    m_updating = false;
    syncPreset();
}

void AutoPitchDialog::onEdited() {
    if (m_updating) return;
    syncPreset();
    emit shapeChanged();
}

void AutoPitchDialog::syncPreset() {
    const core::autopitch::Shape now = shape();
    int match = kCustomPreset;
    for (int i = 0; i < static_cast<int>(std::size(kPresets)); ++i) {
        const auto& p = kPresets[i].shape;
        const auto same = [](double a, double b) { return std::abs(a - b) < 1e-6; };
        if (same(p.amount, now.amount) && same(p.phraseStart, now.phraseStart) && same(p.transitions, now.transitions) &&
            same(p.sustain, now.sustain) && same(p.phraseEnd, now.phraseEnd) && same(p.smoothMs, now.smoothMs) &&
            same(p.limitCents, now.limitCents)) {
            match = i;
        }
    }
    const QSignalBlocker block(m_preset);
    m_preset->setCurrentIndex(m_preset->findData(match));
}

} // namespace utau::ui
