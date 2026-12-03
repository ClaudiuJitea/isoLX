/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "Theme.h"

#include <QApplication>
#include <QComboBox>
#include <QFile>
#include <QHash>
#include <QMenu>
#include <QPalette>
#include <QPixmap>
#include <QProxyStyle>
#include <QStyleFactory>
#include <QStyledItemDelegate>

namespace isolx::theme {

namespace {

class Style : public QProxyStyle {
public:
	Style() : QProxyStyle(QStyleFactory::create(QStringLiteral("Fusion"))) {}

	int styleHint(StyleHint hint, const QStyleOption* opt, const QWidget* w, QStyleHintReturn* ret) const override
	{
		switch (hint) {
		case SH_DialogButtonBox_ButtonsHaveIcons:   // no system icons on OK, Cancel...
			return 0;
		case SH_ComboBox_Popup:                     // a list under the box, not a menu over it
			return 0;
		case SH_ToolTip_WakeUpDelay:
			return 500;
		default:
			return QProxyStyle::styleHint(hint, opt, w, ret);
		}
	}

	// Message box icons in the isoLX line style
	QIcon standardIcon(StandardPixmap sp, const QStyleOption* opt, const QWidget* w) const override
	{
		switch (sp) {
		case SP_MessageBoxWarning:
			return icon("alert", kWarning);
		case SP_MessageBoxCritical:
			return icon("x-circle", kError);
		case SP_MessageBoxInformation:
			return icon("info", kAccent);
		case SP_MessageBoxQuestion:
			return icon("help-circle", kAccent);
		default:
			return QProxyStyle::standardIcon(sp, opt, w);
		}
	}

