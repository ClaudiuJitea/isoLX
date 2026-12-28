/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "Theme.h"
#include "Desktop.h"

#include <QApplication>
#include <QComboBox>
#include <QFile>
#include <QHash>
#include <QIconEngine>
#include <QMenu>
#include <QPainter>
#include <QPalette>
#include <QPixmap>
#include <QPixmapCache>
#include <QProxyStyle>
#include <QStyleFactory>
#include <QStyleHints>
#include <QStyledItemDelegate>

namespace isolx::theme {

namespace {

// The colours of the style sheet: %name% is replaced by its dark or light value. Text has a
// contrast of at least 4.5:1 on every background it is used on (WCAG AA).
struct Token {
	const char* name;
	const char* dark;
	const char* light;
};

constexpr Token kTokens[] = {
	{ "window",          "#1f1f22", "#f6f6f7" },
	{ "footer",          "#19191b", "#ececee" },
	{ "surface",         "#29292d", "#ffffff" },
	{ "surfaceHover",    "#2e2e33", "#ffffff" },
	{ "surfaceDisabled", "#232326", "#f0f0f2" },
	{ "group",           "#242427", "#fbfbfc" },
	{ "popup",           "#29292d", "#ffffff" },
	{ "selection",       "#3b3b41", "#e6e6ea" },
	{ "textSelection",   "#55555e", "#c9c9d1" },
	{ "line",            "#333338", "#dcdce0" },
	{ "border",          "#45454d", "#bdbdc6" },
	{ "borderHover",     "#5b5b64", "#9a9aa5" },
	{ "borderDisabled",  "#313136", "#dcdce0" },
	{ "indicator",       "#6b6b74", "#85858f" },
	{ "text",            "#f4f4f5", "#1d1d20" },
	{ "label",           "#c4c4cb", "#44444c" },
	{ "muted",           "#a1a1aa", "#5b5b64" },
	{ "disabled",        "#6b6b74", "#97979f" },
	{ "button",          "#323237", "#ffffff" },
	{ "buttonHover",     "#3b3b41", "#f0f0f2" },
	{ "buttonPressed",   "#2a2a2e", "#e6e6ea" },
	{ "focus",           "#c4c4cb", "#44444c" },
	{ "accent",          "#c8431a", "#c8431a" },
	{ "accentHover",     "#d1481b", "#b83c16" },
	{ "accentPressed",   "#b03a15", "#a33412" },
	{ "accentDisabled",  "#5c3526", "#e3b3a3" },
	{ "progress",        "#9c3a1a", "#f3bba6" },
	{ "scroll",          "#4a4a52", "#c4c4cb" },
	{ "scrollHover",     "#5f5f69", "#a1a1aa" },
	{ "handle",          "#f4f4f5", "#ffffff" },
	{ "warning",         "#f0a92e", "#8f5a00" },
	{ "error",           "#f0716e", "#b3261e" },
	{ "success",         "#5cb87a", "#1e7a3e" },
	{ "variant",         "dark",    "light" },  // of the qss-*.svg images
};

bool g_dark = true;
Mode g_mode = Mode::System;

QColor color(const char* name)
{
	for (const Token& t : kTokens)
		if (qstrcmp(t.name, name) == 0)
			return QColor(QLatin1String(g_dark ? t.dark : t.light));
	Q_ASSERT(false);
	return {};
}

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
			return icon("alert", Tone::Warning);
		case SP_MessageBoxCritical:
			return icon("x-circle", Tone::Error);
		case SP_MessageBoxInformation:
			return icon("info");
		case SP_MessageBoxQuestion:
			return icon("help-circle");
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
			// Changing the flags hides the window: only once, not when the theme changes
			const Qt::WindowFlags flags = m->windowFlags() | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint;
			if (m->windowFlags() != flags)
				m->setWindowFlags(flags);
		}
		// The style sheet styles combo box items only with a styled delegate
		if (auto* c = qobject_cast<QComboBox*>(w)) {
			if (!qobject_cast<QStyledItemDelegate*>(c->itemDelegate()))
				c->setItemDelegate(new QStyledItemDelegate(c));
		}
	}
	using QProxyStyle::polish;
};

