#include "theme.hpp"

#include <QApplication>
#include <QPalette>
#include <QStyleFactory>

void applyDarkTheme(QApplication& app) {
    app.setStyle(QStyleFactory::create(QStringLiteral("Fusion")));

    QPalette pal;
    const QColor window(0x24, 0x24, 0x24);
    const QColor base(0x1C, 0x1C, 0x1C);
    const QColor text(0xE6, 0xE6, 0xE6);
    const QColor disabledText(0x7A, 0x7A, 0x7A);
    const QColor accent(0x2F, 0x8F, 0xD8);
    pal.setColor(QPalette::Window, window);
    pal.setColor(QPalette::WindowText, text);
    pal.setColor(QPalette::Base, base);
    pal.setColor(QPalette::AlternateBase, QColor(0x2A, 0x2A, 0x2A));
    pal.setColor(QPalette::ToolTipBase, QColor(0x10, 0x10, 0x10));
    pal.setColor(QPalette::ToolTipText, text);
    pal.setColor(QPalette::PlaceholderText, disabledText);
    pal.setColor(QPalette::Text, text);
    pal.setColor(QPalette::Button, QColor(0x33, 0x33, 0x33));
    pal.setColor(QPalette::ButtonText, text);
    pal.setColor(QPalette::BrightText, Qt::white);
    pal.setColor(QPalette::Highlight, accent);
    pal.setColor(QPalette::HighlightedText, Qt::white);
    pal.setColor(QPalette::Link, accent.lighter(130));
    pal.setColor(QPalette::Light, QColor(0x44, 0x44, 0x44));
    pal.setColor(QPalette::Midlight, QColor(0x3A, 0x3A, 0x3A));
    pal.setColor(QPalette::Mid, QColor(0x2C, 0x2C, 0x2C));
    pal.setColor(QPalette::Dark, QColor(0x18, 0x18, 0x18));
    pal.setColor(QPalette::Shadow, Qt::black);
    for (auto role : {QPalette::WindowText, QPalette::Text, QPalette::ButtonText}) {
        pal.setColor(QPalette::Disabled, role, disabledText);
    }
    pal.setColor(QPalette::Disabled, QPalette::Highlight, QColor(0x44, 0x44, 0x44));
    app.setPalette(pal);

    app.setStyleSheet(QStringLiteral(
        "QToolTip { color: #e6e6e6; background: #101010; border: 1px solid #3a3a3a; padding: 4px; }"
        "QPushButton { padding: 5px 12px; border-radius: 4px; background: #333; border: 1px solid #444; }"
        "QPushButton:hover { background: #3c3c3c; }"
        "QPushButton:disabled { color: #777; background: #2a2a2a; border-color: #333; }"
        "QPushButton#primary { background: #2f8fd8; border-color: #2f8fd8; color: white; font-weight: bold; }"
        "QPushButton#primary:hover { background: #3a9be6; }"
        "QPushButton#primary:disabled { background: #2a4a62; border-color: #2a4a62; color: #9ab; }"
        "QToolButton { border-radius: 4px; padding: 3px; }"
        "QToolButton:hover { background: #3a3a3a; }"
        "QStatusBar { background: #1a1a1a; color: #aaa; }"
        "QStatusBar QLabel { padding: 0 8px; color: #aaa; }"
        "QSplitter::handle { background: #2a2a2a; width: 3px; }"
        "QMenuBar { background: #202020; }"
        "QCheckBox::indicator { width: 14px; height: 14px; border: 1px solid #8a8a8a; border-radius: 3px;"
        " background: #2a2a2a; }"
        "QCheckBox::indicator:hover { border-color: #bbbbbb; }"
        "QCheckBox::indicator:checked { background: #2f8fd8; border-color: #5aaef0; }"));
}