	void polish(QWidget* w) override
	{
		QProxyStyle::polish(w);
		// Menus with rounded corners need a transparent window behind them
		if (auto* m = qobject_cast<QMenu*>(w)) {
			m->setAttribute(Qt::WA_TranslucentBackground);
			m->setWindowFlags(m->windowFlags() | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint);
		}
		// The style sheet styles combo box items only with a styled delegate
		if (auto* c = qobject_cast<QComboBox*>(w)) {
			if (!qobject_cast<QStyledItemDelegate*>(c->itemDelegate()))
				c->setItemDelegate(new QStyledItemDelegate(c));
		}
	}
	using QProxyStyle::polish;
};

QPalette darkPalette()
{
	QPalette p;
	auto set = [&p](QPalette::ColorRole r, const QColor& c, const QColor& disabled = QColor()) {
		p.setColor(QPalette::All, r, c);
		if (disabled.isValid())
			p.setColor(QPalette::Disabled, r, disabled);
	};
	set(QPalette::Window, kWindow);
	set(QPalette::WindowText, kText, kTextDisabled);
	set(QPalette::Base, kSurface);
	set(QPalette::AlternateBase, QColor(0x28, 0x28, 0x28));
	set(QPalette::Text, kText, kTextDisabled);
	set(QPalette::PlaceholderText, kTextMuted);
	set(QPalette::Button, QColor(0x35, 0x35, 0x35));
	set(QPalette::ButtonText, kText, kTextDisabled);
	set(QPalette::BrightText, Qt::white);
	set(QPalette::Highlight, kAccent, QColor(0x3f, 0x3f, 0x3f));
	set(QPalette::HighlightedText, Qt::white);
	set(QPalette::ToolTipBase, QColor(0x35, 0x35, 0x35));
	set(QPalette::ToolTipText, kText);
	set(QPalette::Link, kAccent.lighter(115));
	set(QPalette::Light, QColor(0x46, 0x46, 0x46));
	set(QPalette::Midlight, QColor(0x3c, 0x3c, 0x3c));
	set(QPalette::Mid, kBorder);
	set(QPalette::Dark, QColor(0x1d, 0x1d, 0x1d));
	set(QPalette::Shadow, Qt::black);
	return p;
}

// Colours: window #232323, surface #2e2e2e, hover #363636, border #3f3f3f,
// text #efefef, muted #9f9f9f, disabled #686868, accent #e95420
const char* kStyleSheet = R"(
* { outline: 0; }
QWidget { color: #efefef; }
QMainWindow, QDialog { background: #232323; }
QToolTip { background: #353535; color: #efefef; border: 1px solid #494949; padding: 5px 8px; }

QLabel#fieldLabel { color: #b8b8b8; }
QLabel#sectionTitle { color: #9f9f9f; }
QFrame#sectionLine { background: #353535; border: none; max-height: 1px; min-height: 1px; }
QLabel:disabled { color: #686868; }

/* Inputs */
QComboBox, QLineEdit, QSpinBox, QPlainTextEdit, QTextEdit, QTextBrowser, QListView, QTreeView, QTableView {
	background: #2e2e2e; border: 1px solid #3f3f3f; border-radius: 8px;
	selection-background-color: #e95420; selection-color: #ffffff;
}
QComboBox, QLineEdit, QSpinBox { padding: 5px 10px; min-height: 20px; }
QComboBox:hover, QLineEdit:hover, QSpinBox:hover { border-color: #525252; background: #313131; }
QLineEdit:focus, QSpinBox:focus { border-color: #e95420; }
QComboBox:focus { border-color: #676767; }
QComboBox:on { border-color: #e95420; }
QComboBox:disabled, QLineEdit:disabled, QSpinBox:disabled {
	background: #282828; border-color: #353535; color: #686868;
}
QComboBox::drop-down { border: none; width: 26px; subcontrol-origin: padding; subcontrol-position: center right; }
QComboBox::down-arrow { image: url(:/icons/ui/qss-arrow.svg); width: 14px; height: 14px; }
QComboBox::down-arrow:disabled { image: url(:/icons/ui/qss-arrow-disabled.svg); }
QComboBox QAbstractItemView {
	background: #2a2a2a; border: 1px solid #444444; border-radius: 0; padding: 4px;
	selection-background-color: #3a3a3a; selection-color: #ffffff;
}
QComboBox QAbstractItemView::item { min-height: 26px; padding: 0 8px; border-radius: 6px; }
QComboBox QAbstractItemView::item:selected, QComboBox QAbstractItemView::item:hover { background: #3a3a3a; }

/* Buttons */
QPushButton {
	background: #353535; border: 1px solid #444444; border-radius: 10px;
	padding: 6px 18px; min-height: 18px; font-weight: 600;
}
QPushButton:hover { background: #3e3e3e; border-color: #525252; }
QPushButton:pressed { background: #303030; }
QPushButton:focus { border-color: #676767; }
QPushButton:disabled { background: #2a2a2a; border-color: #353535; color: #686868; }
QPushButton:default, QPushButton#primary { background: #e95420; border-color: #e95420; color: #ffffff; }
QPushButton:default:hover, QPushButton#primary:hover { background: #ed6a3e; border-color: #ed6a3e; }
QPushButton:default:pressed, QPushButton#primary:pressed { background: #d1481b; }
QPushButton:default:disabled, QPushButton#primary:disabled { background: #4a2e24; border-color: #4a2e24; color: #9a7a6e; }

QToolButton { background: transparent; border: 1px solid transparent; border-radius: 8px; padding: 4px; }
QToolButton:hover { background: #363636; }
QToolButton:pressed, QToolButton:checked:pressed { background: #303030; }
QToolButton::menu-indicator { image: none; width: 0; }
QToolButton#iconButton { border: 1px solid #3f3f3f; background: #2e2e2e; padding: 6px; }
QToolButton#iconButton:hover { border-color: #525252; background: #363636; }
QToolButton#iconButton:disabled { border-color: #353535; background: #282828; }
QToolButton#disclosure { color: #9f9f9f; border: none; padding: 3px 6px 3px 0; margin-left: -5px; }
QToolButton#disclosure:hover { color: #efefef; background: transparent; }
QToolButton#disclosure:checked { background: transparent; }

/* Check boxes and radio buttons */
QCheckBox, QRadioButton { spacing: 8px; padding: 2px 0; }
QCheckBox:disabled, QRadioButton:disabled { color: #686868; }
QCheckBox::indicator, QRadioButton::indicator {
	width: 16px; height: 16px; background: #2e2e2e; border: 1px solid #545454;
}
QCheckBox::indicator { border-radius: 5px; }
QRadioButton::indicator { border-radius: 9px; }
QCheckBox::indicator:hover, QRadioButton::indicator:hover { border-color: #6f6f6f; }
QCheckBox::indicator:checked { background: #e95420; border-color: #e95420; image: url(:/icons/ui/qss-check.svg); }
QRadioButton::indicator:checked { background: #ffffff; border: 5px solid #e95420; width: 8px; height: 8px; }
QCheckBox::indicator:disabled, QRadioButton::indicator:disabled { background: #282828; border-color: #3a3a3a; }
QCheckBox::indicator:checked:disabled { background: #5a3326; border-color: #5a3326; }

/* Slider */
QSlider::groove:horizontal { height: 4px; background: #3f3f3f; border-radius: 2px; }
QSlider::sub-page:horizontal { background: #e95420; border-radius: 2px; }
QSlider::handle:horizontal {
	width: 16px; height: 16px; margin: -6px 0; border-radius: 8px; background: #efefef; border: none;
}
QSlider::handle:horizontal:hover { background: #ffffff; }
QSlider::sub-page:horizontal:disabled { background: #3f3f3f; }
QSlider::handle:horizontal:disabled { background: #545454; }

/* Progress */
QProgressBar {
	background: #2e2e2e; border: 1px solid #3f3f3f; border-radius: 8px;
	text-align: center; color: #efefef; font-weight: 600; min-height: 30px;
}
QProgressBar::chunk { background: #e95420; border-radius: 7px; margin: 0; }

/* Menus, as in modern desktop apps: rounded, roomy, no icons */
QMenu {
	background: #2a2a2a; border: 1px solid #444444; border-radius: 10px; padding: 6px;
}
QMenu::item { padding: 6px 28px 6px 28px; border-radius: 6px; color: #efefef; background: transparent; }
QMenu::item:selected { background: #3a3a3a; }
QMenu::item:disabled { color: #686868; }
QMenu::indicator { width: 14px; height: 14px; left: 8px; }
QMenu::indicator:checked { image: url(:/icons/ui/qss-menu-check.svg); }
QMenu::separator { height: 1px; background: #3f3f3f; margin: 6px 8px; }

/* Group boxes (dialogs) */
QGroupBox {
	border: 1px solid #383838; border-radius: 10px; margin-top: 20px; padding: 8px 10px 8px 10px;
	background: #272727;
}
QGroupBox::title {
	subcontrol-origin: margin; subcontrol-position: top left; left: 2px; padding: 0 0 4px 0;
	color: #9f9f9f; font-weight: 600;
}

/* Scroll bars */
QScrollBar:vertical { background: transparent; width: 10px; margin: 2px; }
QScrollBar:horizontal { background: transparent; height: 10px; margin: 2px; }
QScrollBar::handle { background: #464646; border-radius: 3px; }
QScrollBar::handle:vertical { min-height: 24px; }
QScrollBar::handle:horizontal { min-width: 24px; }
QScrollBar::handle:hover { background: #575757; }
QScrollBar::add-line, QScrollBar::sub-line { width: 0; height: 0; }
QScrollBar::add-page, QScrollBar::sub-page { background: transparent; }

QStatusBar { background: #1f1f1f; border-top: 1px solid #313131; color: #9f9f9f; }
QStatusBar QLabel { color: #9f9f9f; padding: 2px 6px; }
QStatusBar::item { border: none; }

QDialogButtonBox QPushButton { min-width: 72px; }
QMessageBox QLabel { color: #efefef; }
)";

QPixmap render(const QByteArray& svg, const QColor& color, int size)
{
	QByteArray s = svg;
	s.replace("currentColor", color.name().toLatin1());
	s.replace("width=\"24\" height=\"24\"", QByteArray("width=\"") + QByteArray::number(size) + "\" height=\"" +
	          QByteArray::number(size) + "\"");
	QPixmap p;
	p.loadFromData(s, "SVG");
	return p;
}

}  // namespace

void apply(QApplication& app)
{
	QApplication::setStyle(new Style);
	QApplication::setPalette(darkPalette());
	QApplication::setAttribute(Qt::AA_DontShowIconsInMenus);
	app.setStyleSheet(QString::fromLatin1(kStyleSheet));
}

QIcon icon(const QString& name, const QColor& color)
{
	static QHash<QString, QIcon> cache;
	const QString key = name + color.name();
	auto it = cache.constFind(key);
	if (it != cache.cend())
		return *it;
	QFile f(QStringLiteral(":/icons/ui/%1.svg").arg(name));
	if (!f.open(QIODevice::ReadOnly))
		return {};
	const QByteArray svg = f.readAll();
	QIcon ic;
	const QColor normal = color.isValid() ? color : QColor(0xc8, 0xc8, 0xc8);
	const QColor active = color.isValid() ? color.lighter(120) : QColor(Qt::white);
	for (int size : { 16, 18, 20, 24, 32, 36, 40, 48, 64 }) {
		ic.addPixmap(render(svg, normal, size), QIcon::Normal);
		ic.addPixmap(render(svg, active, size), QIcon::Active);
		ic.addPixmap(render(svg, active, size), QIcon::Selected);
		ic.addPixmap(render(svg, kTextDisabled, size), QIcon::Disabled);
	}
	cache.insert(key, ic);
	return ic;
}

QIcon appIcon()
{
	QIcon i;
	for (int size : { 32, 64, 128, 256 })
		i.addFile(QStringLiteral(":/icons/hicolor/isolx-%1.png").arg(size), QSize(size, size));
	return i;
}

}  // namespace isolx::theme