QPalette makePalette()
{
	QPalette p;
	auto set = [&p](QPalette::ColorRole r, const QColor& c, const QColor& disabled = QColor()) {
		p.setColor(QPalette::All, r, c);
		if (disabled.isValid())
			p.setColor(QPalette::Disabled, r, disabled);
	};
	const QColor text = color("text"), dim = color("disabled");
	set(QPalette::Window, color("window"));
	set(QPalette::WindowText, text, dim);
	set(QPalette::Base, color("surface"));
	set(QPalette::AlternateBase, color("group"));
	set(QPalette::Text, text, dim);
	set(QPalette::PlaceholderText, color("muted"));
	set(QPalette::Button, color("button"));
	set(QPalette::ButtonText, text, dim);
	set(QPalette::BrightText, Qt::white);
	set(QPalette::Highlight, color("textSelection"), color("borderDisabled"));
	set(QPalette::HighlightedText, text, dim);
	set(QPalette::ToolTipBase, color("popup"));
	set(QPalette::ToolTipText, text);
	set(QPalette::Link, g_dark ? QColor(0xf2, 0x8b, 0x66) : QColor(0xb8, 0x3c, 0x16));
	set(QPalette::Light, color("buttonHover"));
	set(QPalette::Midlight, color("selection"));
	set(QPalette::Mid, color("border"));
	set(QPalette::Dark, color("footer"));
	set(QPalette::Shadow, Qt::black);
#if QT_VERSION >= QT_VERSION_CHECK(6, 6, 0)
	set(QPalette::Accent, color("accent"));
#endif
	return p;
}

const char* kStyleSheet = R"(
* { outline: 0; }
QWidget { color: %text%; }
QMainWindow, QDialog, QScrollArea, QWidget#form { background: %window%; }
QScrollArea { border: none; }
QToolTip { background: %popup%; color: %text%; border: 1px solid %border%; padding: 5px 8px; }

QLabel#fieldLabel { color: %label%; }
QLabel#sectionTitle, QLabel#hint { color: %muted%; }
QFrame#sectionLine { background: %line%; border: none; max-height: 1px; min-height: 1px; }
QLabel:disabled { color: %disabled%; }
QLabel[tone="success"] { color: %success%; }
QLabel[tone="warning"] { color: %warning%; }
QLabel[tone="error"] { color: %error%; }

/* Inputs */
QComboBox, QLineEdit, QSpinBox, QPlainTextEdit, QTextEdit, QTextBrowser, QListView, QTreeView, QTableView {
	background: %surface%; border: 1px solid %border%; border-radius: 8px;
	selection-background-color: %textSelection%; selection-color: %text%;
}
QComboBox, QLineEdit, QSpinBox { padding: 5px 10px; min-height: 20px; }
QComboBox:hover, QLineEdit:hover, QSpinBox:hover { border-color: %borderHover%; background: %surfaceHover%; }
QComboBox:focus, QLineEdit:focus, QSpinBox:focus, QComboBox:on, QPlainTextEdit:focus, QTextBrowser:focus {
	border-color: %focus%;
}
QComboBox:disabled, QLineEdit:disabled, QSpinBox:disabled {
	background: %surfaceDisabled%; border-color: %borderDisabled%; color: %disabled%;
}
QComboBox::drop-down { border: none; width: 26px; subcontrol-origin: padding; subcontrol-position: center right; }
QComboBox::down-arrow { image: url(:/icons/ui/qss-arrow-%variant%.svg); width: 14px; height: 14px; }
QComboBox::down-arrow:disabled { image: url(:/icons/ui/qss-arrow-disabled-%variant%.svg); }
QComboBox QAbstractItemView {
	background: %popup%; border: 1px solid %border%; border-radius: 0; padding: 4px;
	selection-background-color: %selection%; selection-color: %text%;
}
QComboBox QAbstractItemView::item { min-height: 26px; padding: 0 8px; border-radius: 6px; }
QComboBox QAbstractItemView::item:selected, QComboBox QAbstractItemView::item:hover { background: %selection%; }

