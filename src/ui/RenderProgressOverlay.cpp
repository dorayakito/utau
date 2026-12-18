#include "ui/RenderProgressOverlay.hpp"

#include <QHBoxLayout>
#include <QLabel>
#include <QProgressBar>
#include <QToolButton>
#include <QVBoxLayout>

RenderProgressOverlay::RenderProgressOverlay(QWidget* parent) : QFrame(parent) {
    setObjectName("renderOverlay");
    setStyleSheet(
        "#renderOverlay { background: #F4F6F9; border: 1px solid #8A94A3; border-radius: 4px; }"
        "QLabel#alias { color: #1B1F24; font-size: 13px; font-weight: bold; }"
        "QProgressBar { border: 1px solid #8A94A3; border-radius: 2px; background: #FFFFFF;"
        "  height: 10px; max-height: 10px; }"
        "QProgressBar::chunk { background: #0A6FC2; }");

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(10, 6, 6, 8);
    root->setSpacing(4);

    auto* top = new QHBoxLayout();
    top->setContentsMargins(0, 0, 0, 0);
    m_alias = new QLabel(this);
    m_alias->setObjectName("alias");
    top->addWidget(m_alias, 1);

    auto* close = new QToolButton(this);
    close->setText(QStringLiteral("\u00D7"));
    close->setAutoRaise(true);
    close->setToolTip(QStringLiteral("Hide"));
    connect(close, &QToolButton::clicked, this, &QWidget::hide);
    top->addWidget(close, 0, Qt::AlignTop);
    root->addLayout(top);

    m_bar = new QProgressBar(this);
    m_bar->setTextVisible(false);
    m_bar->setFixedWidth(240);
    m_bar->setFixedHeight(10);
    root->addWidget(m_bar);

    setFixedWidth(260);
}

void RenderProgressOverlay::setProgress(const QString& alias, int done, int total) {
    m_alias->setText(alias);
    if (m_bar->maximum() != total) m_bar->setMaximum(total);
    m_bar->setValue(done);
    adjustSize();
}

void RenderProgressOverlay::placeAtTopCenter(QWidget* host, const QRect& area) {
    const QPoint topLeft = host->mapTo(parentWidget(), area.topLeft());
    move(topLeft.x() + (area.width() - width()) / 2, topLeft.y() + 10);
}