/* Buttons: only START (#primary) has the accent colour */
QPushButton {
	background: %button%; border: 1px solid %border%; border-radius: 10px;
	padding: 6px 18px; min-height: 18px; font-weight: 600;
}
QPushButton:hover { background: %buttonHover%; border-color: %borderHover%; }
QPushButton:pressed { background: %buttonPressed%; }
QPushButton:default { border-color: %borderHover%; }
QPushButton:focus { border-color: %focus%; }
QPushButton:disabled { background: %surfaceDisabled%; border-color: %borderDisabled%; color: %disabled%; }
QPushButton#primary { background: %accent%; border-color: %accent%; color: #ffffff; }
QPushButton#primary:hover { background: %accentHover%; border-color: %accentHover%; }
QPushButton#primary:pressed { background: %accentPressed%; }
QPushButton#primary:focus { border-color: %focus%; }
QPushButton#primary:disabled { background: %surfaceDisabled%; border-color: %borderDisabled%; color: %disabled%; }

QToolButton { background: transparent; border: 1px solid transparent; border-radius: 8px; padding: 4px; }
QToolButton:hover { background: %selection%; }
QToolButton:pressed, QToolButton:checked:pressed { background: %buttonPressed%; }
QToolButton:focus { border-color: %focus%; }
QToolButton::menu-indicator { image: none; width: 0; }
QToolButton#iconButton { border: 1px solid %border%; background: %surface%; padding: 6px; }
QToolButton#iconButton:hover { border-color: %borderHover%; background: %buttonHover%; }
QToolButton#iconButton:focus { border-color: %focus%; }
QToolButton#iconButton:disabled { border-color: %borderDisabled%; background: %surfaceDisabled%; }
QToolButton#disclosure { color: %muted%; border: 1px solid transparent; border-radius: 6px; padding: 3px 6px 3px 2px; margin-left: -5px; }
QToolButton#disclosure:hover { color: %text%; background: transparent; }
QToolButton#disclosure:focus { border-color: %focus%; }
QToolButton#disclosure:checked { background: transparent; }

/* Check boxes and radio buttons */
QCheckBox, QRadioButton { spacing: 8px; padding: 2px 0; }
QCheckBox:disabled, QRadioButton:disabled { color: %disabled%; }
QCheckBox::indicator, QRadioButton::indicator {
	width: 16px; height: 16px; background: %surface%; border: 1px solid %indicator%;
}
QCheckBox::indicator { border-radius: 5px; }
QRadioButton::indicator { border-radius: 9px; }
QCheckBox::indicator:hover, QRadioButton::indicator:hover { border-color: %muted%; }
QCheckBox::indicator:checked { background: %accent%; border-color: %accent%; image: url(:/icons/ui/qss-check.svg); }
QRadioButton::indicator:checked { background: #ffffff; border: 5px solid %accent%; width: 8px; height: 8px; }
QCheckBox::indicator:focus { border-color: %focus%; }
QRadioButton::indicator:unchecked:focus { border-color: %focus%; }
QCheckBox:focus, QRadioButton:focus { text-decoration: underline; }
QCheckBox::indicator:disabled, QRadioButton::indicator:disabled { background: %surfaceDisabled%; border-color: %borderDisabled%; }
QCheckBox::indicator:checked:disabled { background: %accentDisabled%; border-color: %accentDisabled%; }

/* Slider */
QSlider::groove:horizontal { height: 4px; background: %border%; border-radius: 2px; }
QSlider::sub-page:horizontal { background: %accent%; border-radius: 2px; }
QSlider::handle:horizontal {
	width: 14px; height: 14px; margin: -6px 0; border-radius: 8px; background: %handle%; border: 1px solid %indicator%;
}
QSlider::handle:horizontal:hover, QSlider::handle:horizontal:focus { border-color: %focus%; }
QSlider::sub-page:horizontal:disabled { background: %border%; }
QSlider::handle:horizontal:disabled { background: %surfaceDisabled%; border-color: %borderDisabled%; }

/* Progress */
QProgressBar {
	background: %surface%; border: 1px solid %border%; border-radius: 8px;
	text-align: center; color: %text%; font-weight: 600; min-height: 30px;
}
QProgressBar::chunk { background: %progress%; border-radius: 7px; margin: 0; }

/* Menus: rounded, roomy, no icons */
QMenu {
	background: %popup%; border: 1px solid %border%; border-radius: 10px; padding: 6px;
}
QMenu::item { padding: 6px 28px 6px 28px; border-radius: 6px; color: %text%; background: transparent; }
QMenu::item:selected { background: %selection%; }
QMenu::item:disabled { color: %disabled%; }
QMenu::indicator { width: 14px; height: 14px; left: 8px; }
QMenu::indicator:checked { image: url(:/icons/ui/qss-menu-check-%variant%.svg); }
QMenu::separator { height: 1px; background: %line%; margin: 6px 8px; }

/* Group boxes (dialogs) */
QGroupBox {
	border: 1px solid %line%; border-radius: 10px; margin-top: 20px; padding: 8px 10px 8px 10px;
	background: %group%;
}
QGroupBox::title {
	subcontrol-origin: margin; subcontrol-position: top left; left: 2px; padding: 0 0 4px 0;
	color: %muted%; font-weight: 600;
}

/* Scroll bars */
QScrollBar:vertical { background: transparent; width: 10px; margin: 2px; }
QScrollBar:horizontal { background: transparent; height: 10px; margin: 2px; }
QScrollBar::handle { background: %scroll%; border-radius: 3px; }
QScrollBar::handle:vertical { min-height: 24px; }
QScrollBar::handle:horizontal { min-width: 24px; }
QScrollBar::handle:hover { background: %scrollHover%; }
QScrollBar::add-line, QScrollBar::sub-line { width: 0; height: 0; }
QScrollBar::add-page, QScrollBar::sub-page { background: transparent; }

QStatusBar { background: %footer%; border-top: 1px solid %line%; color: %muted%; }
QStatusBar QLabel { color: %muted%; padding: 2px 6px; }
QStatusBar::item { border: none; }

QDialogButtonBox QPushButton { min-width: 72px; }
)";

// Draws an SVG in the colour of its state, and of the theme at that time
class LineIconEngine : public QIconEngine {
public:
	LineIconEngine(const QString& name, const QByteArray& svg, Tone tone) : m_name(name), m_svg(svg), m_tone(tone) {}

	void paint(QPainter* p, const QRect& rect, QIcon::Mode mode, QIcon::State state) override
	{
		const qreal dpr = p->device() ? p->device()->devicePixelRatioF() : 1.0;
		p->drawPixmap(rect, pixmap(rect.size() * dpr, mode, state));
	}
	QSize actualSize(const QSize& size, QIcon::Mode, QIcon::State) override
	{
		const int s = qMin(size.width(), size.height());
		return { s, s };
	}
	QPixmap pixmap(const QSize& size, QIcon::Mode mode, QIcon::State) override
	{
		QColor c = toneColor(m_tone);
		if (mode == QIcon::Disabled)
			c = color("disabled");
		else if (m_tone == Tone::Normal && mode != QIcon::Normal)
			c = color("text");
		const int px = qMax(1, qMin(size.width(), size.height()));
		const bool mirror = m_name == "chevron-right" && QGuiApplication::isRightToLeft();
		const QString key = QStringLiteral("isolx/%1/%2/%3/%4").arg(m_name, c.name()).arg(px).arg(mirror);
		QPixmap p;
		if (QPixmapCache::find(key, &p))
			return p;
		QByteArray s = m_svg;
		s.replace("currentColor", c.name().toLatin1());
		s.replace("width=\"24\" height=\"24\"", QByteArray("width=\"") + QByteArray::number(px) + "\" height=\"" +
		          QByteArray::number(px) + "\"");
		p.loadFromData(s, "SVG");
		if (mirror)
			p = p.transformed(QTransform::fromScale(-1, 1));
		QPixmapCache::insert(key, p);
		return p;
	}
	QIconEngine* clone() const override { return new LineIconEngine(*this); }
	QString key() const override { return QStringLiteral("isolx-line"); }

private:
	QString m_name;
	QByteArray m_svg;
	Tone m_tone;
};

bool systemIsDark()
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
	const Qt::ColorScheme s = QGuiApplication::styleHints()->colorScheme();
	if (s != Qt::ColorScheme::Unknown)
		return s == Qt::ColorScheme::Dark;
#endif
	// Older Qt, or no platform theme: ask the desktop portal. Dark when nothing is known.
	return desktop::portalColorScheme() != desktop::ColorScheme::Light;
}

void refresh(bool force)
{
	const bool dark = g_mode == Mode::System ? systemIsDark() : g_mode == Mode::Dark;
	if (dark == g_dark && !force)
		return;
	g_dark = dark;
	QString css = QString::fromLatin1(kStyleSheet);
	for (const Token& t : kTokens)
		css.replace(QLatin1Char('%') + QLatin1String(t.name) + QLatin1Char('%'), QLatin1String(dark ? t.dark : t.light));
	QApplication::setPalette(makePalette());
	qApp->setStyleSheet(css);
}

}  // namespace

Mode modeFromString(const QString& s)
{
	return s == "light" ? Mode::Light : s == "dark" ? Mode::Dark : Mode::System;
}

QString modeToString(Mode m)
{
	return m == Mode::Light ? QStringLiteral("light") : m == Mode::Dark ? QStringLiteral("dark") : QStringLiteral("system");
}

void apply(QApplication& app, Mode mode)
{
	QApplication::setStyle(new Style);
	QApplication::setAttribute(Qt::AA_DontShowIconsInMenus);
	setMode(mode);
	refresh(true);
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
	QObject::connect(QGuiApplication::styleHints(), &QStyleHints::colorSchemeChanged, &app, [] { refresh(false); });
#endif
	desktop::onPortalColorSchemeChanged(&app, [] { refresh(false); });
}

void setMode(Mode mode)
{
	g_mode = mode;
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
	// For what Qt and the desktop draw: window decorations, file dialogs
	QGuiApplication::styleHints()->setColorScheme(mode == Mode::Dark ? Qt::ColorScheme::Dark :
		mode == Mode::Light ? Qt::ColorScheme::Light : Qt::ColorScheme::Unknown);
#endif
	refresh(false);
}

bool isDark()
{
	return g_dark;
}

QColor toneColor(Tone tone)
{
	switch (tone) {
	case Tone::Warning: return color("warning");
	case Tone::Error: return color("error");
	case Tone::Success: return color("success");
	default: return color("label");
	}
}

QIcon icon(const QString& name, Tone tone)
{
	QFile f(QStringLiteral(":/icons/ui/%1.svg").arg(name));
	if (!f.open(QIODevice::ReadOnly))
		return {};
	return QIcon(new LineIconEngine(name, f.readAll(), tone));
}

QIcon appIcon()
{
	QIcon i;
	for (int size : { 32, 64, 128, 256 })
		i.addFile(QStringLiteral(":/icons/hicolor/isolx-%1.png").arg(size), QSize(size, size));
	return i;
}

}  // namespace isolx::theme
