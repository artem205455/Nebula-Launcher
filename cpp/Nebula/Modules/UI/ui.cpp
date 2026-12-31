// Nebula.UI: the launcher's window, on Qt 6 Widgets.
//
// The window is the design in cpp/design — a graphite surface with blue and
// cyan accents — drawn with Qt widgets and one stylesheet rather than with a
// WebView: the launcher is one executable and a few DLLs, and a browser engine
// would be a second runtime to ship, to keep patched and to keep warm.
//
// The structure is the design, not a coat of paint: one rail of painted
// navigation buttons, one page host, one card system with the same padding,
// radius and type scale on every page, and grids that reflow from four columns
// to two to one so nothing is clipped and nothing scrolls sideways.
//
// Every control calls a Nebula.Core command and shows what came back. Nothing
// here invents a value: a version, a player's name, a server's player count, a
// launch's progress and a Java runtime are read from the state Core publishes,
// and a refusal is shown with the sentence Core gave.
//
// The commands:
//
//   selftest            the palette and the Qt it was built with
//   ui.run              the window, until it is closed
//
// The window polls `state` (which Core answers from memory), refreshes with
// `refresh` after an action that changed the disk, and subscribes to
// `core:state`, `core:progress`, `core:error`, `core:exit` and `core:quit`.
#include "abi.hpp"
#include "text.hpp"

// winsock2.h must lead windows.h; nothing here uses sockets, and windows.h is
// included before Qt's own headers so QImage::fromHICON sees HICON. NOMINMAX
// keeps `min` and `max` usable as names inside this file.
#ifdef _WIN32
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#endif

#include <QtCore/QAbstractAnimation>
#include <QtCore/QEasingCurve>
#include <QtCore/QEvent>
#include <QtCore/QMetaObject>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QSaveFile>
#include <QtCore/QPointF>
#include <QtCore/QPropertyAnimation>
#include <QtCore/QRect>
#include <QtCore/QSignalBlocker>
#include <QtCore/QString>
#include <QtCore/QStringList>
#include <QtCore/QTimer>
#include <QtCore/qregularexpression.h>
#include <QtCore/QUrl>
#include <QtCore/QVariant>
#include <QtGui/QCloseEvent>
#include <QtGui/QColor>
#include <QtGui/QFont>
#include <QtGui/QIcon>
#include <QtGui/QImage>
#include <QtGui/QPaintEvent>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>
#include <QtGui/QMouseEvent>
#include <QtGui/QWindow>
#include <QtWidgets/QSizeGrip>
#include <QtGui/QPixmap>
#include <QtGui/qbrush.h>
#include <QtGui/QShortcut>
#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QStandardPaths>
#include <QtGui/QResizeEvent>
#include <QtNetwork/QNetworkAccessManager>
#include <QtNetwork/QNetworkReply>
#include <QtNetwork/QNetworkRequest>
#include <QtWidgets/QApplication>
#include <QtWidgets/QCheckBox>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QFileDialog>
#include <QtWidgets/QFrame>
#include <QtWidgets/QGraphicsOpacityEffect>
#include <QtWidgets/qgridlayout.h>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QListWidget>
#include <QtWidgets/QListWidgetItem>
#include <QtWidgets/QMainWindow>
#include <QtWidgets/QMenu>
#include <QtWidgets/QWidgetAction>
#include <QtWidgets/QMessageBox>
#include <QtWidgets/QProgressBar>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QScrollArea>
#include <QtWidgets/QSizePolicy>
#include <QtWidgets/QSpinBox>
#include <QtWidgets/QStackedWidget>
#include <QtWidgets/QStatusBar>
#include <QtWidgets/QTabWidget>
#include <QtWidgets/QStyle>
#include <QtWidgets/QVBoxLayout>
#include <QtWidgets/QWidget>

#include <QtGui/QEnterEvent>
#include <QtGui/qcursor.h>
#include <QtGui/qscreen.h>
#include "home_art.hpp"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using nebula::JsonValue;

// One design system, used by all five pages: four surfaces, one hairline, one
// blue accent, one cyan accent and three states, one radius scale and one type
// scale. Every control draws its own hover, pressed, checked and disabled
// state here, so no page can fall back to a platform button. The colours are
// the ones in cpp/design/styles.css.
const char kStyle[] = R"QSS(
* { outline: none; }
QWidget {
  background: #100D1D; color: #f4efff; font-size: 14px;
  font-family: "Segoe UI", "Inter", sans-serif;
  selection-background-color: #653BD4; selection-color: #ffffff;
}
QWidget#launcherBody {
  background: qlineargradient(x1:0,y1:0,x2:1,y2:1,stop:0 #201738,stop:0.45 #100D1D,stop:1 #1C172F);
}
QWidget#navigation { background: rgba(10, 15, 25, 220); border-right: 1px solid rgba(182, 201, 240, 32); }
QMenu { background: #251E39; border: 1px solid #4B3A64; padding: 6px; }
QLabel[role="heroTitle"] { color: #f4f5ff; font-weight: 750; font-size: 51px; }
QWidget#pageHeader { background: transparent; border: 0; }
QWidget#pageHeader QLabel, QWidget#navigation QLabel { background: transparent; }
QStatusBar { background: #15121f; color: #c3b6dc; border-top: 1px solid #302840; }
QWidget#card, QWidget#tile, QWidget#hero, QWidget#account {
  border: 1px solid rgba(177,146,222,30); border-radius: 12px; background: #211A34;
}
QWidget#tile { background: #191426; }
QLabel#accountAvatar { color: #f4f4ff; border: 1px solid rgba(201, 208, 255, 55);
                       background: #252742; border-radius: 8px; font-size: 18px; font-weight: 650; }
QWidget#hero { background: transparent; border: none; }
QWidget#launchDock { background: #171224; border-top: 1px solid #332649; }
QWidget#launchDock QLabel { background: transparent; }
QWidget#hero QWidget#launchDock {
  background: rgba(17, 22, 39, 133); border: 1px solid rgba(204, 220, 255, 44);
  border-radius: 16px;
}
QWidget#caption { background: #0c101a; border-bottom: 1px solid rgba(205, 220, 255, 32); }
QPushButton#captionControl { padding: 0; border: 0; background: transparent; font-size: 17px; }
QPushButton#captionControl:hover { background: rgba(205, 220, 255, 35); }
QPushButton#captionControl[closeControl="true"]:hover { background: #a13c52; }
QPushButton#launchProfile { text-align: left; font-size: 15px; font-weight: 700; padding: 8px 16px; }
QWidget#hero QLabel, QWidget#launchActions QLabel { background: transparent; }
QWidget#hero QLabel#pill, QWidget#hero QLabel#pillMuted { background: #242137; }
QPushButton#quickSettings { color: #c8c1f4; border-color: #484163; background: #252139; }
QPushButton#quickSettings:hover { background: #353052; border-color: #9f94ff; }
QWidget#account { border: none; background: transparent; }
QWidget#banner { background: #1a1420; border: 1px solid #4a2b45; border-radius: 12px; }
QWidget#hairline { background: rgba(177,146,222,26); }
QScrollArea, QScrollArea > QWidget > QWidget { background: transparent; border: none; }
QTabWidget::pane { border: none; background: transparent; }
QTabBar::tab { background: transparent; color: #b0c0d3; padding: 10px 16px; border-bottom: 2px solid transparent; }
QTabBar::tab:selected { color: #edf2f8; border-bottom-color: #a3a5ff; }
QTabBar::tab:hover:!selected { background: #1C172F; }
QLabel { background: transparent; }
QLabel[role="eyebrow"] { color: #a3b2c7; font-size: 12px; font-weight: 700; }
QLabel[role="title"] { color: #f3f7ff; font-size: 24px; font-weight: 600; }
QLabel[role="sub"] { color: #93a1b4; font-size: 13px; }
QLabel[role="label"] { color: #e8eef7; font-weight: 600; }
QLabel[role="hint"] { color: #adbbd1; font-size: 12px; }
QLabel[role="value"] { color: #e8eef7; font-size: 14px; font-weight: 600; }
QLabel[role="big"] { color: #f3f7ff; font-size: 17px; font-weight: 700; }
QLabel[role="path"] { color: #adbbd1; font-size: 12px; font-family: "Cascadia Mono", "Consolas", monospace; }
QLabel[role="warn"] { color: #ffc46b; font-size: 12px; }
QLabel[role="error"] { color: #ff8a8a; font-size: 12px; }
QLabel[role="accent"] { color: #a3a5ff; font-weight: 700; }
QLabel#brand { color: #f3f7ff; font-size: 16px; font-weight: 800; }
QLabel#brandSub { color: #b0a8c9; font-size: 10px; font-weight: 700; }
QLabel#heroName { color: #f3f7ff; font-size: 19px; font-weight: 700; }
QLabel#heroHint { color: #93a1b4; font-size: 12px; }
QLabel#sideName { color: #dfe8f4; font-size: 12px; font-weight: 600; }
QLabel#sideHint { color: #a3b2c7; font-size: 12px; }
QLabel#mark {
  background: #211632; border: 1px solid #55367C; border-radius: 11px;
  color: #C1A1FF; font-size: 20px; font-weight: 800;
}
QLabel#markImage { background: transparent; border: none; }
QLabel#pill, QLabel#pillOff, QLabel#pillMuted {
  border-radius: 8px; padding: 2px 8px; font-size: 12px; font-weight: 700;
}
QLabel#pill { background: rgba(132,75,255,26); border: 1px solid rgba(174,133,255,64); color: #ccbeff; }
QLabel#pillOff { background: rgba(255,196,107,20); border: 1px solid rgba(255,196,107,58); color: #ffc46b; }
QLabel#pillMuted { background: rgba(177,146,222,16); border: 1px solid rgba(177,146,222,44); color: #9aa7b8; }
QWidget#hero QLabel#dotOk, QLabel#dotOk { background: #58d19a; border-radius: 4px; }
QWidget#hero QLabel#dotWarn, QLabel#dotWarn { background: #ffc46b; border-radius: 4px; }
QPushButton {
  background: #1C172F; border: 1px solid rgba(177,146,222,40); border-radius: 6px;
  padding: 7px 14px; color: #d5e0ee; font-weight: 600;
}
QPushButton:hover { background: #2A2144; border-color: rgba(174,133,255,90); color: #f3f7ff; }
QPushButton:pressed { background: #0e1723; border-color: rgba(132,75,255,130); }
QPushButton:disabled { color: #5a6879; background: #100D1D; border-color: rgba(177,146,222,16); }
QPushButton:focus { border-color: #a3a5ff; }
QPushButton[primary="true"] {
  background: #653BD4; border: 1px solid #AE85FF; color: #ffffff; font-weight: 700;
}
QPushButton[primary="true"]:hover { background: #7950DF; border-color: #a3a5ff; }
QPushButton[primary="true"]:pressed { background: #135563; }
QPushButton[primary="true"]:disabled { background: #16233a; border-color: #1e2f49; color: #56688a; }
QPushButton[danger="true"] { background: #241722; border-color: #5c3a4c; color: #ffb4c8; }
QPushButton[danger="true"]:hover { background: #33202e; border-color: #8f5570; }
QPushButton#nav { background: transparent; border: none; padding: 0; }
QPushButton#play {
  background: qlineargradient(x1:0,y1:0,x2:0,y2:1,stop:0 #7950DF,stop:1 #653BD4);
  border: 1px solid #a3a5ff; border-radius: 7px; color: #ffffff;
  font-size: 19px; font-weight: 800;
}
QPushButton#play:hover { background: #7950DF; }
QPushButton#play:pressed { background: #135563; }
QPushButton#play:disabled { background: #292944; border-color: #454566; color: #cbcbee; }
QLineEdit, QComboBox, QSpinBox {
  background: #100D1D; border: 1px solid rgba(177,146,222,44); border-radius: 6px;
  padding: 7px 10px; color: #e8eef7;
}
QLineEdit:hover, QComboBox:hover, QSpinBox:hover { border-color: rgba(177,146,222,80); }
QLineEdit:focus, QComboBox:focus, QSpinBox:focus { border-color: #a3a5ff; }
QLineEdit:disabled, QComboBox:disabled, QSpinBox:disabled {
  color: #5a6879; background: #100D1D;
}
QLineEdit::placeholder { color: #63728a; }
QComboBox QAbstractItemView {
  background: #211A34; border: 1px solid rgba(177,146,222,44);
  selection-background-color: #653BD4; selection-color: #ffffff;
  border-radius: 6px; padding: 4px;
}
QSpinBox::up-button, QSpinBox::down-button { width: 16px; border: none; background: transparent; }
QSpinBox::up-arrow, QSpinBox::down-arrow { image: none; border: none; width: 0; height: 0; }
QProgressBar {
  background: #100D1D; border: 1px solid rgba(177,146,222,30); border-radius: 5px;
  height: 8px; text-align: center; color: transparent;
}
QProgressBar::chunk { background: #a3a5ff; border-radius: 4px; }
QListWidget {
  background: #100D1D; border: 1px solid rgba(177,146,222,30); border-radius: 10px; padding: 4px;
}
QListWidget::item { padding: 8px 10px; border-radius: 8px; }
QListWidget::item:hover { background: #16202e; }
QListWidget::item:selected { background: rgba(132,75,255,54); color: #ffffff; }
QCheckBox { color: #d5e0ee; spacing: 8px; }
QCheckBox::indicator {
  width: 16px; height: 16px; border-radius: 5px;
  border: 1px solid rgba(177,146,222,64); background: #100D1D;
}
QCheckBox::indicator:hover { border-color: #a3a5ff; }
QCheckBox::indicator:checked { background: #AE85FF; border-color: #a3a5ff; }
QCheckBox::indicator:disabled { background: #100D1D; border-color: rgba(177,146,222,16); }
QStatusBar { background: #0b1017; color: #adbbd1; border-top: 1px solid rgba(177,146,222,26); }
QScrollBar:vertical { background: transparent; width: 10px; margin: 2px; }
QScrollBar::handle:vertical { background: #22314a; border-radius: 5px; min-height: 32px; }
QScrollBar::handle:vertical:hover { background: #2f4368; }
QScrollBar::add-line, QScrollBar::sub-line { height: 0; }
QScrollBar::add-page, QScrollBar::sub-page { background: transparent; }
QToolTip {
  background: #211A34; color: #e8eef7; border: 1px solid rgba(177,146,222,44); padding: 4px;
}
QWidget#library QLabel { background: transparent; color: #f0f3ff; font-size: 14px; }
QWidget#library QWidget#libraryRail {
  background: rgba(6,17,34,100); border-right: 1px solid rgba(208,230,255,25);
}
QWidget#library QWidget#libraryAside {
  background: rgba(8,20,27,221); border-left: 1px solid rgba(219,206,255,30);
}
QWidget#library QWidget#gameCover, QWidget#library QSizeGrip,
QWidget#library QWidget#transparentStrip, QWidget#library QWidget#collection, QWidget#library QWidget#caption { background: transparent; border: none; }
QWidget#library QLabel[role="brand"] { font-weight: 700; font-size: 21px; }
QWidget#library QLabel[role="section"] { font-size: 13px; color: #a3b4c9; }
QWidget#library QLabel[role="selectedTab"] { font-weight: 600; font-size: 15px; }
QWidget#library QLabel[role="libraryHead"] { font-weight: 600; font-size: 17px; }
QWidget#library QLabel[role="libraryHint"] { font-size: 13px; color: #bdc2d9; }
QWidget#library QPushButton::menu-indicator { subcontrol-origin: padding; subcontrol-position: center right; right: 8px; }
QWidget#library QLabel[role="coverTitle"] { font-size: 44px; font-weight: 700; letter-spacing: 0px; color: white; }
QWidget#library QLabel[role="coverCopy"] { font-size: 16px; color: #eff6ff; font-weight: 500; }
QWidget#library QLabel[role="buildTag"] { font-size: 12px; font-weight: 600; padding: 5px 11px;
  color: #f4f4ff; background: rgba(5,13,42,134); border-radius: 12px; }
QWidget#library QLabel#accountAvatar { background: rgba(85,133,190,115); font-size: 17px; }
QWidget#library QLabel#dotOk { background: #83e4be; border-radius: 4px; }
QWidget#library QLabel#dotWarn { background: #ffcd89; border-radius: 4px; }
QWidget#library QLineEdit, QWidget#library QPushButton {
  background: rgba(194,209,255,16); border: 1px solid rgba(214,229,255,28);
  border-radius: 6px; padding: 8px 9px; color: #e0e7ff; font-size: 13px;
}
QWidget#library QPushButton:hover { background: rgba(190,207,255,35); color: white; }
QWidget#library QPushButton:pressed { background: rgba(174,161,255,64); }
QWidget#library QPushButton:focus, QWidget#library QLineEdit:focus { border-color: #a3a5ff; }
QWidget#library QPushButton#nav, QWidget#library QPushButton#libraryTab,
QWidget#library QPushButton#captionControl { background: transparent; border: 0; padding: 0; }
QWidget#library QPushButton#libraryTab { font-size: 14px; color: #bdc5df; }
QWidget#library QPushButton#libraryTab:hover, QWidget#library QPushButton#libraryTab:focus { color: white; }
QWidget#library QPushButton#captionControl { font-size: 18px; }
QWidget#library QPushButton#captionControl:hover { background: rgba(198,210,255,35); }
QWidget#library QPushButton#captionControl[closeControl="true"]:hover { background: #a13c52; }
QWidget#library QPushButton#startGame {
  background: #653BD4;
  border: 1px solid rgba(218,236,255,80); font-size: 17px; font-weight: 700;
  border-radius: 11px; padding: 0 18px; color: white;
}
QWidget#library QPushButton#startGame:hover { background: #7950DF; }
QWidget#library QPushButton#startGame:pressed { background: #135563; }
QWidget#library QPushButton#startGame:disabled { background: rgba(62,70,135,176); color: #cfcee9; }
QWidget#library QPushButton#libraryVersion { background: rgba(7,12,40,127); padding: 0 14px; }
QWidget#library QPushButton#libraryVersion:hover { background: rgba(100,123,220,108); }
QWidget#library QListWidget#saved { border: none; background: transparent; padding: 0; }
QWidget#library QListWidget#saved::item { padding: 3px 2px; }
QWidget#library QListWidget#saved::item:hover { background: rgba(218,223,255,22); }

QWidget#card, QWidget#tile { background: transparent; border: 0; }
QLabel#pill, QLabel#pillOff, QLabel#pillMuted { background: transparent; border: none; padding: 0; }
QLabel[role="eyebrow"] { color: #aec9e6; font-size: 13px; font-weight: 600; }
QLabel[role="sub"], QLabel[role="hint"] { color: #b0c0d3; font-size: 13px; }
QPushButton:focus, QLineEdit:focus, QComboBox:focus, QSpinBox:focus { border-color: #a3a5ff; }
QWidget#launchDock { background: rgba(9,18,32,200); border: none; }
QWidget#caption { background: rgba(9,18,32,175); border: none; }
QMenu::item { padding: 8px 24px 8px 14px; border-radius: 4px; }
QMenu::item:selected, QListWidget::item:selected { background: #2A2144; color: #edf2f8; }
QMessageBox, QDialog { background: #101c2e; color: #edf2f8; }
QWidget#skinStage { background: rgba(58,91,130,40); border-radius: 8px; }
QWidget#routeBar { background: #151023; border-right: 1px solid #302445; }
QWidget#routeBar QPushButton {
  border: 1px solid transparent; background: transparent;
  padding: 7px 11px; color: #CEC2E3; border-radius: 10px; text-align: left; min-height: 22px;
}
QWidget#routeBar QPushButton:hover { color: white; background: #251A38; }
QWidget#routeBar QPushButton:checked { color: #F9F3FF; background: #32204D; border-color: #4F3475; }
QWidget#routeBar QPushButton:focus { border-color: #a3a5ff; }
QWidget#routeBar QPushButton#iconRoute { padding: 0; min-height: 48px; text-align: center; }
QWidget#serverRow { background: rgba(38,29,57,145); border-radius: 10px; }
QWidget#serverRow QLabel { background: transparent; }
QLabel#serverAvatar { background: #2C2041; border-radius: 8px; }
QLabel#serverPlayerCount { color: #A8DDCA; font-weight: 650; }
QToolTip { background: #241833; border: 1px solid #514168; color: #F4EDFF; padding: 5px 9px; }
QLabel[role="coverTitle"] { color: #F7F1FF; font-size: 51px; font-weight: 750; }
QWidget#library QPushButton#startGame, QPushButton#play {
  background: #653BD4; color: #ffffff; border: none; border-radius: 15px;
}
QWidget#library QPushButton#startGame:hover, QPushButton#play:hover { background: #7950DF; }
QWidget#library QPushButton#startGame:pressed, QPushButton#play:pressed { background: #135563; }
QWidget#library QPushButton#startGame:disabled, QPushButton#play:disabled { background: #302642; color: #CBC0DF; }
QWidget#caption QPushButton#captionControl, QWidget#library QPushButton#captionControl {
  background: #21182F; color: #DED2F1; border: 1px solid #39294D;
  border-radius: 16px; padding: 0;
}
QWidget#caption QPushButton#captionControl:hover, QWidget#library QPushButton#captionControl:hover {
  color: white; background: #3A2654; border-color: #6E4D98;
}
QWidget#caption QPushButton#captionControl:focus, QWidget#library QPushButton#captionControl:focus {
  border-color: #a3a5ff;
}
QWidget#caption QPushButton#captionControl[closeControl="true"]:hover,
QWidget#library QPushButton#captionControl[closeControl="true"]:hover {
  background: #712E49; border-color: #B15877;
}
QWidget#library QWidget#collection { background: rgba(8,20,27,140); }
QLabel[role="title"] { color:#f4faf5; font-size:26px; }
QWidget#launchDock { background:#091519; }
QWidget#library QLabel[role="coverTitle"] { font-size:54px; }
)QSS";

QString qt(std::string_view text) {
  return QString::fromUtf8(text.data(), static_cast<int>(text.size()));
}

QString field(const JsonValue& value, const char* key) {
  return qt(value.string_or(key));
}

// Core and module errors cross the ABI as JSON strings. Some older paths wrap
// an already-encoded error in another JSON object; show the actual message,
// never the escaped transport envelope.
QString detail_field(const JsonValue& value, const char* key) {
  std::string message = value.string_or(key);
  for (int depth = 0; depth < 4 && !message.empty(); ++depth) {
    const auto parsed = nebula::parse_json(message, nullptr);
    if (!parsed || !parsed->is_object()) break;
    std::string nested;
    for (const char* candidate : {"message", "detail", "error", "reason"}) {
      nested = nebula::trim(parsed->string_or(candidate));
      if (!nested.empty()) break;
    }
    if (nested.empty() || nested == message) break;
    message = std::move(nested);
  }
  return qt(message);
}

bool flag(const JsonValue& value, const char* key, bool fallback = false) {
  return value.is_object() ? value.bool_or(key, fallback) : fallback;
}

int number(const JsonValue& value, const char* key, int fallback = 0) {
  return value.is_object() ? static_cast<int>(value.integer_or(key, fallback)) : fallback;
}

const JsonValue& empty_object() {
  static const JsonValue value = [] {
    JsonValue object;
    object.kind = JsonValue::Kind::Object;
    return object;
  }();
  return value;
}

QLabel* text_label(const QString& text, const char* role, bool wrap = false) {
  auto* label = new QLabel(text);
  label->setWordWrap(wrap);
  if (role != nullptr) label->setProperty("role", role);
  return label;
}

QPushButton* button(const QString& text, bool primary = false) {
  auto* created = new QPushButton(text);
  created->setCursor(Qt::PointingHandCursor);
  if (primary) created->setProperty("primary", true);
  return created;
}

QWidget* card() {
  auto* panel = new QWidget();
  panel->setObjectName("card");
  return panel;
}

QWidget* tile() {
  auto* panel = new QWidget();
  panel->setObjectName("tile");
  panel->setMinimumWidth(244);
  return panel;
}

QWidget* hairline() {
  auto* line = new QWidget();
  line->setObjectName("hairline");
  line->setFixedHeight(1);
  return line;
}

// The head of a card: a label and its own state pill, then a big value, a hint
// and the card's own actions. One shape for every card on every page is what
// makes the five pages read as one product.
QWidget* card_row(const QString& label, const QString& hint, QWidget* control) {
  auto* row = new QWidget();
  auto* layout = new QHBoxLayout(row);
  layout->setContentsMargins(16, 12, 16, 12);
  layout->setSpacing(14);
  auto* texts = new QVBoxLayout();
  texts->setSpacing(2);
  texts->addWidget(text_label(label, "label"));
  if (!hint.isEmpty()) texts->addWidget(text_label(hint, "hint", true));
  layout->addLayout(texts, 2);
  if (control != nullptr) layout->addWidget(control, 3, Qt::AlignVCenter);
  return row;
}

QWidget* page_header(const QString& eyebrow, const QString& title, const QString& sub) {
  auto* head = new QWidget();
  head->setObjectName("pageHeader");
  auto* layout = new QVBoxLayout(head);
  layout->setContentsMargins(16, 16, 16, 8);
  layout->setSpacing(3);
  Q_UNUSED(eyebrow);
  layout->addWidget(text_label(title, "title"));
  if (!sub.isEmpty()) layout->addWidget(text_label(sub, "sub", true));
  return head;
}

void set_pill(QLabel* label, const QString& text, const char* object) {
  if (label->objectName() != object) {
    label->setObjectName(object);
    label->style()->unpolish(label);
    label->style()->polish(label);
  }
  label->setText(text);
}

void set_dot(QLabel* label, bool good) {
  const char* object = good ? "dotOk" : "dotWarn";
  if (label->objectName() != object) {
    label->setObjectName(object);
    label->style()->unpolish(label);
    label->style()->polish(label);
  }
}

// A page change fades its new content in. Disabled by the saved setting, and
// the whole effect is one short opacity animation rather than a slide, because a
// slide across a stacked widget drags the page it replaces with it.
void fade_in(QWidget* widget, bool animations) {
  if (!animations || widget == nullptr) return;
  auto* effect = new QGraphicsOpacityEffect(widget);
  widget->setGraphicsEffect(effect);
  auto* animation = new QPropertyAnimation(effect, "opacity", widget);
  animation->setDuration(185);
  animation->setStartValue(0.55);
  animation->setEndValue(1.0);
  animation->setEasingCurve(QEasingCurve::OutCubic);
  QObject::connect(animation, &QPropertyAnimation::finished, widget, [widget] {
    widget->setGraphicsEffect(nullptr);
  });
  animation->start(QAbstractAnimation::DeleteWhenStopped);
}

// A grid that reflows: four columns on a wide window, two in the middle and one
// on a narrow one. It is the layout that changes, not a stylesheet rule, so a
// tile never ends up clipped and the page never scrolls sideways.
class FlowGrid final : public QGridLayout {
 public:
  FlowGrid() {
    setHorizontalSpacing(14);
    setVerticalSpacing(14);
  }

  void add(QWidget* widget) {
    const auto index = static_cast<int>(widgets_.size());
    widgets_.push_back(widget);
    if (columns_ == 0) {
      reflow(1);
    } else {
      addWidget(widget, index / columns_, index % columns_);
    }
  }

  void reflow(int columns) {
    if (columns < 1) columns = 1;
    if (columns > kMaxColumns) columns = kMaxColumns;
    if (columns == columns_) return;
    for (QWidget* widget : widgets_) {
      removeWidget(widget);
      widget->setVisible(false);
    }
    for (size_t index = 0; index < widgets_.size(); ++index) {
      addWidget(widgets_[index], static_cast<int>(index) / columns,
                static_cast<int>(index) % columns);
      widgets_[index]->setVisible(true);
    }
    for (int column = 0; column < kMaxColumns; ++column) setColumnStretch(column, 0);
    for (int column = 0; column < columns; ++column) setColumnStretch(column, 1);
    columns_ = columns;
  }

 private:
  static constexpr int kMaxColumns = 4;
  std::vector<QWidget*> widgets_;
  int columns_ = 0;
};

// The rail's buttons paint themselves: a rounded highlight when the page is the
// current one, a cyan bar on the left edge, and one geometric glyph per page.
// Text buttons were the reason the old rail looked like a form; a glyph is the
// same shape at 84 px and at 244 px, so the rail can change width without
// re-laying anything out by hand.
class NavButton final : public QPushButton {
 public:
  enum class Glyph { Home, News, Versions, Servers, Skins, Accounts, Settings, About };

  NavButton(Glyph glyph, const QString& name) : QPushButton(name), glyph_(glyph) {
    setCheckable(true);
    setCursor(Qt::PointingHandCursor);
    setToolTip(name);
    setObjectName("nav");
    setMinimumHeight(40);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  }

  void set_compact(bool compact) {
    compact_ = compact;
    update();
  }

 protected:
  void paintEvent(QPaintEvent* event) override {
    Q_UNUSED(event);
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const QRectF box = QRectF(rect()).adjusted(1.0, 1.0, -1.0, -1.0);
    const bool current = isChecked();
    QColor accent(qApp->property("nebulaAccent").toString());
    if (!accent.isValid()) accent = QColor("#8477f4");
    if (current || underMouse()) {
      painter.setPen(Qt::NoPen);
      QColor selection = accent;
      selection.setAlpha(45);
      painter.setBrush(current ? selection : QColor(255, 255, 255, 12));
      painter.drawRoundedRect(box, 6, 6);
    }
    if (current) {
      painter.setPen(Qt::NoPen);
      painter.setBrush(accent);
      painter.drawRoundedRect(QRectF(box.left(), box.top() + 11.0, 3.0, box.height() - 22.0),
                              1.5, 1.5);
    }
    if (hasFocus() && testAttribute(Qt::WA_KeyboardFocusChange)) {
      QPen focus(accent);
      focus.setWidthF(1.2);
      painter.setPen(focus);
      painter.setBrush(Qt::NoBrush);
      painter.drawRoundedRect(box, 6, 6);
    }
    const QColor colour = current ? QColor(0xf2, 0xf7, 0xff) : QColor(0x9a, 0xa7, 0xb8);
    QPen pen(colour);
    pen.setWidthF(1.6);
    pen.setCapStyle(Qt::RoundCap);
    pen.setJoinStyle(Qt::RoundJoin);
    painter.setPen(pen);
    painter.setBrush(Qt::NoBrush);
    const double glyph_x = compact_ ? box.center().x() : box.left() + 25.0;
    draw_glyph(painter, QPointF(glyph_x, box.center().y()));
    if (!compact_) {
      QFont name = font();
      name.setPointSizeF(10.5);
      name.setWeight(QFont::DemiBold);
      painter.setFont(name);
      painter.setPen(colour);
      painter.drawText(QRectF(box.left() + 44.0, box.top(), box.width() - 52.0, box.height()),
                       Qt::AlignVCenter | Qt::AlignLeft, text());
    }
  }

 private:
  void draw_glyph(QPainter& painter, const QPointF& centre) const {
    const double x = centre.x();
    const double y = centre.y();
    switch (glyph_) {
      case Glyph::Home: {
        const QPointF roof[] = {QPointF(x - 8, y - 1), QPointF(x, y - 8), QPointF(x + 8, y - 1)};
        painter.drawPolyline(roof, 3);
        painter.drawRoundedRect(QRectF(x - 6, y - 1, 12, 9), 2, 2);
        painter.drawLine(QPointF(x, y + 3), QPointF(x, y + 8));
        break;
      }
      case Glyph::Versions: {
        for (int index = 0; index < 3; ++index) {
          painter.drawRoundedRect(QRectF(x - 8, y - 8 + index * 6.0, 16, 5), 1.5, 1.5);
        }
        break;
      }
      case Glyph::Servers: {
        for (int index = 0; index < 3; ++index) {
          const double top = y - 8 + index * 6.0;
          painter.drawRoundedRect(QRectF(x - 8, top, 16, 5), 1.5, 1.5);
          painter.drawPoint(QPointF(x - 5.5, top + 2.5));
        }
        break;
      }
      case Glyph::Skins: {
        painter.drawEllipse(QPointF(x, y - 5.5), 3.4, 3.4);
        painter.drawRoundedRect(QRectF(x - 5, y - 1, 10, 9), 2.5, 2.5);
        break;
      }
      case Glyph::Accounts: {
        painter.drawEllipse(QPointF(x - 2, y - 5.0), 3.0, 3.0);
        painter.drawArc(QRectF(x - 8.5, y - 1.5, 13.0, 12.0), 15 * 16, 150 * 16);
        painter.drawLine(QPointF(x + 6, y + 4), QPointF(x + 6, y + 10));
        painter.drawLine(QPointF(x + 3, y + 7), QPointF(x + 9, y + 7));
        break;
      }
      case Glyph::News: {
        painter.drawRoundedRect(QRectF(x - 7, y - 9, 14, 18), 2, 2);
        painter.drawLine(QPointF(x - 4, y - 4), QPointF(x + 4, y - 4));
        painter.drawLine(QPointF(x - 4, y), QPointF(x + 4, y));
        painter.drawLine(QPointF(x - 4, y + 4), QPointF(x + 2, y + 4));
        break;
      }
      case Glyph::About: {
        painter.drawEllipse(QPointF(x, y), 8.5, 8.5);
        painter.drawPoint(QPointF(x, y - 4));
        painter.drawLine(QPointF(x, y - 1), QPointF(x, y + 5));
        break;
      }
      case Glyph::Settings: {
        painter.drawEllipse(QPointF(x, y), 3.2, 3.2);
        painter.drawEllipse(QPointF(x, y), 7.4, 7.4);
        const double step = 3.14159265358979323846 / 4.0;
        for (int index = 0; index < 8; ++index) {
          const double dx = std::cos(index * step);
          const double dy = std::sin(index * step);
          painter.drawLine(QPointF(x + dx * 7.4, y + dy * 7.4), QPointF(x + dx * 9.3, y + dy * 9.3));
        }
        break;
      }
    }
  }

  Glyph glyph_;
  bool compact_ = false;
};

QIcon route_icon(int route) {
  QPixmap image(42, 42);
  image.fill(Qt::transparent);
  QPainter p(&image);
  p.setRenderHint(QPainter::Antialiasing);
  p.scale(2, 2);
  p.setPen(QPen(QColor("#DDD0F4"), 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
  switch (route) {
    case 0:
      p.drawPolyline(QPolygonF{{2, 10}, {10.5, 3}, {19, 10}});
      p.drawPolyline(QPolygonF{{5, 8}, {5, 18}, {16, 18}, {16, 8}});
      break;
    case 3:
      p.drawRoundedRect(QRectF(3, 4, 15, 5), 1.4, 1.4);
      p.drawRoundedRect(QRectF(3, 12, 15, 5), 1.4, 1.4);
      p.drawPoint(QPointF(6, 6.5));
      p.drawPoint(QPointF(6, 14.5));
      break;
    case 2:
      p.drawPolygon(QPolygonF{{3, 7}, {10.5, 3}, {18, 7}, {10.5, 11}});
      p.drawPolyline(QPolygonF{{3, 11}, {10.5, 15}, {18, 11}});
      p.drawPolyline(QPolygonF{{3, 15}, {10.5, 19}, {18, 15}});
      break;
    case 1:
      p.drawRoundedRect(QRectF(4, 3, 13, 15), 1.5, 1.5);
      p.drawLine(7, 8, 14, 8);
      p.drawLine(7, 12, 14, 12);
      break;
    case 8:
      p.drawEllipse(QPointF(8.5, 7), 2.6, 2.6);
      p.drawArc(QRectF(3.5, 10, 10, 10), 20 * 16, 140 * 16);
      p.drawLine(15, 12, 15, 17);
      p.drawLine(12.5, 14.5, 17.5, 14.5);
      break;
    default:
      p.drawLine(4, 5, 17, 5);
      p.drawLine(4, 10, 17, 10);
      p.drawLine(4, 15, 17, 15);
      p.setBrush(QColor("#221831"));
      p.drawEllipse(QPointF(8, 5), 2, 2);
      p.drawEllipse(QPointF(13, 10), 2, 2);
      p.drawEllipse(QPointF(9, 15), 2, 2);
      break;
  }
  return QIcon(image);
}

// The product's sparkle mark, drawn from the same 64-unit geometry and gradient
// stops as cpp/design/logo.svg. Vector paths keep the icon sharp at every size
// without shipping a second raster copy of the logo.
void paint_brand_mark(QPainter& painter, const QRectF& box) {
  const qreal size = qMin(box.width(), box.height());
  if (size <= 0.0) return;
  const qreal scale = size / 64.0;
  painter.save();
  painter.setRenderHint(QPainter::Antialiasing, true);
  painter.translate(box.center().x() - 32.0 * scale, box.center().y() - 32.0 * scale);
  painter.scale(scale, scale);

  QPainterPath sparkle;
  sparkle.moveTo(32, 3);
  sparkle.cubicTo(36, 3, 39, 19, 44, 23);
  sparkle.cubicTo(49, 27, 61, 28, 61, 32);
  sparkle.cubicTo(61, 36, 48, 37, 43, 42);
  sparkle.cubicTo(38, 47, 36, 61, 32, 61);
  sparkle.cubicTo(28, 61, 25, 47, 21, 42);
  sparkle.cubicTo(17, 37, 3, 36, 3, 32);
  sparkle.cubicTo(3, 28, 16, 26, 21, 22);
  sparkle.cubicTo(26, 18, 28, 3, 32, 3);
  sparkle.closeSubpath();

  QLinearGradient fill(3, 3, 61, 61);
  fill.setColorAt(0.0, QColor("#d6a8ff"));
  fill.setColorAt(0.48, QColor("#a26cff"));
  fill.setColorAt(1.0, QColor("#7531ed"));
  painter.setPen(QPen(QColor("#c29aff"), 1.0));
  painter.setBrush(fill);
  painter.drawPath(sparkle);

  QPainterPath inner;
  inner.moveTo(32, 4);
  inner.lineTo(32, 32);
  inner.lineTo(60, 32);
  inner.lineTo(43, 42);
  inner.lineTo(32, 61);
  inner.lineTo(32, 32);
  inner.lineTo(4, 32);
  inner.lineTo(21, 22);
  inner.closeSubpath();
  QLinearGradient sheen(4, 4, 60, 61);
  sheen.setColorAt(0.0, QColor("#b98aff"));
  sheen.setColorAt(1.0, QColor("#7538f2"));
  painter.setOpacity(0.55);
  painter.setPen(Qt::NoPen);
  painter.setBrush(sheen);
  painter.drawPath(inner);
  painter.setOpacity(1.0);

  QPainterPath axis;
  axis.moveTo(32, 4);
  axis.lineTo(32, 32);
  axis.lineTo(60, 32);
  QColor axis_colour("#f1d8ff");
  axis_colour.setAlphaF(0.24);
  painter.setPen(QPen(axis_colour, 1.0));
  painter.setBrush(Qt::NoBrush);
  painter.drawPath(axis);
  painter.restore();
}

QIcon brand_icon() {
  static const QIcon icon = [] {
    QIcon result;
    for (int size : {16, 24, 32, 48, 64, 128, 256}) {
      QPixmap pixmap(size, size);
      pixmap.fill(Qt::transparent);
      QPainter painter(&pixmap);
      paint_brand_mark(painter, QRectF(0, 0, size, size));
      painter.end();
      result.addPixmap(pixmap);
    }
    return result;
  }();
  return icon;
}

// The skin is one 64x64 (or 64x32) texture, and the window draws the player
// from it: the face for the account row, and the body for the Skins page.
QPixmap rounded_skin_face(const QImage& face, int size) {
  QPixmap result(size, size);
  result.fill(Qt::transparent);
  QPainter painter(&result);
  painter.setRenderHint(QPainter::Antialiasing);
  QPainterPath clip;
  clip.addRoundedRect(QRectF(0, 0, size, size), 8, 8);
  painter.setClipPath(clip);
  painter.drawImage(QRect(0, 0, size, size), face);
  return result;
}

QImage skin_face(const QImage& texture) {
  if (texture.isNull() || texture.width() < 64 || texture.height() < 32) return QImage();
  QImage face = texture.copy(8, 8, 8, 8).convertToFormat(QImage::Format_ARGB32);
  if (texture.height() >= 64) {
    const QImage hat = texture.copy(40, 8, 8, 8).convertToFormat(QImage::Format_ARGB32);
    QPainter painter(&face);
    painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
    painter.drawImage(0, 0, hat);
  }
  return face;
}

QImage skin_body(const QImage& texture, bool slim, bool back) {
  if (texture.width() != 64 || (texture.height() != 32 && texture.height() != 64)) return {};
  const bool modern = texture.height() == 64;
  const int arm = slim && modern ? 3 : 4;
  QImage canvas(16, 32, QImage::Format_ARGB32);
  canvas.fill(Qt::transparent);
  QPainter painter(&canvas);
  auto part = [&](int u, int v, int w, int h, int x, int y, bool flip = false) {
    const int depth = h == 8 ? 8 : 4;
    auto face = texture.copy(u + (back ? depth + w : 0), v, w, h);
    painter.drawImage(back ? 16 - x - w : x, y, flip ? face.mirrored(true, false) : face);
  };
  part(8, 8, 8, 8, 4, 0);
  part(40, 8, 8, 8, 4, 0);
  part(20, 20, 8, 12, 4, 8);
  part(44, 20, arm, 12, 4 - arm, 8);
  part(4, 20, 4, 12, 4, 20);
  if (modern) {
    part(36, 52, arm, 12, 12, 8);
    part(20, 52, 4, 12, 8, 20);
    part(20, 36, 8, 12, 4, 8);
    part(44, 36, arm, 12, 4 - arm, 8);
    part(52, 52, arm, 12, 12, 8);
    part(4, 36, 4, 12, 4, 20);
    part(4, 52, 4, 12, 8, 20);
  } else {
    part(44, 20, arm, 12, 12, 8, true);
    part(4, 20, 4, 12, 8, 20, true);
  }
  painter.end();
  return canvas;
}

// The window. It is one QMainWindow with a rail and seven pages, and it never
// does work of its own: every action is one Nebula.Core command.
class CaptionStrip final : public QWidget {
 public:
  explicit CaptionStrip(QWidget* owner) : QWidget(owner) {}

 protected:
  void mousePressEvent(QMouseEvent* event) override {
    if (event->button() == Qt::LeftButton && window()->windowHandle() != nullptr) {
      window()->windowHandle()->startSystemMove();
    }
  }

  void mouseDoubleClickEvent(QMouseEvent* event) override {
    if (event->button() == Qt::LeftButton) {
      if (window()->isMaximized()) window()->showNormal();
      else window()->showMaximized();
    }
  }
};

class LauncherWindow final : public QMainWindow {
 public:
  using Call = std::function<int32_t(std::string_view, const std::string&, std::string&)>;
  using Quit = std::function<void()>;

  LauncherWindow(Call call, Quit on_quit)
      : call_(std::move(call)), on_quit_(std::move(on_quit)) {
    setWindowTitle("Nebula");
    setWindowIcon(brand_icon());
    setWindowFlag(Qt::FramelessWindowHint);
    resize(1240, 780);
    setMinimumSize(940, 600);
    network_ = new QNetworkAccessManager(this);

    auto* central = new QWidget();
    auto* chrome = new QVBoxLayout(central);
    chrome->setContentsMargins(1, 1, 1, 1);
    chrome->setSpacing(0);
    caption_ = build_caption();
    chrome->addWidget(caption_);
    auto* body = new QWidget();
    body->setObjectName("launcherBody");
    chrome->addWidget(body, 1);
    auto* shell = new QHBoxLayout(body);
    shell->setContentsMargins(0, 0, 0, 0);
    shell->setSpacing(0);
    navigation_ = build_navigation();
    navigation_->setParent(body);
    navigation_->hide();
    auto* bar = new QWidget();
    bar->setObjectName("routeBar");
    bar->setFixedWidth(72);
    auto* links = new QVBoxLayout(bar);
    links->setContentsMargins(7, 14, 7, 9);
    links->setSpacing(7);
    auto* routeMark = new QLabel(bar);
    routeMark->setAlignment(Qt::AlignCenter);
    routeMark->setPixmap(brand_icon().pixmap(QSize(23, 23), devicePixelRatioF()));
    links->addWidget(routeMark);
    links->addSpacing(10);
    for (int i : {0, 8, 3, 2, 1, 5}) {
      if (i == 5) links->addStretch();
      auto* b = button(QString());
      b->setObjectName("iconRoute");
      b->setFixedSize(54, 50);
      const QString name = nav_[i]->text();
      b->setAccessibleName(name);
      b->setToolTip(name);
      b->setIcon(route_icon(i));
      b->setIconSize(QSize(28, 28));
      b->setCheckable(true);
      b->setProperty("route", i);
      routes_.push_back(b);
      QObject::connect(b, &QPushButton::clicked, this, [this, i] { set_page(i); });
      links->addWidget(b, 0, Qt::AlignHCenter);
    }
    shell->addWidget(bar);
    auto* main = new QWidget();
    auto* layout = new QVBoxLayout(main);
    shell->addWidget(main, 1);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    pages_ = new QStackedWidget();
    pages_->addWidget(build_home());
    auto* news = new QWidget();
    auto* news_layout = new QVBoxLayout(news);
    news_layout->setContentsMargins(30, 22, 30, 22);
    news_layout->addWidget(page_header("", "News", ""));
    auto* release_state = build_news();
    release_state->setParent(news);
    release_state->hide();
    news_layout->addStretch();
    pages_->addWidget(news);
    auto* versions = new QWidget();
    auto* version_layout = new QVBoxLayout(versions);
    version_layout->setContentsMargins(28, 24, 28, 24);
    auto* edition = new HomeSurface(local_cover());
    edition->setMinimumHeight(320);
    auto* edition_layout = new QVBoxLayout(edition);
    edition_layout->setContentsMargins(28, 22, 28, 25);
    edition_layout->addStretch();
    edition_layout->addWidget(text_label("1.8.9", "coverTitle"));
    auto* version_play = button("Play", true);
    version_play->setObjectName("play");
    version_play->setFixedSize(132, 44);
    QObject::connect(version_play, &QPushButton::clicked, this, [this] { play_->click(); });
    edition_layout->addWidget(version_play, 0, Qt::AlignLeft);
    version_layout->addWidget(edition, 1);
    auto* version_state = build_versions();
    version_state->setParent(versions);
    version_state->hide();
    pages_->addWidget(versions);
    pages_->addWidget(build_servers());
    pages_->addWidget(build_skins());
    pages_->addWidget(build_settings());
    pages_->addWidget(build_about());
    pages_->addWidget(page_of(installation_));
    pages_->addWidget(build_accounts());
    layout->addWidget(pages_, 1);
    dock_ = build_launch_dock();

    layout->addWidget(dock_);
    grip_ = new QSizeGrip(central);
    grip_->setFixedSize(14, 14);
    chrome->addWidget(grip_, 0, Qt::AlignRight);
    setCentralWidget(central);
    auto* feedback = statusBar();
    feedback->setSizeGripEnabled(false);
    feedback->hide();
    QObject::connect(feedback, &QStatusBar::messageChanged, feedback,
                     [feedback](const QString& message) { feedback->setVisible(!message.isEmpty()); });
    set_page(0);

    auto* capture = new QShortcut(QKeySequence(Qt::Key_F2), this);
    capture->setAutoRepeat(false);
    QObject::connect(capture, &QShortcut::activated, this, [this] {
      const QString filename = QDateTime::currentDateTime().toString("/yyyy-MM-dd_HH-mm-ss-zzz.png");
      if (statusBar()->currentMessage() == "Screenshot saved") statusBar()->clearMessage();
      const QPixmap snapshot = grab();
      for (const auto location : {QStandardPaths::PicturesLocation, QStandardPaths::AppLocalDataLocation}) {
        const QString root = QStandardPaths::writableLocation(location);
        const QString folder = root + QStringLiteral("/Nebula/Screenshots");
        if (!root.isEmpty() && QDir().mkpath(folder) && snapshot.save(folder + filename, "PNG")) {
          statusBar()->showMessage("Screenshot saved", 1700);
          return;
        }
      }
      statusBar()->showMessage(QStringLiteral("Could not save screenshot. Check disk space and folder permissions."), 5000);
    });
    timer_ = new QTimer(this);
    timer_->setInterval(400);
    QObject::connect(timer_, &QTimer::timeout, this, [this] { poll(); });
    timer_->start();
    auto* server_timer = new QTimer(this);
    server_timer->setInterval(30000);
    QObject::connect(server_timer, &QTimer::timeout, this, [this] { refresh_visible_servers(); });
    server_timer->start();
  }

  LauncherWindow(const LauncherWindow&) = delete;
  LauncherWindow& operator=(const LauncherWindow&) = delete;

  void apply_state(const JsonValue& state) {
    state_ = state;
    const JsonValue& account = node("account");
    const JsonValue& client = node("client");
    const JsonValue& java = node("java");
    const JsonValue& profile = node("profile");
    const JsonValue& integrity = node("integrity");
    const JsonValue& run = node("run");
    const JsonValue& skins = node("skins");
    const JsonValue& servers = node("servers");
    const JsonValue& last = node("lastLaunch");
    const JsonValue& sign_in = node("signIn");

    const bool signed_in = flag(account, "signedIn", false);
    const QString player = signed_in ? field(account, "name") : QStringLiteral("Not signed in");
    hero_account_->setText(player);
    const bool nebula_account = field(account, "accountType") == "nebula";
    const QString skin_uuid = signed_in && !nebula_account ? field(account, "uuid") : QString();
    const bool avatar_identity_changed = skin_uuid != avatar_profile_uuid_;
    if (avatar_identity_changed) {
      avatar_profile_uuid_ = skin_uuid;
      avatar_cache_checked_.clear();
      avatar_profile_requested_ = false;
      avatar_profile_skin_.clear();
      account_skin_url_.clear();
    }
    QString skin_url = skin_uuid.isEmpty() ? QString() : trusted_skin_url(field(account, "skin"));
    if (skin_url.isEmpty()) skin_url = avatar_profile_skin_;
    if (!skin_uuid.isEmpty() && skin_url.isEmpty() && !avatar_profile_requested_) {
      fetch_official_avatar(skin_uuid);
    }
    hero_face_->setToolTip(nebula_account ? "Offline account avatar"
                                        : (skin_url.isEmpty() ? "No official skin on this session"
                                                              : "Official Minecraft skin"));
    if (avatar_identity_changed || !signed_in || hero_face_->pixmap().isNull()) {
      hero_face_->setText(signed_in ? player.left(1).toUpper() : QStringLiteral("N"));
      top_face_->clear();
      top_face_->hide();
      if (skin_url.isEmpty()) account_skin_url_.clear();
    }
    if (!skin_uuid.isEmpty() && hero_face_->pixmap().isNull()) {
      QString key = skin_uuid.toLower();
      key.remove('-');
      static const QRegularExpression uuid_pattern(QStringLiteral("^[0-9a-f]{32}$"));
      if (uuid_pattern.match(key).hasMatch() && avatar_cache_checked_ != key) {
        avatar_cache_checked_ = key;
        QFile file(qEnvironmentVariable("LOCALAPPDATA") + "/Nebula/Avatars/" + key + ".png");
        if (file.open(QIODevice::ReadOnly) && file.size() <= 65536) {
          const QImage face = skin_face(QImage::fromData(file.readAll(), "PNG"));
          if (!face.isNull()) {
            hero_face_->setPixmap(rounded_skin_face(face, hero_face_->width()));
            top_face_->setPixmap(rounded_skin_face(face, top_face_->width()));
            top_face_->show();
          }
        }
      }
    }
    top_account_->setText(player);
    hero_sign_in_->setVisible(!signed_in);
    manage_account_->setVisible(signed_in);
    // The offline account form: a nickname alone, no password, and it is hidden
    // once either identity is signed in, so one window shows one way in at a
    // time.
    if (named_nick_ != nullptr) {
      named_nick_->setVisible(!signed_in);
      named_button_->setVisible(!signed_in);
      named_error_->setVisible(!signed_in);
    }
    // The form follows Core's own state: a refusal is shown under the form
    // until the next attempt, and the nickname stays editable.
    const JsonValue& named_sign_in = node("namedSignIn");
    if (named_button_ != nullptr) {
      const QString detail = field(named_sign_in, "detail");
      named_button_->setEnabled(true);
      named_button_->setText(QStringLiteral("Sign in"));
      named_nick_->setEnabled(true);
      named_error_->setText(signed_in ? QString() : detail);
    }
    menu_sign_in_->setVisible(!signed_in);
    menu_refresh_->setVisible(signed_in);
    menu_sign_out_->setVisible(signed_in);
    // The product is free: a signed-in account plays, and nothing of it is
    // checked before the button works.
    const QString account_detail = signed_in ? (nebula_account ? QStringLiteral("Offline account") : QStringLiteral("Minecraft Java Edition"))
                                             : field(sign_in, "detail");
    hero_account_detail_->setText(account_detail);
    hero_status_copy_->setText(signed_in ? field(account, "name") + " · Minecraft 1.8.9"
                                        : "Minecraft 1.8.9 · Stein Loader");

    const QString client_version = field(client, "version");
    const bool client_installed = flag(client, "installed", false);
    const bool client_healthy = flag(client, "healthy", false);
    const bool prepared = flag(profile, "prepared", false);
    const bool running = flag(run, "running", false);
    const bool busy = flag(run, "busy", false);
    const bool failed = flag(run, "failed", false);
    const int percent = number(run, "percent", 0);
    const QString stage = field(run, "stage");
    // A launch is one run: while it prepares, Core answers running with the
    // step it is on, and only after the preparation does it name the game
    // itself. Presenting a preparation as "Minecraft is running" hid the bar
    // and the Cancel button for the one part of a run that can be stopped.
    const bool running_game = running && (stage == "running" || stage == "done");
    const bool preparing = running && !running_game;
    const bool working = busy || preparing;
    const bool java_found = flag(java, "found", false);
    const QString java_version = field(java, "version");

    // --- the hero ---------------------------------------------------------
    hero_client_->setText(client_version.isEmpty() ? QString() : "v" + client_version);
    hero_client_->setVisible(!client_version.isEmpty());
    qApp->setProperty("homeMotion", flag(state_, "animations", true));
    const bool ready = prepared && client_healthy && java_found && client_installed && signed_in;
    QString status = QStringLiteral("Sign in with Microsoft or use an offline nickname");
    if (signed_in) status = QStringLiteral("Play will prepare this profile");
    if (running_game) status = QStringLiteral("Minecraft is running");
    else if (working) status = QStringLiteral("Preparing Minecraft…");
    else if (failed) status = QStringLiteral("Last launch failed");
    else if (!client_installed) status = QStringLiteral("Play will install Nebula Client");
    else if (!java_found) status = QStringLiteral("Java 25 is required");
    else if (!client_healthy) status = QStringLiteral("Check the client files");
    else if (ready) status = QStringLiteral("Ready to play");
    hero_status_->setText(status);
    set_dot(hero_dot_, running_game || (ready && !working && !failed));


    // --- the run bar ------------------------------------------------------
    stage_->setText(stage == "launch" ? QStringLiteral("Starting Minecraft…")
                    : stage == "client" ? QStringLiteral("Installing Nebula Client…")
                                        : QStringLiteral("Preparing Minecraft…"));
    percent_label_->setText(QString::number(percent) + "%");

    progress_detail_->setText("You can cancel while the launcher prepares your game.");
    run_diagnostics_->setText(failed || working ? detail_field(run, "detail") : QString());
    run_diagnostics_->setVisible(!run_diagnostics_->text().isEmpty());
    const bool waiting = working && percent <= 0;
    if (bar_->maximum() != (waiting ? 0 : 100)) bar_->setRange(0, waiting ? 0 : 100);
    if (waiting || !working || !flag(state_, "animations", true)) {
      progress_motion_->stop();
      if (!waiting) bar_->setValue(qBound(0, percent, 100));
    } else {
      const int target = qBound(0, percent, 100);
      if (progress_motion_->endValue().toInt() != target || bar_->value() < 0) {
        progress_motion_->stop();
        progress_motion_->setStartValue(qMax(0, bar_->value()));
        progress_motion_->setEndValue(target);
        progress_motion_->start();
      }
    }
    percent_label_->setVisible(!waiting);
    progress_card_->setVisible(working);
    // Cancel stops a preparation between two files; it cannot stop the game,
    // which is the player's own process. Presenting it as Stop was a lie.
    cancel_->setVisible(working);
    play_->setEnabled(signed_in && !running && !busy);
    play_->setText(running_game
                       ? QStringLiteral("Minecraft is running")
                       : (working ? QStringLiteral("Preparing…") : QStringLiteral("Play")));
    home_play_->setEnabled(play_->isEnabled());
    home_play_->setText(running_game ? QStringLiteral("Running") : play_->text());
    play_hint_->setText(
        running_game
            ? QStringLiteral("The launcher can be closed: the game keeps running")
            : (working
                   ? QStringLiteral("Cancel after the current file")
                   : (signed_in
                          ? QStringLiteral("Playing as ") + player
                          : QStringLiteral("Play installs what is missing, then starts the game"))));
    shortcuts_->setVisible(!working && (!failed || failure_dismissed_));
    QString failure = failed ? detail_field(run, "detail") : QString();
    if (failed && failure.isEmpty()) failure = QStringLiteral("Check the game files and try again.");
    if (!failed) {
      banner_->hide();
      dismissed_failure_.clear();
      failure_dismissed_ = false;
    } else if (!failure_dismissed_ || failure != dismissed_failure_) {
      banner_title_->setText(QStringLiteral("Minecraft could not start"));
      banner_text_->setText("Check the game files and try again.");
      banner_->show();
    }


    // --- the four tiles ---------------------------------------------------
    set_pill(client_state_,
             client_installed ? (client_healthy ? QStringLiteral("Ready") : QStringLiteral("Broken"))
                              : QStringLiteral("Missing"),
             client_installed && client_healthy ? "pill" : "pillOff");
    client_value_->setText(client_version.isEmpty() ? QStringLiteral("Not installed")
                                                   : "Nebula Client " + client_version);
    client_sub_->setText(field(client, "detail"));
    {
      const int mismatched = number(client, "filesMismatched", 0);
      const int missing = number(client, "filesMissing", 0);
      const int extra = number(client, "filesExtra", 0);
      if (client_installed && (mismatched > 0 || missing > 0 || extra > 0)) {
        client_sub_->setText(QString::number(mismatched) + " changed, " +
                              QString::number(missing) + " missing and " +
                              QString::number(extra) + " extra in the client package");
      }
    }
    client_action_->setVisible(!client_installed || !client_healthy);
    client_action_->setText(busy && stage == "client" ? QStringLiteral("Installing…")
                                                     : QStringLiteral("Install client"));
    client_action_->setEnabled(!working && !running_game);

    const QString integrity_status = field(integrity, "status");
    set_pill(integrity_state_,
             integrity_status == "ok" ? QStringLiteral("OK")
                                      : (integrity_status == "mismatch" ? QStringLiteral("Mismatch")
                                                                        : QStringLiteral("Not checked")),
             integrity_status == "ok" ? "pill"
                                      : (integrity_status == "mismatch" ? "pillOff" : "pillMuted"));
    integrity_value_->setText(field(integrity, "detail"));

    set_pill(java_state_, java_found ? "Java " + java_version : QStringLiteral("Missing"),
             java_found ? "pill" : "pillOff");
    java_value_->setText(java_found ? QStringLiteral("Java 25 is ready")
                                   : QStringLiteral("Java 25 is not installed"));
    java_sub_->setText(java_found ? QStringLiteral("Minecraft 1.8.9 on Stein Loader runs on Java 25")
                                  : QStringLiteral("Downloaded from Stein's official release "
                                                   "into the 1.8.9-SteinLoader version"));
    java_problem_->setText(detail_field(java, "problem"));
    java_problem_->setVisible(!java_found);
    const QString javaPath = QDir::toNativeSeparators(field(java, "path"));
    java_path_->setToolTip(javaPath);
    java_path_->setText(java_path_->fontMetrics().elidedText(javaPath, Qt::ElideMiddle,
                                                            qMax(80, java_path_->width() - 4)));
    const bool installing_java = working && stage == "java";
    java_install_->setVisible(!java_found);
    java_install_->setText(installing_java ? QStringLiteral("Installing Java 25…")
                                           : QStringLiteral("Install Java 25"));
    java_install_->setEnabled(!working && !running_game);
    java_choose_->setVisible(!java_found);
    java_choose_->setEnabled(!working && !running_game);
    set_java_->setText(java_found ? QStringLiteral("Java 25 · ") + java_version
                                  : QStringLiteral("Not found"));
    set_java_path_->setText(field(java, "path"));
    set_java_install_->setVisible(!java_found);
    set_java_install_->setText(installing_java ? QStringLiteral("Installing…")
                                               : QStringLiteral("Install Java 25"));
    set_java_install_->setEnabled(!working && !running_game);
    set_java_choose_->setVisible(!java_found);
    set_java_choose_->setEnabled(!working && !running_game);

    const QString game_dir = field(state_, "gameDir");
    sync_palette(game_dir);
    folder_value_->setText(game_dir);
    folder_sub_->setText(game_dir.isEmpty()
                             ? QStringLiteral("The game folder is not known yet")
                             : QStringLiteral("Worlds, mods and screenshots live here"));
    set_game_dir_->setText(game_dir);

    set_platform_->setText(field(state_, "platform"));
    set_install_dir_->setText(field(state_, "installDir"));
    set_log_file_->setText(field(state_, "logFile"));
    set_integrity_->setText(field(integrity, "status") + " · " + field(integrity, "detail"));
    launcher_version_->setText("Launcher " + field(state_, "launcherVersion"));
    about_launcher_->setText("Launcher " + field(state_, "launcherVersion"));
    about_client_->setText(client_version.isEmpty() ? QStringLiteral("not installed") : client_version);
    about_game_->setText("Minecraft 1.8.9 · Stein Loader " + field(profile, "stein") + " · " +
                         game_dir);

    const bool waiting_sign_in = field(sign_in, "state") == "waiting";
    hero_sign_in_->setText(waiting_sign_in ? QStringLiteral("Cancel sign-in")
                                          : QStringLiteral("Sign in with Microsoft"));
    menu_sign_in_->setText(waiting_sign_in ? QStringLiteral("Cancel sign-in")
                                          : QStringLiteral("Add Microsoft account"));

    // --- the last launch --------------------------------------------------
    if (flag(last, "present", false)) {
      last_card_->setVisible(true);
      last_at_->setText(field(last, "at"));
      last_mode_->setText(field(last, "mode"));
      last_client_->setText(field(last, "client"));
      last_exit_->setText(flag(last, "exited", false)
                              ? QString::number(number(last, "exitCode", 0))
                              : QStringLiteral("still running"));
      const long long uptime = last.integer_or("uptimeMs", 0);
      last_uptime_->setText(flag(last, "exited", false)
                                ? QString::number(uptime / 1000) + " s"
                                : QStringLiteral("-"));
    } else {
      last_card_->setVisible(false);
    }

    // --- versions ---------------------------------------------------------
    profile_name_->setText(field(profile, "name"));
    profile_sub_->setText("Minecraft " + field(profile, "minecraft") + " · Stein Loader " +
                          field(profile, "stein"));
    set_pill(profile_state_, prepared ? QStringLiteral("Prepared") : QStringLiteral("Not prepared"),
             prepared ? "pill" : "pillMuted");
    profile_dir_->setText(field(profile, "dir"));
    versions_list_->clear();
    auto add_version = [this](const QString& name, const QString& note, bool installed) {
      auto* item = new QListWidgetItem(name + "   ·   " + note);
      item->setForeground(installed ? QColor(0xe8, 0xee, 0xf7) : QColor(0x8b, 0x99, 0xac));
      versions_list_->addItem(item);
    };
    add_version("Minecraft 1.8.9", "the version this launcher prepares", true);
    add_version("1.8.9-SteinLoader " + field(profile, "stein"),
                prepared ? QStringLiteral("prepared on disk") : QStringLiteral("not prepared"),
                prepared);

    // --- servers ----------------------------------------------------------
    const JsonValue* list = servers.get("list");
    QStringList ids;
    QStringList signature;
    if (list != nullptr && list->is_array()) {
      for (const auto& entry : list->array) {
        ids << field(entry, "id");
        signature << field(entry, "id") << field(entry, "name") << field(entry, "address")
                  << field(entry, "checkedAt") << field(entry, "motd") << field(entry, "favicon")
                  << QString::number(number(entry, "players", 0)) << QString::number(number(entry, "max", 0))
                  << QString::number(flag(entry, "online", false));
      }
    }
    if (ids != server_ids_) {
      server_ids_ = ids;
      if (!ids.isEmpty()) QTimer::singleShot(0, this, [this] { refresh_visible_servers(true); });
    }
    if (signature != server_rows_signature_) {
      server_rows_signature_ = signature;
      const auto* current_row = servers_list_->currentItem();
      const QString selected_server = current_row ? current_row->data(Qt::UserRole).toString() : QString();
      servers_list_->clear();
      saved_->clear();
      if (list != nullptr && list->is_array()) {
        for (const JsonValue& entry : list->array) {
          if (!entry.is_object()) continue;
          const bool checked = flag(entry, "checked", false);
          const bool online = flag(entry, "online", false);
          const QString address = field(entry, "address");
          const QString name = field(entry, "name");
          const QString title = name.isEmpty() ? address : name;
          auto* item = new QListWidgetItem(title);
          item->setData(Qt::UserRole, field(entry, "id"));
          item->setData(Qt::AccessibleTextRole, title);
          item->setToolTip(address);
          servers_list_->addItem(item);
          if (!selected_server.isEmpty() && item->data(Qt::UserRole).toString() == selected_server) {
            servers_list_->setCurrentItem(item);
          }
          auto* shortcut = new QListWidgetItem(saved_);
          shortcut->setData(Qt::AccessibleTextRole, title);
          shortcut->setToolTip(address);
          shortcut->setData(Qt::UserRole, address);
          shortcut->setSizeHint(QSize(0, 88));

          auto* row = new QWidget();
          row->setObjectName("serverRow");
          row->setAttribute(Qt::WA_TransparentForMouseEvents);
          auto* grid = new QGridLayout(row);
          grid->setContentsMargins(9, 7, 9, 7);
          grid->setHorizontalSpacing(7);
          grid->setVerticalSpacing(2);
          grid->setColumnStretch(0, 1);

          auto* heading = text_label(title, "label");
          heading->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
          heading->setTextFormat(Qt::PlainText);
          grid->addWidget(heading, 0, 0);
          auto* address_text = text_label(address, "hint");
          address_text->setTextFormat(Qt::PlainText);
          address_text->setToolTip(address.toHtmlEscaped());
          address_text->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
          grid->addWidget(address_text, 1, 0);

          QString description = field(entry, "motd");
          description.remove(QRegularExpression(QStringLiteral("§.")));
          description = description.simplified().left(180);
          if (!description.isEmpty()) {
            auto* detail = text_label(description, "hint", true);
            detail->setTextFormat(Qt::PlainText);
            detail->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
            detail->setAlignment(Qt::AlignLeft | Qt::AlignTop);
            const QFontMetrics metrics = detail->fontMetrics();
            const int width = 170;
            int split = 0;
            for (int space = description.indexOf(' '); space >= 0; space = description.indexOf(' ', space + 1)) {
              if (metrics.horizontalAdvance(description.left(space)) > width) break;
              split = space;
            }
            QString preview = metrics.elidedText(description, Qt::ElideRight, width);
            const bool two_lines = split > 0 && preview != description;
            if (two_lines) {
              preview = description.left(split) + '\n' +
                  metrics.elidedText(description.mid(split + 1), Qt::ElideRight, width);
            }
            detail->setWordWrap(false);
            detail->setText(preview);
            const int height = metrics.lineSpacing() * (two_lines ? 2 : 1) + 6;
            detail->setMinimumHeight(height);
            grid->addWidget(detail, 2, 0, 1, 2);
            shortcut->setSizeHint(QSize(0, 88 + height));
            shortcut->setToolTip(QStringLiteral("<div style='white-space:pre-wrap'>") +
                                 (address + "\n" + description).toHtmlEscaped() + "</div>");
          }
          const QString status = !checked ? QStringLiteral("Unchecked") :
              online ? QStringLiteral("%1 / %2").arg(number(entry, "players", 0)).arg(number(entry, "max", 0)) :
              QStringLiteral("Offline");
          auto* counters = text_label(status, "hint");
          if (online) counters->setObjectName("serverPlayerCount");
          grid->addWidget(counters, 0, 1, Qt::AlignRight);

          auto* avatar = new QLabel();
          avatar->setObjectName("serverAvatar");
          avatar->setAlignment(Qt::AlignCenter);
          avatar->setFixedSize(43, 43);
          QPixmap icon;
          const QString favicon = field(entry, "favicon");
          const QString prefix = QStringLiteral("data:image/png;base64,");
          if (favicon.startsWith(prefix) && favicon.size() <= 32768) {
            const QByteArray bytes = QByteArray::fromBase64(favicon.mid(prefix.size()).toLatin1());
            if (bytes.size() >= 33 && bytes.left(8).toHex() == "89504e470d0a1a0a" &&
                bytes.mid(12, 12).toHex() == "494844520000004000000040") {
              icon.loadFromData(bytes, "PNG");
            }
          }
          avatar->setPixmap(icon.isNull() ? route_icon(3).pixmap(25, 25) :
                            icon.scaled(40, 40, Qt::KeepAspectRatio, Qt::SmoothTransformation));
          grid->addWidget(avatar, 1, 1, Qt::AlignRight | Qt::AlignTop);
          saved_->setItemWidget(shortcut, row);
        }
      }
      servers_list_->setVisible(servers_list_->count() != 0);
      servers_empty_->setVisible(servers_list_->count() == 0);
      filter_home_servers();
    }

    // --- skins ------------------------------------------------------------
    const bool linked = flag(skins, "linked", false);
    const QString skins_status = field(skins, "status");
    set_pill(skins_state_, linked ? QStringLiteral("Connected") : QStringLiteral("Not connected"),
             linked ? "pill" : "pillMuted");
    skins_name_->setText(linked ? field(skins, "name") : QStringLiteral("Nebula Skins"));
    skins_uuid_->setText(field(skins, "uuid"));
    skins_uuid_->setVisible(!field(skins, "uuid").isEmpty());
    skins_hint_->setText(field(skins, "detail"));
    skins_connect_->setVisible(!linked && skins_status != "waiting");
    skins_cancel_->setVisible(skins_status == "waiting");
    skins_disconnect_->setVisible(linked);
    skins_code_->setText(field(skins, "code"));
    skins_code_row_->setVisible(!field(skins, "code").isEmpty());
    skins_address_->setText(field(skins, "url"));
    skins_address_->setVisible(!field(skins, "url").isEmpty());
    skins_upload_->setEnabled(chosen_skin_ready_ && !chosen_skin_base64_.empty() && linked);
    skins_delete_->setEnabled(linked);
    skins_history_->clear();
    const JsonValue* entries = skins.get("history");
    if (entries != nullptr && entries->is_array()) {
      for (const JsonValue& entry : entries->array) {
        if (!entry.is_object()) continue;
        const bool current = flag(entry, "current", false);
        auto* item = new QListWidgetItem(
            (current ? QStringLiteral("current   ·   ") : QString()) + field(entry, "model") +
            "   ·   " +
            (current ? QStringLiteral("in use") : field(entry, "updatedAt")));
        item->setData(Qt::UserRole, field(entry, "url"));
        skins_history_->addItem(item);
      }
    }
    skins_history_empty_->setVisible(skins_history_->count() == 0);
    const JsonValue* current_skin = skins.get("skin");
    if (current_skin != nullptr && current_skin->is_object()) {
      const QString url = field(*current_skin, "url");
      if (url != current_skin_url_ && !url.isEmpty()) {
        current_skin_url_ = url;
        load_texture(url, [this](const QImage& texture) {
          const QImage face = skin_face(texture);
          if (!face.isNull()) {
            skins_face_->setPixmap(QPixmap::fromImage(face).scaled(64, 64, Qt::KeepAspectRatio,
                                                                   Qt::FastTransformation));
          }
          if (!chosen_skin_ready_) show_skin(texture, field(node("skins"), "model") == "slim");
        });
      }
    } else {
      if (!chosen_skin_ready_) show_skin({}, false);
    }
    if (!skin_url.isEmpty() && skin_url != account_skin_url_) {
      account_skin_url_ = skin_url;
      load_texture(account_skin_url_, [this, skin_url](const QImage& texture) {
        if (skin_url != account_skin_url_) return;
        const QImage face = skin_face(texture);
        if (face.isNull()) return;
        hero_face_->setPixmap(rounded_skin_face(face, hero_face_->width()));
        hero_face_->setVisible(true);
        top_face_->setPixmap(rounded_skin_face(face, top_face_->width()));
        top_face_->setVisible(true);
      });
    }

    // --- settings ---------------------------------------------------------
    set_game_dir_->setText(game_dir);
    const int memory = number(state_, "memoryMB", 2048);
    const int memory_index = memory_combo_->findData(memory);
    if (memory_index >= 0) {
      QSignalBlocker blocker(memory_combo_);
      memory_combo_->setCurrentIndex(memory_index);
    }
    window_width_->setValue(number(state_, "windowWidth", 854));
    window_height_->setValue(number(state_, "windowHeight", 480));
    if (!editing_jvm_) jvm_args_->setText(field(state_, "jvmArgs"));
    {
      QSignalBlocker blocker(animations_);
      animations_->setChecked(flag(state_, "animations", true));
    }
    const int language_index = language_combo_->findData(field(state_, "language"));
    if (language_index >= 0) {
      QSignalBlocker blocker(language_combo_);
      language_combo_->setCurrentIndex(language_index);
    }
    const JsonValue& launcher_info = node("update").get("launcher") != nullptr
                                         ? *node("update").get("launcher")
                                         : empty_object();
    launcher_hint_->setText(field(launcher_info, "message"));
    launcher_latest_->setText(field(launcher_info, "latest"));
    update_launcher_->setVisible(flag(launcher_info, "available", false));
    const JsonValue& client_release = node("update").get("client") != nullptr
                                          ? *node("update").get("client")
                                          : empty_object();
    const auto release_status = [](const JsonValue& release) {
      const QString latest = field(release, "latest");
      const QString message = field(release, "message");
      if (latest.isEmpty() && message.isEmpty()) return QStringLiteral("Ready to check for updates");
      if (latest.isEmpty()) return message;
      return message.isEmpty() ? QStringLiteral("Version ") + latest
                               : QStringLiteral("Version ") + latest + " · " + message;
    };
    news_launcher_->setText(release_status(launcher_info));
    news_client_->setText(release_status(client_release));
    release_button_->setText(flag(launcher_info, "available", false) || flag(client_release, "available", false)
                            ? QStringLiteral("Update available") : QStringLiteral("Release notes"));
    news_launcher_notes_->setText(field(launcher_info, "notes"));
    news_client_notes_->setText(field(client_release, "notes"));

    // The switcher lists every account remembered in launcher.json. Rebuilding
    // it only when the list changed keeps an open drop-down from closing under
    // the player's cursor on every poll.
    const JsonValue* accounts = state_.get("accounts");
    QStringList account_names;
    if (accounts != nullptr && accounts->is_array()) {
      for (const JsonValue& entry : accounts->array) {
        if (!entry.is_object()) continue;
        const QString uuid = field(entry, "uuid");
        if (uuid.isEmpty()) continue;
        account_names << uuid + "\n" + field(entry, "name") + (flag(entry, "active", false) ? "\nactive" : "");
      }
    }
    if (account_names != account_signature_) {
      account_signature_ = account_names;
      QSignalBlocker blocker(account_switch_);
      account_switch_->clear();
      if (accounts != nullptr && accounts->is_array()) {
        for (const JsonValue& entry : accounts->array) {
          if (!entry.is_object()) continue;
          const QString uuid = field(entry, "uuid");
          if (uuid.isEmpty()) continue;
          account_switch_->addItem(field(entry, "name"), uuid);
          if (flag(entry, "active", false)) {
            account_switch_->setCurrentIndex(account_switch_->count() - 1);
          }
        }
      }
      account_switch_->setVisible(account_switch_->count() > 1);
    }

    refresh_accounts_page();
    set_busy(busy);
    setWindowTitle("Nebula · " + player);
  }

 protected:
  void closeEvent(QCloseEvent* event) override {
    if (on_quit_) on_quit_();
    event->accept();
  }

  void resizeEvent(QResizeEvent* event) override {
    QMainWindow::resizeEvent(event);
    const int width = event->size().width();
    if (tile_grid_ != nullptr) tile_grid_->reflow(width >= 1440 ? 4 : 2);
    const int pairs = width >= 1186 ? 2 : 1;
    for (FlowGrid* grid : {version_grid_, skins_grid_}) {
      if (grid != nullptr) grid->reflow(pairs);
    }
  }

 private:
  const JsonValue& node(const char* key) {
    const JsonValue* value = state_.get(key);
    return value != nullptr && value->is_object() ? *value : empty_object();
  }

  // One command on Nebula.Core. The window never talks to a module directly:
  // everything it asks for is the coordinator's own answer.
  int32_t run(std::string_view command, const std::string& args, std::string& answer) {
    if (!call_) return NEBULA_E_STATE;
    return call_(command, args, answer);
  }

  // A command whose refusal is shown on the page and in the status bar. Core
  // answers most actions with the whole state, but run.start and run.cancel
  // answer with their own document; applying those as state used to wipe the
  // account, the pages and the progress out of the window. The authoritative
  // state always comes from `state`.
  // An offline account: the nickname is the whole account, with no password
  // and no service behind it. Core's refusal is shown under the form.
  void sign_in_named() {
    if (named_button_ == nullptr || named_nick_ == nullptr) return;
    const std::string nick = named_nick_->text().trimmed().toStdString();
    if (nick.empty()) {
      named_error_->setText(QStringLiteral("Enter a nickname"));
      return;
    }
    named_error_->setText(QString());
    act("account.login", "{\"nick\":" + nebula::json_quote(nick) + "}");
  }

  bool act(std::string_view command, const std::string& args) {
    std::string answer;
    const int32_t status = run(command, args, answer);
    if (status != NEBULA_OK) {
      std::string message = answer;
      const auto document = nebula::parse_json(answer, nullptr);
      if (document && document->is_object()) message = document->string_or("error", answer);
      if (message.empty()) message = "the launcher refused the command";
      if (command == "account.login" && named_error_ != nullptr) {
        named_error_->setText(qt(message));
        named_button_->setEnabled(true);
        named_button_->setText(QStringLiteral("Sign in"));
      }
      statusBar()->showMessage(qt(message), 8000);
      poll();
      return false;
    }
    const auto document = nebula::parse_json(answer, nullptr);
    std::string message;
    if (document && document->is_object()) message = document->string_or("message");
    const bool waiting = command == "account.signin" || command == "account.cancel" ||
                         command == "skins.connect" || command == "servers.refresh" ||
                         command == "profile.prepare" || command == "client.install" ||
                         command == "java.install" || command == "run.start" ||
                         command == "run.cancel" || command == "update.apply" ||
                         command == "account.refresh";
    poll();
    if (message.empty() && !waiting) {
      if (command == "settings.set") message = "Saved";
      else if (command == "refresh") message = "Checked";
      else if (command == "account.signout") message = "Signed out";
      else if (command == "skins.disconnect") message = "Disconnected";
    }
    if (!message.empty()) statusBar()->showMessage(qt(message), 6000);
    return true;
  }

  // Installing the client needs a signed release. Core keeps that release in the
  // state only after a check, so ask for the check first instead of looking at
  // a field that has never been filled and reporting a false "not configured".
  bool install_client() {
    auto package_of = [this]() -> const JsonValue* {
      const JsonValue* client = node("update").get("client");
      if (client == nullptr || !client->is_object()) return nullptr;
      return client->get("package");
    };
    if (package_of() == nullptr) {
      // The check is a network round trip and Core runs it on its own worker, so
      // the answer arrives in the state the window polls; reading it right here
      // would be reading the state from before the check.
      if (act("update.check", "{\"component\":\"client\"}")) {
        statusBar()->showMessage(
            "checking the client release: press Install client again when it is listed", 8000);
      }
      return false;
    }
    const JsonValue* client = node("update").get("client");
    const JsonValue* package = package_of();
    const std::string latest =
        client != nullptr && client->is_object() ? client->string_or("latest") : std::string();
    if (client == nullptr || package == nullptr || !package->is_object() ||
        package->string_or("url").empty() || latest.empty()) {
      const JsonValue* info = client != nullptr ? client->get("message") : nullptr;
      statusBar()->showMessage(
          info != nullptr && info->is_string()
              ? qt(info->text)
              : qt("no client release is available: the release database lists no client package"),
          8000);
      return false;
    }
    return act("client.install",
               "{\"url\":" + nebula::json_quote(package->string_or("url")) +
                   ",\"sha256\":" + nebula::json_quote(package->string_or("sha256")) +
                   ",\"size\":" + std::to_string(package->integer_or("size", 0)) + "}");
  }

  // Repair rewrites the launcher files that do not match the signed release the
  // last check named. Without a check there is no verified package to repair
  // from, so the check is asked for first and the page says so instead of
  // refusing with a sentence about a digest the launcher does not have yet.
  void repair_launcher() {
    const JsonValue* info = node("update").get("launcher");
    const JsonValue* package =
        info != nullptr && info->is_object() ? info->get("package") : nullptr;
    if (package == nullptr || !package->is_object() || package->string_or("url").empty()) {
      if (act("update.check", "{\"component\":\"launcher\"}")) {
        statusBar()->showMessage(
            "checking the launcher release: press Repair again when it is listed", 8000);
      }
      return;
    }
    if (QMessageBox::question(this, "Repair the installation",
                              "Write the launcher files that do not match the published release "
                              "again?\n\nThe launcher closes while NebulaUpdater.exe repairs "
                              "it, and starts again afterwards. Worlds, mods, screenshots "
                              "and the game folder are not touched.") != QMessageBox::Yes) {
      return;
    }
    act("update.repair",
        "{\"url\":" + nebula::json_quote(package->string_or("url")) +
            ",\"sha256\":" + nebula::json_quote(package->string_or("sha256")) +
            ",\"size\":" + std::to_string(package->integer_or("size", 0)) +
            ",\"version\":" + nebula::json_quote(info->string_or("latest")) + "}");
  }

  // Roll back puts the backup NebulaUpdater.exe kept before the last update
  // back. Core refuses before the window closes when there is no backup, so
  // the sentence is shown instead of a launcher that disappears for nothing.
  void rollback_launcher() {
    if (QMessageBox::question(this, "Roll back the launcher",
                              "Put the backup from the last launcher update back in place?"
                              "\n\nThe launcher closes while NebulaUpdater.exe restores it, "
                              "and starts again afterwards.") != QMessageBox::Yes) {
      return;
    }
    act("update.rollback", "{}");
  }

  // Uninstall removes the launcher's own files and the record, and keeps the
  // game folder: worlds, mods, screenshots and the client's settings are never
  // a target. The launcher does not start again after this.
  void uninstall_launcher() {
    if (QMessageBox::question(this, "Uninstall the launcher",
                              "Close Nebula and remove its own files — Nebula.exe, the "
                              "modules and the update record?\n\nThe game folder, worlds, "
                              "mods, screenshots and the client's settings are not touched. "
                              "Nebula does not start again after this.") != QMessageBox::Yes) {
      return;
    }
    act("update.uninstall", "{}");
  }

  // A Java runtime the player picked themselves. It is checked by starting it:
  // Stein Loader runs Minecraft 1.8.9 on Java 25, and a Java 17 path saved
  // without a check is a launch that fails later with a message about the game.
  void choose_java() {
    const QString file = QFileDialog::getOpenFileName(this, "Choose java.exe", QString(),
                                                     "Java runtime (java.exe)");
    if (file.isEmpty()) return;
    std::string answer;
    if (run("java.detect", "{\"path\":" + nebula::json_quote(file.toStdString()) + "}", answer) !=
        NEBULA_OK) {
      std::string message = answer;
      const auto document = nebula::parse_json(answer, nullptr);
      if (document && document->is_object()) message = document->string_or("error", answer);
      statusBar()->showMessage(
          qt(message.empty() ? std::string("that file is not a Java 25 runtime") : message), 8000);
      return;
    }
    act("settings.set", "{\"javaPath\":" + nebula::json_quote(file.toStdString()) + "}");
  }

  void refresh_visible_servers(bool force = false) {
    if (server_ids_.isEmpty()) return;
    if (!force && (!isVisible() || isMinimized() ||
        (pages_->currentIndex() != 0 && pages_->currentIndex() != 3))) return;
    std::string answer;
    run("servers.refresh", "{}", answer);
  }

  void poll() {
    std::string answer;
    if (run("state", "{}", answer) != NEBULA_OK) return;
    if (answer == last_poll_) {
      // The in-game client can change the shared palette without a Core event.
      sync_palette(field(state_, "gameDir"));
      return;
    }
    const auto document = nebula::parse_json(answer, nullptr);
    if (document && document->is_object()) {
      last_poll_ = std::move(answer);
      apply_state(*document);
    }
  }

  void set_busy(bool busy) {
    if (busy == busy_) return;
    busy_ = busy;
    if (busy) {
      QApplication::setOverrideCursor(Qt::WaitCursor);
    } else {
      while (QApplication::overrideCursor() != nullptr) QApplication::restoreOverrideCursor();
    }
  }

  void set_page(int index) {
    if (index < 0 || index >= static_cast<int>(nav_.size())) return;
    for (int i = 0; i < static_cast<int>(nav_.size()); ++i) nav_[i]->setChecked(i == index);
    pages_->setCurrentIndex(index);
    caption_->show();
    grip_->setVisible(index != 0);
    for (auto* b : routes_) b->setChecked(b->property("route").toInt() == index);
    dock_->hide();
    fade_in(pages_->currentWidget(), flag(state_, "animations", true));
  }

  static QString trusted_skin_url(const QString& text) {
    QUrl url(text);
    if (url.host() != QStringLiteral("textures.minecraft.net") ||
        !url.path().startsWith(QStringLiteral("/texture/")) ||
        !url.userInfo().isEmpty() || url.port() != -1) return {};
    if (url.scheme() == QStringLiteral("http")) url.setScheme(QStringLiteral("https"));
    return url.scheme() == QStringLiteral("https") ? url.toString() : QString();
  }

  void fetch_official_avatar(const QString& account_uuid) {
    QString compact = account_uuid;
    compact.remove('-');
    static const QRegularExpression uuid_pattern(QStringLiteral("^[0-9a-fA-F]{32}$"));
    if (!uuid_pattern.match(compact).hasMatch()) return;
    avatar_profile_requested_ = true;
    QNetworkRequest request{QUrl(QStringLiteral(
        "https://sessionserver.mojang.com/session/minecraft/profile/") + compact)};
    request.setTransferTimeout(8000);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::ManualRedirectPolicy);
    auto* reply = network_->get(request);
    QObject::connect(reply, &QNetworkReply::finished, this, [this, reply, account_uuid] {
      const auto error = reply->error();
      const auto bytes = reply->read(32768);
      reply->deleteLater();
      if (account_uuid != avatar_profile_uuid_ || error != QNetworkReply::NoError) return;
      const auto profile = nebula::parse_json(bytes.toStdString(), nullptr);
      if (!profile || !profile->is_object()) return;
      const auto* properties = profile->get("properties");
      if (properties == nullptr || !properties->is_array()) return;
      for (const auto& property : properties->array) {
        if (property.string_or("name") != "textures") continue;
        const auto encoded = qt(property.string_or("value")).toLatin1();
        if (encoded.size() > 16384) continue;
        const auto decoded = QByteArray::fromBase64(encoded);
        const auto texture = nebula::parse_json(decoded.toStdString(), nullptr);
        const auto* textures = texture ? texture->get("textures") : nullptr;
        const auto* skin = textures ? textures->get("SKIN") : nullptr;
        if (skin == nullptr) continue;
        avatar_profile_skin_ = trusted_skin_url(qt(skin->string_or("url")));
        if (!avatar_profile_skin_.isEmpty()) { last_poll_.clear(); poll(); }
        return;
      }
    });
  }

  void load_texture(const QString& url, std::function<void(const QImage&)> done) {
    if (url.isEmpty()) return;
    QNetworkRequest request{QUrl(url)};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    QNetworkReply* reply = network_->get(request);
    QObject::connect(reply, &QNetworkReply::finished, this, [reply, done]() {
      const QByteArray bytes = reply->readAll();
      reply->deleteLater();
      QImage image;
      if (!image.loadFromData(bytes)) return;
      done(image);
    });
  }

  struct Palette { const char* id; const char* name; const char* accent; const char* base; };
  static constexpr Palette palettes_[] = {
      {"nebula", "Nebula", "#8477f4", "#5749bc"},
      {"deep", "Deep Violet", "#5749bc", "#433a85"},
      {"soft", "Soft Violet", "#bbb1ff", "#6056aa"},
      {"iris", "Iris", "#987bff", "#654fb0"},
      {"mint", "Mint", "#23c6aa", "#146b5f"},
      {"rose", "Rose", "#f5739a", "#9d4665"},
  };

  void apply_palette(int index) {
    if (palette_index_ == index) return;
    palette_index_ = index;
    const auto& selected = palettes_[index];
    const QString accent = qt(selected.accent);
    qApp->setProperty("nebulaAccent", accent);
    QString style = qt(kStyle);
    style.replace("#653BD4", qt(selected.base));
    style.replace("#7950DF", QColor(qt(selected.base)).lighter(120).name());
    style.replace("#135563", QColor(qt(selected.base)).darker(110).name());
    style.replace("#a3a5ff", accent).replace("#AE85FF", accent);
    qApp->setStyleSheet(style);
    for (auto* item : nav_) item->update();
  }

  void sync_palette(const QString& game_dir) {
    palette_path_ = game_dir.isEmpty() ? QString() : QDir(game_dir).filePath("config/nebula/palette.txt");
    if (!palette_path_.isEmpty()) {
      QFile file(palette_path_);
      if (file.open(QIODevice::ReadOnly) && file.size() <= 32) {
        const QByteArray id = file.read(32).trimmed();
        for (int i = 0; i < static_cast<int>(std::size(palettes_)); ++i) {
          if (id == palettes_[i].id) { apply_palette(i); return; }
        }
      }
    }
    apply_palette(0);
  }

  void choose_palette(int index) {
    const QByteArray data = QByteArray(palettes_[index].id) + '\n';
    QSaveFile out(palette_path_);
    if (palette_path_.isEmpty() || !QDir().mkpath(QFileInfo(palette_path_).absolutePath()) ||
        !out.open(QIODevice::WriteOnly) || out.write(data) != data.size() || !out.commit()) {
      statusBar()->showMessage("Could not save the palette in the game folder.", 5000);
      return;
    }
    apply_palette(index);
    statusBar()->showMessage("Shared palette: " + qt(palettes_[index].name), 3000);
  }

  QWidget* build_caption(bool show_title = true) {
    auto* caption = new CaptionStrip(this);
    caption->setObjectName("caption");
    auto* row = new QHBoxLayout(caption);
    row->setContentsMargins(16, 5, 9, 5);
    row->setSpacing(6);
    auto* title = text_label("Nebula Launcher", "hint");
    title->setAttribute(Qt::WA_TransparentForMouseEvents);
    title->setVisible(show_title);
    row->addWidget(title);
    row->addStretch(1);
    auto* minimize = button(QStringLiteral("−"));
    auto* maximize = button(show_title ? QStringLiteral("□") : QString());
    if (!show_title) {
      QPixmap icon(32, 32);
      icon.fill(Qt::transparent);
      QPainter painter(&icon);
      painter.setPen(QPen(QColor("#e0e7ff"), 2));
      painter.drawRect(6, 6, 20, 20);
      painter.end();
      maximize->setIcon(QIcon(icon));
      maximize->setIconSize(QSize(16, 16));
    }
    auto* exit = button(QStringLiteral("×"));
    minimize->setAccessibleName("Minimize window");
    maximize->setAccessibleName("Toggle maximized window");
    exit->setAccessibleName("Close launcher");
    for (auto* control : {minimize, maximize, exit}) {
      control->setObjectName("captionControl");
      control->setFixedSize(32, 32);
      row->addWidget(control);
    }
    exit->setProperty("closeControl", true);
    QObject::connect(minimize, &QPushButton::clicked, this, &QWidget::showMinimized);
    QObject::connect(maximize, &QPushButton::clicked, this, [this] {
      if (isMaximized()) showNormal();
      else showMaximized();
    });
    QObject::connect(exit, &QPushButton::clicked, this, &QWidget::close);
    return caption;
  }

  QWidget* build_navigation() {
    auto* navigation = new QWidget();
    navigation->setObjectName("navigation");
    auto* layout = new QVBoxLayout(navigation);
    navigation->setFixedWidth(176);
    layout->setContentsMargins(12, 19, 12, 16);
    layout->setSpacing(8);

    auto* mark = new QLabel();
    mark->setFixedSize(42, 42);
    mark->setObjectName("markImage");
    mark->setPixmap(brand_icon().pixmap(42, 42));
    auto* brand = new QHBoxLayout();
    brand->setSpacing(8);
    brand->addWidget(mark);
    brand->addWidget(text_label("Nebula", "title"), 1);
    layout->addLayout(brand);
    layout->addSpacing(8);
    const struct {
      NavButton::Glyph glyph;
      const char* name;
    } pages[] = {{NavButton::Glyph::Home, "Home"},
                 {NavButton::Glyph::News, "News"},
                 {NavButton::Glyph::Versions, "Versions"},
                 {NavButton::Glyph::Servers, "Servers"},
                 {NavButton::Glyph::Skins, "Skins"},
                 {NavButton::Glyph::Settings, "Settings"},
                 {NavButton::Glyph::About, "About"},
                 {NavButton::Glyph::Settings, "Diagnostics"},
                 {NavButton::Glyph::Accounts, "Accounts"}};
    for (int index = 0; index < static_cast<int>(std::size(pages)); ++index) {
      auto* item = new NavButton(pages[index].glyph, qt(pages[index].name));
      QObject::connect(item, &QPushButton::clicked, this, [this, index] { set_page(index); });
      nav_.push_back(item);
      item->set_compact(false);
      layout->addWidget(item);
    }
    layout->addStretch(1);
    auto* theme_button = button("Theme");
    theme_button->setStyleSheet("padding: 5px");
    theme_button->setToolTip("Launcher and game palette");
    auto* theme_menu = new QMenu(theme_button);
    theme_menu_ = theme_menu;
    for (int i = 0; i < static_cast<int>(std::size(palettes_)); ++i) {
      auto* action = theme_menu->addAction(qt(palettes_[i].name));
      QObject::connect(action, &QAction::triggered, this, [this, i] { choose_palette(i); });
    }
    theme_button->setMenu(theme_menu);
    layout->addWidget(theme_button);
    auto* account_button = button("Account");
    account_button->setToolTip("Microsoft account");
    account_button->setStyleSheet("padding: 5px");
    auto* account_menu = new QMenu(account_button);
    account_menu_ = account_menu;
    account_button->setMenu(account_menu);
    layout->addWidget(account_button);

    auto* account = new QWidget();
    account->setObjectName("account");
    account->setMinimumWidth(270);
    auto* account_layout = new QVBoxLayout(account);
    account_layout->setContentsMargins(10, 10, 10, 10);
    account_layout->setSpacing(6);
    auto* face_row = new QHBoxLayout();
    face_row->setSpacing(9);
    top_face_ = new QLabel();
    top_face_->setFixedSize(30, 30);
    top_face_->setVisible(false);
    auto* names = new QVBoxLayout();
    names->setSpacing(0);
    top_account_ = new QLabel("Not signed in");
    top_account_->setObjectName("sideName");
    hero_status_copy_ = new QLabel("Minecraft 1.8.9");
    hero_status_copy_->setObjectName("sideHint");
    names->addWidget(top_account_);
    names->addWidget(hero_status_copy_);
    face_row->addWidget(top_face_);
    face_row->addLayout(names, 1);
    account_layout->addLayout(face_row);
    account_switch_ = new QComboBox();
    account_switch_->setVisible(false);
    QObject::connect(account_switch_, &QComboBox::activated, this, [this](int index) {
      const QString uuid = account_switch_->itemData(index).toString();
      if (uuid.isEmpty()) return;
      act("account.switch", "{\"uuid\":" + nebula::json_quote(uuid.toStdString()) + "}");
    });
    account_layout->addWidget(account_switch_);
    menu_sign_in_ = button("Sign in with Microsoft");
    QObject::connect(menu_sign_in_, &QPushButton::clicked, this, [this] {
      act(field(node("signIn"), "state") == "waiting" ? "account.cancel" : "account.signin", "{}");
    });
    menu_refresh_ = button("Renew the session");
    menu_refresh_->setVisible(false);
    QObject::connect(menu_refresh_, &QPushButton::clicked, this,
                     [this] {
                       avatar_profile_requested_ = false;
                       account_skin_url_.clear();
                       act("account.refresh", "{}");
                     });
    menu_sign_out_ = button("Sign out");
    menu_sign_out_->setVisible(false);
    QObject::connect(menu_sign_out_, &QPushButton::clicked, this,
                     [this] { act("account.signout", "{}"); });
    account_layout->addWidget(menu_sign_in_);
    account_layout->addWidget(menu_refresh_);
    account_layout->addWidget(menu_sign_out_);
    auto* account_action = new QWidgetAction(account_menu);
    account_action->setDefaultWidget(account);
    account_menu->addAction(account_action);
    return navigation;
  }

  QWidget* page_of(QWidget* content) {
    auto* page = new QWidget();
    auto* outer = new QVBoxLayout(page);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);
    auto* scroll = new QScrollArea();
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* host = new QWidget();
    auto* host_layout = new QHBoxLayout(host);
    host_layout->setContentsMargins(26, 22, 26, 22);
    host_layout->setSpacing(0);
    content->setMaximumWidth(1180);
    host_layout->addStretch(1);
    host_layout->addWidget(content, 24);
    host_layout->addStretch(1);
    scroll->setWidget(host);
    outer->addWidget(scroll);
    return page;
  }

  QWidget* build_launch_dock() {
    auto* dock = new QWidget();
    dock->setObjectName("launchDock");
    auto* row = new QHBoxLayout(dock);
    row->setContentsMargins(24, 10, 24, 10);
    row->setSpacing(12);
    auto* profile = button("Minecraft 1.8.9");
    profile->setObjectName("launchProfile");
    profile->setMinimumHeight(48);
    profile->setToolTip("Open the Minecraft profile and installation details");
    QObject::connect(profile, &QPushButton::clicked, this, [this] { set_page(2); });
    row->addWidget(profile);
    play_hint_ = text_label("Stein Loader", "hint", true);
    play_hint_->setMinimumWidth(0);
    row->addWidget(play_hint_, 1);
    auto* settings = button("Launch settings");
    settings->setObjectName("quickSettings");
    settings->setMinimumHeight(48);
    QObject::connect(settings, &QPushButton::clicked, this, [this] { set_page(5); });
    row->addWidget(settings);
    play_ = button("Play");
    play_->setObjectName("play");
    play_->setMinimumSize(210, 48);
    play_->setCursor(Qt::PointingHandCursor);
    QObject::connect(play_, &QPushButton::clicked, this, [this] {
      set_page(0);
      act("run.start", "{}");
    });
    row->addWidget(play_);
    return dock;
  }

  void filter_home_servers() {
    const QString query = server_filter_->text().trimmed();
    int matches = 0;
    for (int row = 0; row < saved_->count(); ++row) {
      auto* server = saved_->item(row);
      const bool show = server->data(Qt::AccessibleTextRole).toString().contains(query, Qt::CaseInsensitive) ||
                        server->data(Qt::UserRole).toString().contains(query, Qt::CaseInsensitive);
      server->setHidden(!show);
      if (show) ++matches;
    }
    const bool populated = saved_->count() > 0;
    server_filter_->setVisible(populated);
    server_note_->setText(populated ? "No matches" : "Add a multiplayer address to access it here.");
    server_action_->setText(populated ? "Manage servers" : "+   Add server");
    server_note_->setVisible(matches == 0);
    saved_->setVisible(matches > 0);
  }

  QWidget* build_home() {
    const QPixmap cover = local_cover();
    auto* content = new HomeSurface(cover);
    content->setObjectName("library");
    auto* columns = new QHBoxLayout(content);
    columns->setContentsMargins(0, 0, 0, 0);
    columns->setSpacing(0);

    auto route = [this](const QString& title, int page) {
      auto* action = button(title);
      QObject::connect(action, &QPushButton::clicked, this, [this, page] { set_page(page); });
      return action;
    };
    auto* center = new QVBoxLayout();
    center->setContentsMargins(0, 0, 0, 0);
    center->setSpacing(0);
    auto* top = new CaptionStrip(this);
    top->setObjectName("transparentStrip");
    auto* tabs = new QHBoxLayout(top);
    tabs->setContentsMargins(38, 12, 38, 12);
    tabs->setSpacing(24);

    release_button_ = route("Release notes", 1);
    release_button_->setObjectName("libraryTab");
    tabs->addWidget(release_button_);
    auto* files = button("Game files");
    files->setObjectName("libraryTab");
    QObject::connect(files, &QPushButton::clicked, this, [this] {
      act("shell.open", "{\"which\":\"game\"}");
    });
    tabs->addWidget(files);
    tabs->addStretch();
    auto* options = route("Launch settings", 5);
    options->setObjectName("libraryTab");
    tabs->addWidget(options);
    top->setMinimumHeight(58);
    top->setMaximumHeight(118);

    auto* launch_column = new QVBoxLayout();
    launch_column->setContentsMargins(36, 16, 36, 0);
    launch_column->setSpacing(14);
    center->addLayout(launch_column, 1);
    center->addWidget(top);
    columns->addLayout(center, 62);

    auto* hero = new QWidget();
    hero->setObjectName("gameCover");
    auto* intro = new QVBoxLayout(hero);
    intro->setContentsMargins(0, 10, 0, 8);
    intro->setSpacing(7);
    auto* metadata = new QHBoxLayout();
    auto* mark = new QLabel();
    mark->setPixmap(brand_icon().pixmap(QSize(32, 32), devicePixelRatioF()));
    metadata->addWidget(mark, 0, Qt::AlignLeft);
    metadata->addStretch();
    hero_client_ = text_label("", "buildTag");
    metadata->addWidget(hero_client_);
    intro->addLayout(metadata);
    intro->addStretch(2);
    intro->addWidget(text_label("Nebula Client", "coverTitle"));
    intro->addWidget(text_label("Minecraft Java Edition · 1.8.9", "coverCopy"));
    intro->addSpacing(22);
    auto* state_row = new QHBoxLayout();
    state_row->setSpacing(8);
    hero_dot_ = new QLabel();
    hero_dot_->setFixedSize(9, 9);
    hero_status_ = text_label("", "coverStatus", true);
    state_row->addWidget(hero_dot_);
    state_row->addWidget(hero_status_, 1);
    intro->addLayout(state_row);
    intro->addSpacing(5);
    auto* controls = new QHBoxLayout();
    controls->setSpacing(10);
    home_play_ = button("Launch game");
    home_play_->setObjectName("startGame");
    home_play_->setFixedHeight(47);
    home_play_->setMinimumWidth(145);
    QObject::connect(home_play_, &QPushButton::clicked, this, [this] { play_->click(); });
    controls->addWidget(home_play_);
    auto* version = route("1.8.9   ·   Stein Loader", 2);
    version->setFixedHeight(47);
    version->setObjectName("libraryVersion");
    controls->addWidget(version);
    controls->addStretch();
    intro->addLayout(controls);
    launch_column->addWidget(hero, 7);

    auto* collection = new QWidget();
    collection->setObjectName("collection");
    auto* quick = new QVBoxLayout(collection);
    quick->setContentsMargins(0, 12, 0, 0);
    quick->setSpacing(13);

    auto* shortcuts = new QHBoxLayout();
    shortcuts->setSpacing(13);
    const struct { const char* title; int page; } links[] = {
        {"Servers", 3}, {"Versions", 2}};
    for (int i = 0; i < static_cast<int>(std::size(links)); ++i) {
      auto* tile = new HomeShortcut(qt(links[i].title), links[i].page == 2 ? 2 : 0);
      QObject::connect(tile, &QPushButton::clicked, this,
                       [this, page = links[i].page] { set_page(page); });
      shortcuts->addWidget(tile, 1);
    }
    quick->addLayout(shortcuts, 1);
    shortcuts_ = collection;

    auto* right = new QWidget();
    right->setObjectName("libraryAside");
    auto* side = new QVBoxLayout(right);
    side->setContentsMargins(22, 28, 22, 12);
    side->setSpacing(10);

    side->addSpacing(7);
    auto* profile = new QHBoxLayout();
    profile->setSpacing(10);
    hero_face_ = new QLabel();
    hero_face_->setFixedSize(39, 39);
    hero_face_->setObjectName("accountAvatar");
    hero_face_->setAlignment(Qt::AlignCenter);
    profile->addWidget(hero_face_);
    auto* names = new QVBoxLayout();
    names->setSpacing(2);
    hero_account_ = text_label("", "selectedTab");
    hero_account_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    hero_account_detail_ = text_label("", "libraryHint", true);
    names->addWidget(hero_account_);
    names->addWidget(hero_account_detail_);
    profile->addLayout(names, 1);
    side->addLayout(profile);
    manage_account_ = button("Manage account");
    manage_account_->setMenu(account_menu_);
    side->addWidget(manage_account_);
    hero_sign_in_ = button("Sign in with Microsoft", true);
    side->addWidget(hero_sign_in_);
    QObject::connect(hero_sign_in_, &QPushButton::clicked, this, [this] {
      act(field(node("signIn"), "state") == "waiting" ? "account.cancel" : "account.signin", "{}");
    });
    named_nick_ = new QLineEdit();
    named_nick_->setPlaceholderText("Nickname");
    named_nick_->setMaxLength(16);
    named_button_ = button("Sign in");
    named_error_ = text_label("", "libraryHint", true);
    named_error_->setTextFormat(Qt::PlainText);
    side->addWidget(named_nick_);
    side->addWidget(named_button_);
    side->addWidget(named_error_);
    QObject::connect(named_button_, &QPushButton::clicked, this, [this] { sign_in_named(); });
    QObject::connect(named_nick_, &QLineEdit::returnPressed, this, [this] { sign_in_named(); });
    side->addSpacing(20);
    side->addWidget(text_label("Saved servers", "libraryHead"));
    server_filter_ = new QLineEdit();
    server_filter_->setPlaceholderText("Search servers");
    server_filter_->setClearButtonEnabled(true);
    side->addWidget(server_filter_);
    saved_ = new QListWidget();
    saved_->setObjectName("saved");
    saved_->setMinimumHeight(50);
    saved_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    side->addWidget(saved_, 1);
    server_note_ = text_label("", "libraryHint", true);
    side->addWidget(server_note_);
    server_action_ = route("Manage servers", 3);
    side->addWidget(server_action_);
    auto* spacer = new QWidget();
    spacer->setObjectName("transparentStrip");
    side->addWidget(spacer, 1);
    QObject::connect(saved_->model(), &QAbstractItemModel::rowsInserted, spacer, [spacer] { spacer->hide(); });
    QObject::connect(saved_->model(), &QAbstractItemModel::modelReset, spacer, [spacer] { spacer->show(); });
    auto* resize_grip = new QSizeGrip(right);
    resize_grip->setFixedSize(14, 14);
    side->addWidget(resize_grip, 0, Qt::AlignRight);
    right->setFixedWidth(250);
    columns->addWidget(right);
    QObject::connect(server_filter_, &QLineEdit::textChanged, this, [this] { filter_home_servers(); });
    QObject::connect(saved_, &QListWidget::itemClicked, this, [this](QListWidgetItem* item) {
      servers_list_->setCurrentRow(saved_->row(item));
      set_page(3);
    });
    installation_ = new QWidget();
    auto* status_column = new QVBoxLayout(installation_);
    status_column->setContentsMargins(0, 0, 0, 0);
    status_column->setSpacing(12);


    // --- the run bar ------------------------------------------------------
    progress_card_ = card();
    auto* progress_layout = new QVBoxLayout(progress_card_);
    progress_layout->setContentsMargins(22, 16, 22, 16);
    progress_layout->setSpacing(8);
    auto* progress_head = new QHBoxLayout();
    stage_ = text_label("idle", "label");
    percent_label_ = text_label("0%", "accent");
    progress_head->addWidget(stage_);
    progress_head->addStretch(1);
    progress_head->addWidget(percent_label_);
    progress_layout->addLayout(progress_head);
    bar_ = new QProgressBar();
    bar_->setRange(0, 100);
    progress_motion_ = new QPropertyAnimation(bar_, "value", bar_);
    progress_motion_->setDuration(210);
    progress_motion_->setEasingCurve(QEasingCurve::OutCubic);
    bar_->setTextVisible(false);
    bar_->setFixedHeight(8);
    progress_layout->addWidget(bar_);
    auto* progress_foot = new QHBoxLayout();
    progress_detail_ = text_label("", "hint", true);
    progress_detail_->setTextFormat(Qt::PlainText);
    cancel_ = button("Cancel");
    cancel_->setVisible(false);
    QObject::connect(cancel_, &QPushButton::clicked, this, [this] { act("run.cancel", "{}"); });
    progress_foot->addWidget(progress_detail_, 1);
    progress_foot->addWidget(cancel_);
    progress_layout->addLayout(progress_foot);
    progress_card_->setVisible(false);
    launch_column->addWidget(progress_card_);

    // --- the banner -------------------------------------------------------
    banner_ = new QWidget();
    banner_->setObjectName("banner");
    auto* banner_layout = new QHBoxLayout(banner_);
    banner_layout->setContentsMargins(18, 14, 18, 14);
    banner_layout->setSpacing(14);
    auto* banner_texts = new QVBoxLayout();
    banner_texts->setSpacing(2);
    banner_title_ = text_label("The run stopped", "label");
    banner_text_ = text_label("", "hint", true);
    banner_text_->setTextFormat(Qt::PlainText);
    banner_texts->addWidget(banner_title_);
    banner_texts->addWidget(banner_text_);
    auto* dismiss = button("Dismiss");
    QObject::connect(dismiss, &QPushButton::clicked, this, [this] {
      dismissed_failure_ = run_diagnostics_->text().isEmpty()
          ? QStringLiteral("Check the game files and try again.") : run_diagnostics_->text();
      failure_dismissed_ = true;
      shortcuts_->show();
      banner_->hide();
    });
    banner_layout->addLayout(banner_texts, 1);
    banner_layout->addWidget(dismiss);
    banner_->setVisible(false);
    launch_column->addWidget(banner_);

    // --- the four tiles ---------------------------------------------------
    tile_grid_ = new FlowGrid();
    launch_column->addWidget(collection);
    collection->setFixedHeight(80);
    status_column->addWidget(text_label("Installation diagnostics", "title"));
    run_diagnostics_ = text_label("", "hint", true);
    run_diagnostics_->setTextFormat(Qt::PlainText);
    run_diagnostics_->hide();
    status_column->addWidget(run_diagnostics_);
    status_column->addLayout(tile_grid_);

    auto* client_tile = tile();
    auto* client_layout = new QVBoxLayout(client_tile);
    client_layout->setContentsMargins(18, 16, 18, 16);
    client_layout->setSpacing(6);
    auto* client_head = new QHBoxLayout();
    client_head->addWidget(text_label("CLIENT", "eyebrow"));
    client_head->addStretch(1);
    client_state_ = text_label("Missing", "hint");
    client_state_->setObjectName("pillOff");
    client_head->addWidget(client_state_);
    client_layout->addLayout(client_head);
    client_value_ = text_label("Not installed", "big");
    client_layout->addWidget(client_value_);
    client_sub_ = text_label("", "hint", true);
    client_layout->addWidget(client_sub_);
    client_layout->addStretch(1);
    client_action_ = button("Install client");
    QObject::connect(client_action_, &QPushButton::clicked, this, [this] { install_client(); });
    client_layout->addWidget(client_action_, 0, Qt::AlignLeft);
    tile_grid_->add(client_tile);

    auto* integrity_tile = tile();
    auto* integrity_layout = new QVBoxLayout(integrity_tile);
    integrity_layout->setContentsMargins(18, 16, 18, 16);
    integrity_layout->setSpacing(6);
    auto* integrity_head = new QHBoxLayout();
    integrity_head->addWidget(text_label("INTEGRITY", "eyebrow"));
    integrity_head->addStretch(1);
    integrity_state_ = text_label("Not checked", "hint");
    integrity_state_->setObjectName("pillMuted");
    integrity_head->addWidget(integrity_state_);
    integrity_layout->addLayout(integrity_head);
    integrity_value_ = text_label("Not checked", "big", true);
    integrity_layout->addWidget(integrity_value_);
    integrity_layout->addWidget(
        text_label("Every file of the client package is hashed", "hint", true));
    integrity_layout->addStretch(1);
    auto* recheck = button("Check the files");
    QObject::connect(recheck, &QPushButton::clicked, this, [this] { act("refresh", "{}"); });
    integrity_layout->addWidget(recheck, 0, Qt::AlignLeft);
    tile_grid_->add(integrity_tile);

    auto* java_tile = tile();
    auto* java_layout = new QVBoxLayout(java_tile);
    java_layout->setContentsMargins(18, 16, 18, 16);
    java_layout->setSpacing(6);
    auto* java_head = new QHBoxLayout();
    java_head->addWidget(text_label("JAVA 25", "eyebrow"));
    java_head->addStretch(1);
    java_state_ = text_label("Missing", "hint");
    java_state_->setObjectName("pillOff");
    java_head->addWidget(java_state_);
    java_layout->addLayout(java_head);
    java_value_ = text_label("Java 25 is not installed", "big");
    java_layout->addWidget(java_value_);
    java_sub_ = text_label("", "hint", true);
    java_layout->addWidget(java_sub_);
    java_problem_ = text_label("", "warn", true);
    java_problem_->setVisible(false);
    java_layout->addWidget(java_problem_);
    java_path_ = text_label("", "path");
    java_path_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    java_layout->addWidget(java_path_);
    java_layout->addStretch(1);
    auto* java_actions = new QHBoxLayout();
    java_actions->setSpacing(6);
    java_install_ = button("Install Java 25", true);
    QObject::connect(java_install_, &QPushButton::clicked, this,
                     [this] { act("java.install", "{}"); });
    java_choose_ = button("Choose…");
    QObject::connect(java_choose_, &QPushButton::clicked, this, [this] { choose_java(); });
    java_actions->addWidget(java_install_);
    java_actions->addWidget(java_choose_);
    java_actions->addStretch(1);
    java_layout->addLayout(java_actions);
    tile_grid_->add(java_tile);

    auto* folder_tile = tile();
    auto* folder_layout = new QVBoxLayout(folder_tile);
    folder_layout->setContentsMargins(18, 16, 18, 16);
    folder_layout->setSpacing(6);
    auto* folder_head = new QHBoxLayout();
    folder_head->addWidget(text_label("GAME FOLDER", "eyebrow"));
    folder_head->addStretch(1);
    auto* tag_189 = new QLabel("1.8.9");
    tag_189->setObjectName("pillMuted");
    folder_head->addWidget(tag_189);
    folder_layout->addLayout(folder_head);
    folder_value_ = text_label("", "path", true);
    folder_layout->addWidget(folder_value_);
    folder_sub_ = text_label("", "hint", true);
    folder_layout->addWidget(folder_sub_);
    folder_layout->addStretch(1);
    auto* change = button("Change");
    QObject::connect(change, &QPushButton::clicked, this, [this] { set_page(4); });
    folder_layout->addWidget(change, 0, Qt::AlignLeft);
    tile_grid_->add(folder_tile);

    // --- the last launch --------------------------------------------------
    last_card_ = card();
    auto* last_layout = new QVBoxLayout(last_card_);
    last_layout->setContentsMargins(18, 16, 18, 16);
    last_layout->setSpacing(8);
    last_layout->addWidget(text_label("LAST LAUNCH", "eyebrow"));
    auto* last_grid = new QGridLayout();
    last_grid->setHorizontalSpacing(22);
    last_grid->setVerticalSpacing(4);
    const char* launch_fields[] = {"WHEN", "MODE", "CLIENT", "EXIT CODE", "DURATION"};
    QLabel** values[] = {&last_at_, &last_mode_, &last_client_, &last_exit_, &last_uptime_};
    for (int index = 0; index < 5; ++index) {
      last_grid->addWidget(text_label(qt(launch_fields[index]), "eyebrow"), 0, index);
      *values[index] = text_label("-", "value");
      last_grid->addWidget(*values[index], 1, index);
    }
    last_layout->addLayout(last_grid);
    last_card_->setVisible(false);
    status_column->addWidget(last_card_);
    status_column->addStretch(1);
    tile_grid_->reflow(width() >= 1440 ? 4 : 2);
    return content;
  }

  QWidget* build_versions() {
    auto* content = new QWidget();
    auto* layout = new QVBoxLayout(content);
    layout->setSpacing(14);
    layout->addWidget(page_header("BUILD", "Versions",
                                 "Minecraft, loader and installed client files."));

    version_grid_ = new FlowGrid();
    auto* shelf = new QHBoxLayout();
    shelf->setSpacing(14);
    shelf->addLayout(version_grid_, 3);

    auto* profile = card();
    auto* profile_layout = new QVBoxLayout(profile);
    profile_layout->setContentsMargins(20, 18, 20, 16);
    profile_layout->setSpacing(8);
    auto* profile_head = new QHBoxLayout();
    profile_head->setSpacing(10);
    auto* profile_texts = new QVBoxLayout();
    profile_texts->setSpacing(2);
    profile_name_ = text_label("1.8.9-SteinLoader", "big");
    profile_sub_ = text_label("Minecraft 1.8.9 · Stein Loader 0.1.60", "hint");
    profile_texts->addWidget(profile_name_);
    profile_texts->addWidget(profile_sub_);
    profile_state_ = text_label("Not prepared", "hint");
    profile_state_->setObjectName("pillMuted");
    profile_head->addLayout(profile_texts, 1);
    profile_head->addWidget(profile_state_, 0, Qt::AlignTop);
    profile_layout->addLayout(profile_head);
    profile_dir_ = text_label("", "path", true);
    profile_layout->addWidget(profile_dir_);
    profile_layout->addWidget(hairline());
    auto* profile_actions = new QVBoxLayout();
    profile_actions->setSpacing(6);
    auto* install_profile = button("Install profile", true);
    QObject::connect(install_profile, &QPushButton::clicked, this, [this] {
      const QString mode = field(state_, "mode");
      const std::string args = mode.isEmpty() ? std::string("{}")
                                             : "{\"mode\":" + nebula::json_quote(mode.toStdString()) +
                                                   "}";
      act("profile.prepare", args);
    });
    auto* install_client_button = button("Install client");
    QObject::connect(install_client_button, &QPushButton::clicked, this,
                     [this] { install_client(); });
    auto* check = button("Check the files");
    QObject::connect(check, &QPushButton::clicked, this, [this] { act("refresh", "{}"); });
    auto* remove_profile = button("Remove profile");
    remove_profile->setProperty("danger", true);
    QObject::connect(remove_profile, &QPushButton::clicked, this, [this] {
      if (QMessageBox::question(this, "Remove profile",
                                "Delete versions/1.8.9-SteinLoader and the Stein libraries? "
                                "Worlds, mods, screenshots and the client's settings are not "
                                "touched.") != QMessageBox::Yes) {
        return;
      }
      act("profile.remove", "{}");
    });
    profile_actions->addWidget(install_profile);
    profile_actions->addWidget(install_client_button);
    profile_actions->addWidget(check);
    profile_actions->addWidget(remove_profile);
    profile_actions->addStretch(1);
    profile_layout->addLayout(profile_actions);
    version_grid_->add(profile);

    auto* versions = card();
    auto* versions_layout = new QVBoxLayout(versions);
    versions_layout->setContentsMargins(20, 18, 20, 16);
    versions_layout->setSpacing(8);
    versions_layout->addWidget(text_label("ON DISK", "eyebrow"));
    versions_list_ = new QListWidget();
    versions_list_->setMinimumHeight(120);
    versions_list_->setWordWrap(true);
    versions_list_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    versions_layout->addWidget(versions_list_);
    shelf->addWidget(versions, 2);
    layout->addLayout(shelf);
    layout->addStretch(1);
    return page_of(content);
  }

  QWidget* build_servers() {
    auto* content = new QWidget();
    auto* layout = new QVBoxLayout(content);
    layout->setSpacing(14);
    layout->addWidget(page_header("FAVOURITES", "Servers",
                                 "Save multiplayer addresses and check availability."));



    auto* add = card();
    auto* add_layout = new QVBoxLayout(add);
    add_layout->setContentsMargins(20, 18, 20, 16);
    add_layout->setSpacing(8);
    add_layout->addWidget(text_label("Add a server", "big"));
    add_layout->addWidget(
        text_label("Use a hostname or IP with an optional port.", "hint", true));
    auto* fields = new QHBoxLayout();
    fields->setSpacing(8);
    server_name_ = new QLineEdit();
    server_name_->setPlaceholderText("Name");
    server_name_->setMaxLength(48);
    server_address_ = new QLineEdit();
    server_address_->setPlaceholderText("play.example.com");
    auto* add_button = button("Add", true);
    QObject::connect(add_button, &QPushButton::clicked, this, [this] {
      const std::string address = server_address_->text().trimmed().toStdString();
      if (address.empty()) {
        statusBar()->showMessage("a server needs an address", 6000);
        return;
      }
      if (act("servers.add",
              "{\"name\":" + nebula::json_quote(server_name_->text().trimmed().toStdString()) +
                  ",\"address\":" + nebula::json_quote(address) + "}")) {
        server_name_->clear();
        server_address_->clear();
      }
    });
    fields->addWidget(server_name_, 1);
    fields->addWidget(server_address_, 2);
    fields->addWidget(add_button);
    add_layout->addLayout(fields);
    add_layout->addStretch(1);


    auto* list_card = card();
    auto* list_layout = new QVBoxLayout(list_card);
    list_layout->setContentsMargins(20, 18, 20, 16);
    list_layout->setSpacing(8);
    auto* list_head = new QHBoxLayout();
    list_head->setSpacing(8);
    list_head->addWidget(text_label("Favourites", "big"));
    list_head->addStretch(1);
    auto* toggle_add = button("Add server", true);
    toggle_add->setCheckable(true);
    add->hide();
    QObject::connect(toggle_add, &QPushButton::toggled, add, &QWidget::setVisible);
    QObject::connect(toggle_add, &QPushButton::toggled, server_address_,
                     [this](bool visible) { if (visible) server_address_->setFocus(); });
    auto* refresh = button("Check all");
    QObject::connect(refresh, &QPushButton::clicked, this, [this] { act("servers.refresh", "{}"); });
    auto* remove = button("Remove");
    remove->setProperty("danger", true);
    QObject::connect(remove, &QPushButton::clicked, this, [this] {
      QListWidgetItem* item = servers_list_->currentItem();
      if (item == nullptr) {
        statusBar()->showMessage("choose a server first", 6000);
        return;
      }
      act("servers.remove",
          "{\"id\":" + nebula::json_quote(item->data(Qt::UserRole).toString().toStdString()) + "}");
    });
    list_head->addWidget(toggle_add);
    list_head->addWidget(refresh);
    list_head->addWidget(remove);
    remove->setEnabled(false);
    refresh->setEnabled(false);
    QObject::connect(remove, &QPushButton::clicked, remove, [remove] { remove->setEnabled(false); });
    list_layout->addLayout(list_head);
    servers_list_ = new QListWidget();
    servers_list_->setMinimumHeight(174);
    servers_list_->setSpacing(2);
    QObject::connect(servers_list_, &QListWidget::currentRowChanged, remove,
                     [remove](int row) { remove->setEnabled(row >= 0); });
    QObject::connect(servers_list_->model(), &QAbstractItemModel::modelReset, refresh, [refresh] { refresh->setEnabled(false); });
    QObject::connect(servers_list_->model(), &QAbstractItemModel::rowsInserted, refresh, [refresh] { refresh->setEnabled(true); });
    QObject::connect(server_address_, &QLineEdit::returnPressed, add_button, &QPushButton::click);
    list_layout->addWidget(servers_list_);
    servers_empty_ = text_label("No saved servers. Choose Add server to save your first server.", "hint");
    list_layout->addWidget(servers_empty_);

    list_layout->insertWidget(1, add);
    layout->addWidget(list_card, 1);
    return page_of(content);
  }

  void show_skin(QImage image, bool slim) {
    preview_skin_ = image;
    preview_slim_ = slim;
    const auto body = skin_body(image, slim, rotate_->isChecked());
    rotate_->setEnabled(!body.isNull());
    if (body.isNull()) skins_stage_->setText("Choose a skin file to preview it here.");
    else skins_stage_->setPixmap(QPixmap::fromImage(body).scaled(144, 288, Qt::KeepAspectRatio, Qt::FastTransformation));
  }

  QWidget* build_skins() {
    auto* content = new QWidget();
    auto* layout = new QVBoxLayout(content);
    layout->setSpacing(14);
    layout->addWidget(page_header("NEBULA SKINS", "Skins",
                                 "A session of its own, separate from the Microsoft account"));

    skins_grid_ = new FlowGrid();
    layout->addLayout(skins_grid_);

    auto* connection = card();
    auto* connection_layout = new QVBoxLayout(connection);
    connection_layout->setContentsMargins(20, 18, 20, 16);
    connection_layout->setSpacing(8);
    auto* head = new QHBoxLayout();
    head->setSpacing(10);
    head->addWidget(text_label("CONNECTION", "eyebrow"));
    head->addStretch(1);
    skins_state_ = text_label("Not connected", "hint");
    skins_state_->setObjectName("pillMuted");
    head->addWidget(skins_state_);
    connection_layout->addLayout(head);
    skins_name_ = text_label("Nebula Skins", "big");
    connection_layout->addWidget(skins_name_);
    skins_uuid_ = text_label("", "path");
    connection_layout->addWidget(skins_uuid_);
    skins_hint_ = text_label("", "hint", true);
    connection_layout->addWidget(skins_hint_);
    skins_code_row_ = new QWidget();
    auto* code_layout = new QHBoxLayout(skins_code_row_);
    code_layout->setContentsMargins(0, 0, 0, 0);
    code_layout->setSpacing(8);
    code_layout->addWidget(text_label("Code", "hint"));
    skins_code_ = text_label("", "accent");
    code_layout->addWidget(skins_code_, 1);
    skins_code_row_->setVisible(false);
    connection_layout->addWidget(skins_code_row_);
    skins_address_ = text_label("", "path", true);
    skins_address_->setVisible(false);
    connection_layout->addWidget(skins_address_);

    auto* skins_actions = new QHBoxLayout();
    skins_actions->setSpacing(6);
    skins_connect_ = button("Connect", true);
    QObject::connect(skins_connect_, &QPushButton::clicked, this,
                     [this] { act("skins.connect", "{}"); });
    skins_cancel_ = button("Cancel");
    skins_cancel_->setVisible(false);
    QObject::connect(skins_cancel_, &QPushButton::clicked, this,
                     [this] { act("skins.cancel", "{}"); });
    skins_disconnect_ = button("Disconnect");
    skins_disconnect_->setVisible(false);
    QObject::connect(skins_disconnect_, &QPushButton::clicked, this,
                     [this] { act("skins.disconnect", "{}"); });
    auto* skins_refresh = button("Refresh");
    QObject::connect(skins_refresh, &QPushButton::clicked, this,
                     [this] { act("skins.refresh", "{}"); });
    skins_actions->addWidget(skins_connect_);
    skins_actions->addWidget(skins_cancel_);
    skins_actions->addWidget(skins_disconnect_);
    skins_actions->addWidget(skins_refresh);
    skins_actions->addStretch(1);
    connection_layout->addLayout(skins_actions);
    auto* tools = new QWidget();
    auto* wardrobe = new QVBoxLayout(tools);
    wardrobe->addWidget(connection);
    skins_grid_->add(tools);

    auto* preview = card();
    auto* preview_layout = new QVBoxLayout(preview);
    preview_layout->setContentsMargins(20, 18, 20, 16);
    preview_layout->setSpacing(8);
    auto* preview_head = new QHBoxLayout();
    preview_head->setSpacing(10);
    preview_head->addWidget(text_label("PREVIEW", "eyebrow"));
    preview_head->addStretch(1);
    skins_face_ = new QLabel();
    skins_face_->setFixedSize(48, 48);
    preview_head->addWidget(skins_face_);
    preview_layout->addLayout(preview_head);
    skins_stage_ = new QLabel();
    skins_stage_->setFixedSize(212, 304);
    skins_stage_->setAlignment(Qt::AlignCenter);
    skins_stage_->setWordWrap(true);
    skins_stage_->setObjectName("skinStage");
    preview_layout->addWidget(skins_stage_, 0, Qt::AlignHCenter);
    preview_layout->addStretch(1);
    rotate_ = button("View back");
    rotate_->setCheckable(true);
    rotate_->setEnabled(false);
    preview_layout->addWidget(rotate_, 0, Qt::AlignHCenter);
    QObject::connect(rotate_, &QPushButton::toggled, this, [this](bool back) {
      rotate_->setText(back ? "View front" : "View back");
      show_skin(preview_skin_, preview_slim_);
    });
    skins_grid_->add(preview);

    auto* texture = card();
    auto* texture_layout = new QVBoxLayout(texture);
    texture_layout->setContentsMargins(20, 18, 20, 16);
    texture_layout->setSpacing(8);
    texture_layout->addWidget(text_label("TEXTURE", "eyebrow"));
    texture_layout->addWidget(text_label("A PNG of 64×64 or 64×32, up to 64 KiB", "hint", true));
    auto* texture_actions = new QHBoxLayout();
    texture_actions->setSpacing(6);
    auto* choose = button("Choose a PNG", true);
    QObject::connect(choose, &QPushButton::clicked, this, [this] {
      const QString file = QFileDialog::getOpenFileName(this, "Choose a skin", QString(),
                                                       "PNG image (*.png)");
      if (file.isEmpty()) return;
      QFile input(file);
      if (!input.open(QIODevice::ReadOnly)) {
        statusBar()->showMessage("the skin cannot be read", 6000);
        return;
      }
      const QByteArray bytes = input.readAll();
      input.close();
      QImage image;
      if (!image.loadFromData(bytes) ||
          (image.width() != 64 || (image.height() != 64 && image.height() != 32))) {
        statusBar()->showMessage("a skin is a 64×64 or a 64×32 PNG", 6000);
        return;
      }
      chosen_skin_base64_ = bytes.toBase64().toStdString();
      chosen_skin_ready_ = true;
      show_skin(image, skins_model_->currentIndex() == 1);
      skins_file_hint_->setText(QFileInfo(file).fileName());
      skins_upload_->setEnabled(true);
    });
    skins_model_ = new QComboBox();
    skins_model_->addItem("Classic", "classic");
    skins_model_->addItem("Slim", "slim");
    QObject::connect(skins_model_, &QComboBox::currentIndexChanged, this,
                     [this](int model) { show_skin(preview_skin_, model == 1); });
    skins_upload_ = button("Set the skin");
    skins_upload_->setEnabled(false);
    QObject::connect(skins_upload_, &QPushButton::clicked, this, [this] {
      if (chosen_skin_base64_.empty()) return;
      const QString model = skins_model_->currentData().toString();
      if (act("skins.upload",
              "{\"png\":" + nebula::json_quote(chosen_skin_base64_) +
                  ",\"model\":" + nebula::json_quote(model.toStdString()) + "}")) {
        chosen_skin_base64_.clear();
        chosen_skin_ready_ = false;
        skins_upload_->setEnabled(false);
      }
    });
    skins_delete_ = button("Remove the skin");
    skins_delete_->setProperty("danger", true);
    QObject::connect(skins_delete_, &QPushButton::clicked, this,
                     [this] { act("skins.delete", "{}"); });
    texture_actions->addWidget(choose);
    texture_actions->addWidget(skins_model_);
    texture_actions->addWidget(skins_upload_);
    texture_actions->addWidget(skins_delete_);
    texture_actions->addStretch(1);
    texture_layout->addLayout(texture_actions);
    skins_file_hint_ = text_label("No file chosen", "hint");
    texture_layout->addWidget(skins_file_hint_);
    texture_layout->addStretch(1);
    wardrobe->addWidget(texture);
    wardrobe->addStretch();

    auto* history = card();
    auto* history_layout = new QVBoxLayout(history);
    history_layout->setContentsMargins(20, 18, 20, 16);
    history_layout->setSpacing(8);
    auto* history_head = new QHBoxLayout();
    history_head->setSpacing(10);
    history_head->addWidget(text_label("HISTORY", "eyebrow"));
    history_head->addWidget(text_label("the last 20 skins", "hint"));
    history_head->addStretch(1);
    history_layout->addLayout(history_head);
    skins_history_ = new QListWidget();
    skins_history_->setMinimumHeight(150);
    QObject::connect(skins_history_, &QListWidget::itemClicked, this, [this](QListWidgetItem* item) {
      if (item == nullptr) return;
      const QString url = item->data(Qt::UserRole).toString();
      if (url.isEmpty()) return;
      load_texture(url, [this](const QImage& texture) {
        show_skin(texture, skins_model_->currentIndex() == 1);
        const QImage face = skin_face(texture);
        if (!face.isNull()) {
          skins_face_->setPixmap(QPixmap::fromImage(face).scaled(48, 48, Qt::KeepAspectRatio,
                                                                 Qt::FastTransformation));
        }
      });
    });
    history_layout->addWidget(skins_history_);
    skins_history_empty_ = text_label("No skins yet", "hint");
    history_layout->addWidget(skins_history_empty_);
    history_layout->addStretch(1);
    layout->addWidget(history);
    layout->addStretch(1);
    return page_of(content);
  }

  QWidget* build_news() {
    auto* content = new QWidget();
    auto* layout = new QVBoxLayout(content);
    layout->setSpacing(14);
    layout->addWidget(page_header("NEBULA", "News & updates",
                                 "Check either component against the published release and read its notes."));

    auto* check_launcher = button("Check launcher updates");
    QObject::connect(check_launcher, &QPushButton::clicked, this,
                     [this] { act("update.check", "{\"component\":\"launcher\"}"); });
    auto* check_client = button("Check client updates", true);
    QObject::connect(check_client, &QPushButton::clicked, this,
                     [this] { act("update.check", "{\"component\":\"client\"}"); });
    auto* launcher_card = card();
    auto* launcher_layout = new QVBoxLayout(launcher_card);
    launcher_layout->setContentsMargins(20, 18, 20, 18);
    launcher_layout->setSpacing(8);
    auto* launcherHead = new QHBoxLayout();
    launcherHead->addWidget(text_label("Launcher", "big"), 1);
    launcherHead->addWidget(check_launcher);
    launcher_layout->addLayout(launcherHead);
    news_launcher_ = text_label("Updates have not been checked.", "sub", true);
    news_launcher_notes_ = text_label("", "hint", true);
    launcher_layout->addWidget(news_launcher_);
    launcher_layout->addWidget(news_launcher_notes_);
    auto* releases = new QHBoxLayout();
    releases->setSpacing(14);
    releases->addWidget(launcher_card, 1);
    layout->addWidget(hairline());

    auto* client_card = card();
    auto* client_layout = new QVBoxLayout(client_card);
    client_layout->setContentsMargins(20, 18, 20, 18);
    client_layout->setSpacing(8);
    auto* clientHead = new QHBoxLayout();
    clientHead->addWidget(text_label("Nebula Client", "big"), 1);
    clientHead->addWidget(check_client);
    client_layout->addLayout(clientHead);
    news_client_ = text_label("Updates have not been checked.", "sub", true);
    news_client_notes_ = text_label("", "hint", true);
    client_layout->addWidget(news_client_);
    client_layout->addWidget(news_client_notes_);
    releases->addWidget(client_card, 1);
    layout->addLayout(releases);
    layout->addStretch(1);
    return page_of(content);
  }

  QWidget* build_about() {
    auto* content = new QWidget();
    auto* layout = new QVBoxLayout(content);
    layout->setSpacing(14);
    layout->addWidget(page_header("NEBULA", "About Nebula",
                                 "A Minecraft 1.8.9 client and launcher"));

    auto* hero = new HomeSurface(local_cover(), true);
    hero->setObjectName("hero");
    auto* hero_layout = new QHBoxLayout(hero);
    hero_layout->setContentsMargins(26, 24, 26, 24);
    hero_layout->setSpacing(18);
    auto* mark = new QLabel();
    mark->setFixedSize(64, 64);
    mark->setAlignment(Qt::AlignCenter);
    const QIcon icon = brand_icon();
    if (!icon.isNull()) mark->setPixmap(icon.pixmap(56, 56));
    else mark->setText("N");
    auto* copy = new QVBoxLayout();
    copy->setSpacing(5);
    copy->addWidget(text_label("NEBULA", "big"));
    copy->addWidget(text_label("Independent Minecraft 1.8.9 client", "sub"));

    hero_layout->addWidget(mark);
    hero_layout->addLayout(copy, 1);
    layout->addWidget(hero);

    auto* details = card();
    auto* details_layout = new QVBoxLayout(details);
    details_layout->setContentsMargins(20, 18, 20, 18);
    details_layout->setSpacing(8);
    details_layout->addWidget(text_label("INSTALLED COMPONENTS", "eyebrow"));
    about_launcher_ = text_label("Launcher 1.0.0", "value");
    about_client_ = text_label("Client not installed", "hint");
    about_game_ = text_label("Minecraft 1.8.9 · Stein Loader 0.1.60", "hint");
    details_layout->addWidget(about_launcher_);
    details_layout->addWidget(about_client_);
    details_layout->addWidget(about_game_);
    auto* resources = new QHBoxLayout();
    resources->addWidget(details, 1);

    auto* links = card();
    auto* links_layout = new QVBoxLayout(links);
    links_layout->setContentsMargins(20, 18, 20, 18);
    links_layout->setSpacing(8);
    links_layout->addWidget(text_label("PROJECT", "eyebrow"));
    auto* website = button("Nebula website");
    QObject::connect(website, &QPushButton::clicked, this, [this] {
      act("shell.open", "{\"which\":\"url\",\"url\":\"https://nebula.xyz.ci\"}");
    });
    links_layout->addWidget(website, 0, Qt::AlignLeft);
    resources->addWidget(links);
    layout->addLayout(resources);
    layout->addStretch(1);
    return page_of(content);
  }

  QWidget* build_accounts() {
    auto* content = new QWidget();
    auto* layout = new QVBoxLayout(content);
    layout->setSpacing(14);
    layout->addWidget(page_header("NEBULA", "Accounts",
                                  "Offline accounts by nickname: create as many as you need and "
                                  "switch between them."));

    auto* create_card = card();
    auto* create_layout = new QVBoxLayout(create_card);
    create_layout->setContentsMargins(20, 18, 20, 18);
    create_layout->setSpacing(8);
    create_layout->addWidget(text_label("NEW ACCOUNT", "eyebrow"));
    auto* form = new QHBoxLayout();
    form->setSpacing(8);
    accounts_nick_ = new QLineEdit();
    accounts_nick_->setPlaceholderText("Nickname");
    accounts_nick_->setMaxLength(16);
    form->addWidget(accounts_nick_, 1);
    auto* create = button("Create account", true);
    QObject::connect(create, &QPushButton::clicked, this, [this] { create_offline_account(); });
    QObject::connect(accounts_nick_, &QLineEdit::returnPressed, this,
                     [this] { create_offline_account(); });
    form->addWidget(create);
    create_layout->addLayout(form);
    create_layout->addWidget(text_label(
        "No password and no sign-in: an offline account plays Minecraft under that nickname.",
        "hint", true));
    accounts_hint_ = text_label("", "hint", true);
    create_layout->addWidget(accounts_hint_);
    layout->addWidget(create_card);

    auto* list_card = card();
    auto* list_layout = new QVBoxLayout(list_card);
    list_layout->setContentsMargins(20, 18, 20, 18);
    list_layout->setSpacing(8);
    list_layout->addWidget(text_label("YOUR ACCOUNTS", "eyebrow"));
    accounts_list_ = new QVBoxLayout();
    accounts_list_->setSpacing(8);
    list_layout->addLayout(accounts_list_);
    layout->addWidget(list_card);
    layout->addStretch(1);
    return page_of(content);
  }

  void create_offline_account() {
    if (accounts_nick_ == nullptr) return;
    const QString typed = accounts_nick_->text().trimmed();
    const std::string nick = typed.toStdString();
    if (nick.empty() || nick.size() > 16) {
      if (accounts_hint_ != nullptr) {
        accounts_hint_->setText(QStringLiteral("Enter a nickname of 1 to 16 characters"));
      }
      return;
    }
    if (accounts_hint_ != nullptr) accounts_hint_->setText(QString());
    accounts_nick_->clear();
    if (act("account.login", "{\"nick\":" + nebula::json_quote(nick) + "}")) {
      if (accounts_hint_ != nullptr) {
        accounts_hint_->setText(QStringLiteral("Account ") + typed +
                                QStringLiteral(" is created and signed in"));
      }
    }
  }

  void refresh_accounts_page() {
    if (accounts_list_ == nullptr) return;
    const JsonValue* accounts = state_.get("accounts");
    QStringList signature;
    if (accounts != nullptr && accounts->is_array()) {
      for (const JsonValue& entry : accounts->array) {
        if (!entry.is_object()) continue;
        signature << field(entry, "uuid") << field(entry, "name") << field(entry, "accountType")
                  << (flag(entry, "active", false) ? QStringLiteral("1") : QStringLiteral("0"));
      }
    }
    const QString joined = signature.join(QLatin1Char('\n'));
    if (joined == accounts_rows_signature_) return;
    accounts_rows_signature_ = joined;
    while (accounts_list_->count() > 0) {
      QLayoutItem* item = accounts_list_->takeAt(0);
      if (item == nullptr) continue;
      if (item->widget() != nullptr) delete item->widget();
      delete item;
    }
    int shown = 0;
    if (accounts != nullptr && accounts->is_array()) {
      for (const JsonValue& entry : accounts->array) {
        if (!entry.is_object()) continue;
        const QString uuid = field(entry, "uuid");
        const QString name = field(entry, "name");
        if (uuid.isEmpty() || name.isEmpty()) continue;
        ++shown;
        const bool active = flag(entry, "active", false);
        const QString type = field(entry, "accountType").toLower();
        const QString kind = type == "nebula"
                                 ? QStringLiteral("Offline account")
                                 : (type == "microsoft" ? QStringLiteral("Microsoft account")
                                                        : QStringLiteral("Account"));
        auto* row = tile();
        auto* row_layout = new QHBoxLayout(row);
        row_layout->setContentsMargins(14, 10, 14, 10);
        row_layout->setSpacing(12);
        auto* avatar = text_label(name.left(1).toUpper(), "big");
        avatar->setFixedWidth(32);
        avatar->setAlignment(Qt::AlignCenter);
        row_layout->addWidget(avatar);
        auto* texts = new QVBoxLayout();
        texts->setSpacing(1);
        texts->addWidget(text_label(name, "label"));
        texts->addWidget(text_label(active ? kind + QStringLiteral(" · signed in") : kind,
                                    "hint", true));
        row_layout->addLayout(texts, 1);
        if (active) {
          auto* badge = text_label("Active", "hint");
          badge->setObjectName("pill");
          row_layout->addWidget(badge);
        }
        auto* use = button(active ? QStringLiteral("In use") : QStringLiteral("Use"));
        use->setEnabled(!active);
        QObject::connect(use, &QPushButton::clicked, this, [this, uuid] {
          act("account.switch", "{\"uuid\":" + nebula::json_quote(uuid.toStdString()) + "}");
        });
        row_layout->addWidget(use);
        auto* remove = button("Remove");
        remove->setProperty("danger", true);
        QObject::connect(remove, &QPushButton::clicked, this, [this, uuid] {
          act("account.remove", "{\"uuid\":" + nebula::json_quote(uuid.toStdString()) + "}");
        });
        row_layout->addWidget(remove);
        accounts_list_->addWidget(row);
      }
    }
    if (shown == 0) {
      accounts_list_->addWidget(text_label(
          "No accounts yet. Type a nickname above and create the first one.", "hint", true));
    }
  }

  QWidget* build_settings() {
    auto* content = new QWidget();
    auto* root_layout = new QVBoxLayout(content);
    root_layout->setSpacing(14);
    root_layout->addWidget(page_header("LAUNCHER", "Settings",
                                      "Game and launcher preferences"));
    auto* sections = new QStackedWidget();
    auto* game_page = new QWidget();
    auto* game_page_layout = new QVBoxLayout(game_page);
    game_page_layout->setContentsMargins(14, 14, 14, 14);
    game_page_layout->setSpacing(12);
    auto* launcher_page = new QWidget();
    auto* launcher_page_layout = new QVBoxLayout(launcher_page);
    launcher_page_layout->setContentsMargins(14, 14, 14, 14);
    launcher_page_layout->setSpacing(12);
    auto* advanced_page = new QWidget();
    auto* advanced_page_layout = new QVBoxLayout(advanced_page);
    advanced_page_layout->setContentsMargins(14, 14, 14, 14);
    advanced_page_layout->setSpacing(12);

    // --- Minecraft --------------------------------------------------------
    auto* game = card();
    auto* game_layout = new QVBoxLayout(game);
    game_layout->setContentsMargins(16, 14, 16, 14);
    game_layout->setSpacing(0);
    game_layout->addWidget(text_label("MINECRAFT", "eyebrow"));

    auto* game_dir_control = new QWidget();
    auto* game_dir_layout = new QVBoxLayout(game_dir_control);
    game_dir_layout->setContentsMargins(0, 0, 0, 0);
    game_dir_layout->setSpacing(4);
    auto* game_dir_row = new QHBoxLayout();
    game_dir_row->setSpacing(6);
    set_game_dir_ = new QLineEdit();
    set_game_dir_->setReadOnly(true);
    auto* browse = button("Browse");
    QObject::connect(browse, &QPushButton::clicked, this, [this] {
      const QString folder = QFileDialog::getExistingDirectory(this, "Choose the game folder",
                                                              set_game_dir_->text());
      if (folder.isEmpty()) return;
      act("settings.set", "{\"gameDir\":" + nebula::json_quote(folder.toStdString()) + "}");
      act("refresh", "{}");
    });
    auto* open_game = button("Open");
    QObject::connect(open_game, &QPushButton::clicked, this,
                     [this] { act("shell.open", "{\"which\":\"game\"}"); });
    game_dir_row->addWidget(set_game_dir_, 1);
    game_dir_row->addWidget(browse);
    game_dir_row->addWidget(open_game);
    game_dir_layout->addLayout(game_dir_row);
    game_dir_layout->addWidget(
        text_label("Mods, worlds, screenshots and the client's settings live here", "hint", true));
    game_layout->addWidget(card_row("Game folder", "", game_dir_control));

    auto* java_control = new QWidget();
    auto* java_control_layout = new QVBoxLayout(java_control);
    java_control_layout->setContentsMargins(0, 0, 0, 0);
    java_control_layout->setSpacing(4);
    set_java_ = text_label("Not found", "value");
    java_control_layout->addWidget(set_java_);
    set_java_path_ = text_label("", "path", true);
    java_control_layout->addWidget(set_java_path_);
    auto* java_actions = new QHBoxLayout();
    java_actions->setSpacing(6);
    set_java_install_ = button("Install Java 25", true);
    QObject::connect(set_java_install_, &QPushButton::clicked, this,
                     [this] { act("java.install", "{}"); });
    set_java_choose_ = button("Choose…");
    QObject::connect(set_java_choose_, &QPushButton::clicked, this, [this] { choose_java(); });
    auto* find_java = button("Find again");
    QObject::connect(find_java, &QPushButton::clicked, this, [this] { act("refresh", "{}"); });
    java_actions->addWidget(set_java_install_);
    java_actions->addWidget(set_java_choose_);
    java_actions->addWidget(find_java);
    java_actions->addStretch(1);
    java_control_layout->addLayout(java_actions);
    game_layout->addWidget(
        card_row("Java 25", "Minecraft 1.8.9 on Stein Loader runs on Java 25", java_control));
    auto* check_client = button("Check the client files");
    QObject::connect(check_client, &QPushButton::clicked, this, [this] { act("refresh", "{}"); });
    game_layout->addWidget(
        card_row("Stein Loader", "The 1.8.9-SteinLoader profile this launcher prepares",
                 check_client));
    game_page_layout->addWidget(game);

    // --- performance ------------------------------------------------------
    auto* performance = card();
    auto* performance_layout = new QVBoxLayout(performance);
    performance_layout->setContentsMargins(16, 14, 16, 14);
    performance_layout->setSpacing(0);
    performance_layout->addWidget(text_label("PERFORMANCE", "eyebrow"));
    memory_combo_ = new QComboBox();
    for (const auto& entry : std::vector<std::pair<int, const char*>>{
             {1024, "1 GB"}, {1536, "1.5 GB"}, {2048, "2 GB"}, {3072, "3 GB"},
             {4096, "4 GB"}, {6144, "6 GB"}, {8192, "8 GB"}}) {
      memory_combo_->addItem(qt(entry.second), entry.first);
    }
    QObject::connect(memory_combo_, &QComboBox::currentIndexChanged, this, [this](int) {
      if (editing_memory_) return;
      const int value = memory_combo_->currentData().toInt();
      act("settings.set", "{\"memoryMB\":" + std::to_string(value) + "}");
    });
    performance_layout->addWidget(
        card_row("Memory", "How much heap the game receives at launch", memory_combo_));
    game_page_layout->addWidget(performance);

    // --- launch -----------------------------------------------------------
    auto* launch = card();
    auto* launch_layout = new QVBoxLayout(launch);
    launch_layout->setContentsMargins(16, 14, 16, 14);
    launch_layout->setSpacing(0);
    launch_layout->addWidget(text_label("LAUNCH", "eyebrow"));

    auto* window_control = new QWidget();
    auto* window_layout = new QHBoxLayout(window_control);
    window_layout->setContentsMargins(0, 0, 0, 0);
    window_layout->setSpacing(6);
    window_width_ = new QSpinBox();
    window_width_->setRange(640, 3840);
    window_width_->setSingleStep(10);
    window_width_->setValue(854);
    window_height_ = new QSpinBox();
    window_height_->setRange(400, 2160);
    window_height_->setSingleStep(10);
    window_height_->setValue(480);
    auto* apply_window = button("Apply");
    QObject::connect(apply_window, &QPushButton::clicked, this, [this] {
      act("settings.set", "{\"windowWidth\":" + std::to_string(window_width_->value()) +
                              ",\"windowHeight\":" + std::to_string(window_height_->value()) +
                              "}");
    });
    window_layout->addWidget(window_width_);
    window_layout->addWidget(text_label("x", "hint"));
    window_layout->addWidget(window_height_);
    window_layout->addWidget(apply_window);
    window_layout->addStretch(1);
    launch_layout->addWidget(
        card_row("Game window", "Handed to the game as --width and --height", window_control));

    auto* jvm_control = new QWidget();
    auto* jvm_control_layout = new QVBoxLayout(jvm_control);
    jvm_control_layout->setContentsMargins(0, 0, 0, 0);
    jvm_control_layout->setSpacing(4);
    jvm_args_ = new QLineEdit();
    jvm_args_->setPlaceholderText("-XX:+UseG1GC");
    QObject::connect(jvm_args_, &QLineEdit::textEdited, this, [this] { editing_jvm_ = true; });
    auto* apply_jvm = button("Apply");
    QObject::connect(apply_jvm, &QPushButton::clicked, this, [this] {
      editing_jvm_ = false;
      act("settings.set",
          "{\"jvmArgs\":" + nebula::json_quote(jvm_args_->text().trimmed().toStdString()) + "}");
    });
    jvm_control_layout->addWidget(jvm_args_);
    jvm_control_layout->addWidget(apply_jvm);
    jvm_control_layout->addWidget(
        text_label("Passed to the JVM after the launcher's own; quotes are not interpreted", "hint",
                   true));
    launch_layout->addWidget(card_row("JVM arguments", "", jvm_control));
    game_page_layout->addWidget(launch);

    // --- interface --------------------------------------------------------
    auto* interface_card = card();
    auto* interface_layout = new QVBoxLayout(interface_card);
    interface_layout->setContentsMargins(16, 14, 16, 14);
    interface_layout->setSpacing(0);
    interface_layout->addWidget(text_label("INTERFACE", "eyebrow"));
    animations_ = new QCheckBox("Smooth transitions");
    QObject::connect(animations_, &QCheckBox::toggled, this, [this](bool on) {
      act("settings.set", std::string("{\"animations\":") + (on ? "true" : "false") + "}");
    });
    interface_layout->addWidget(
        card_row("Animations", "Turn them off on a machine that stutters", animations_));
    language_combo_ = new QComboBox();
    language_combo_->addItem("English", "en");
    language_combo_->setEnabled(false);
    language_combo_->setToolTip(
        "The Russian strings are not part of this build; the setting is kept so a translation can "
        "use the same record");
    interface_layout->addWidget(
        card_row("Language", "Russian is not part of this build", language_combo_));
    auto* style_button = button("Style");
    style_button->setMenu(theme_menu_);
    launcher_page_layout->addWidget(style_button, 0, Qt::AlignLeft);
    launcher_page_layout->addWidget(interface_card);

    // --- the launcher -----------------------------------------------------
    auto* launcher = card();
    auto* launcher_layout = new QVBoxLayout(launcher);
    launcher_layout->setContentsMargins(16, 14, 16, 14);
    launcher_layout->setSpacing(0);
    launcher_layout->addWidget(text_label("LAUNCHER", "eyebrow"));
    auto* launcher_control = new QWidget();
    auto* launcher_control_layout = new QVBoxLayout(launcher_control);
    launcher_control_layout->setContentsMargins(0, 0, 0, 0);
    launcher_control_layout->setSpacing(4);
    launcher_version_ = text_label("Launcher 1.0.0", "value");
    launcher_latest_ = text_label("", "hint");
    launcher_hint_ = text_label("", "hint", true);
    auto* launcher_actions = new QHBoxLayout();
    launcher_actions->setSpacing(6);
    auto* check_update = button("Check for an update");
    QObject::connect(check_update, &QPushButton::clicked, this,
                     [this] { act("update.check", "{\"component\":\"launcher\"}"); });
    update_launcher_ = button("Update the launcher", true);
    update_launcher_->setVisible(false);
    QObject::connect(update_launcher_, &QPushButton::clicked, this, [this] {
      const JsonValue* info = node("update").get("launcher");
      if (info == nullptr || !info->is_object()) return;
      const JsonValue* package = info->get("package");
      if (package == nullptr || !package->is_object()) {
        statusBar()->showMessage("the release names no package", 6000);
        return;
      }
      act("update.apply",
          "{\"url\":" + nebula::json_quote(package->string_or("url")) +
              ",\"sha256\":" + nebula::json_quote(package->string_or("sha256")) +
              ",\"size\":" + std::to_string(package->integer_or("size", 0)) +
              ",\"version\":" + nebula::json_quote(info->string_or("latest")) + "}");
    });
    launcher_actions->addWidget(check_update);
    launcher_actions->addWidget(update_launcher_);
    launcher_actions->addStretch(1);
    launcher_control_layout->addWidget(launcher_version_);
    launcher_control_layout->addWidget(launcher_latest_);
    launcher_control_layout->addWidget(launcher_hint_);
    launcher_control_layout->addLayout(launcher_actions);
    launcher_layout->addWidget(
        card_row("Version", "Launcher releases ship apart from the client", launcher_control));
    launcher_page_layout->addWidget(launcher);

    // --- recovery ----------------------------------------------------------
    auto* recovery = card();
    auto* recovery_layout = new QVBoxLayout(recovery);
    recovery_layout->setContentsMargins(16, 14, 16, 14);
    recovery_layout->setSpacing(8);
    recovery_layout->addWidget(text_label("RECOVERY", "eyebrow"));
    recovery_layout->addWidget(
        text_label("Repair writes back the launcher files that do not match the last signed "
                   "release. Roll back puts the backup from the last update back. Uninstall "
                   "removes the launcher's own files and the update record, keeping the game "
                   "folder — worlds, mods and screenshots. The launcher closes while "
                   "NebulaUpdater.exe works.",
                   "hint", true));
    auto* recovery_actions = new QHBoxLayout();
    recovery_actions->setSpacing(6);
    auto* repair_button = button("Repair the installation");
    QObject::connect(repair_button, &QPushButton::clicked, this, [this] { repair_launcher(); });
    auto* rollback_button = button("Roll back the last update");
    QObject::connect(rollback_button, &QPushButton::clicked, this,
                     [this] { rollback_launcher(); });
    auto* uninstall_button = button("Uninstall the launcher");
    uninstall_button->setProperty("danger", true);
    QObject::connect(uninstall_button, &QPushButton::clicked, this,
                     [this] { uninstall_launcher(); });
    recovery_actions->addWidget(repair_button);
    recovery_actions->addWidget(rollback_button);
    recovery_actions->addWidget(uninstall_button);
    recovery_actions->addStretch(1);
    recovery_layout->addLayout(recovery_actions);
    launcher_page_layout->addWidget(recovery);

    // --- diagnostics ------------------------------------------------------
    auto* advanced = card();
    auto* advanced_layout = new QVBoxLayout(advanced);
    advanced_layout->setContentsMargins(16, 14, 16, 14);
    advanced_layout->setSpacing(0);
    advanced_layout->addWidget(text_label("INSTALLATION", "eyebrow"));
    auto* log_control = new QWidget();
    auto* log_layout = new QVBoxLayout(log_control);
    log_layout->setContentsMargins(0, 0, 0, 0);
    log_layout->setSpacing(4);
    set_log_file_ = text_label("", "path", true);
    auto* open_logs = button("Open the log");
    QObject::connect(open_logs, &QPushButton::clicked, this,
                     [this] { act("shell.open", "{\"which\":\"logs\"}"); });
    log_layout->addWidget(set_log_file_);
    log_layout->addWidget(open_logs, 0, Qt::AlignLeft);
    log_control->setParent(advanced);
    log_control->hide();
    auto* install_control = new QWidget();
    auto* install_control_layout = new QVBoxLayout(install_control);
    install_control_layout->setContentsMargins(0, 0, 0, 0);
    install_control_layout->setSpacing(4);
    set_platform_ = text_label("", "value");
    set_install_dir_ = text_label("", "path", true);
    set_integrity_ = text_label("", "hint", true);
    auto* open_install = button("Open the launcher folder");
    QObject::connect(open_install, &QPushButton::clicked, this,
                     [this] { act("shell.open", "{\"which\":\"install\"}"); });
    install_control_layout->addWidget(set_platform_);
    install_control_layout->addWidget(set_install_dir_);
    install_control_layout->addWidget(set_integrity_);
    install_control_layout->addWidget(open_install, 0, Qt::AlignLeft);
    advanced_layout->addWidget(
        card_row("This installation", "For a problem report", install_control));
    advanced_page_layout->addWidget(advanced);

    advanced_page_layout->addStretch(1);
    game_page_layout->addStretch(1);
    launcher_page_layout->addStretch(1);
    sections->addWidget(game_page);
    sections->addWidget(launcher_page);
    sections->addWidget(advanced_page);
    auto* settings_body = new QHBoxLayout();
    settings_body->setSpacing(18);
    auto* settings_rail = new QWidget();
    settings_rail->setObjectName("routeBar");
    settings_rail->setFixedWidth(146);
    auto* section_links = new QVBoxLayout(settings_rail);
    section_links->setContentsMargins(8, 8, 8, 8);
    section_links->setSpacing(4);
    const QStringList titles{"Game", "Launcher", "Advanced"};
    for (int index = 0; index < titles.size(); ++index) {
      auto* entry = button(titles[index]);
      entry->setAutoExclusive(true);
      entry->setCheckable(true);
      section_links->addWidget(entry);
      entry->setChecked(index == 0);
      QObject::connect(entry, &QPushButton::clicked, sections,
                       [sections, index] { sections->setCurrentIndex(index); });
    }
    section_links->addStretch();
    settings_body->addWidget(settings_rail);
    settings_body->addWidget(sections, 1);
    root_layout->addLayout(settings_body, 1);
    return page_of(content);
  }

  Call call_;
  Quit on_quit_;
  QNetworkAccessManager* network_ = nullptr;
  QTimer* timer_ = nullptr;
  QStackedWidget* pages_ = nullptr;
  QWidget* dock_ = nullptr;
  QSizeGrip* grip_ = nullptr;
  QWidget* caption_ = nullptr;
  std::vector<QPushButton*> routes_;
  QWidget* navigation_ = nullptr;
  QMenu* theme_menu_ = nullptr;
  QMenu* account_menu_ = nullptr;
  QPushButton* home_play_ = nullptr;
  QWidget* shortcuts_ = nullptr;
  QLineEdit* server_filter_ = nullptr;
  QListWidget* saved_ = nullptr;
  QLabel* server_note_ = nullptr;
  QPushButton* server_action_ = nullptr;
  QWidget* installation_ = nullptr;
  JsonValue state_;
  std::string last_poll_;
  bool busy_ = false;

  std::vector<NavButton*> nav_;
  QString palette_path_;
  int palette_index_ = -1;

  FlowGrid* tile_grid_ = nullptr;
  FlowGrid* version_grid_ = nullptr;
  FlowGrid* skins_grid_ = nullptr;

  // home
  QLabel* top_face_ = nullptr;
  QLabel* top_account_ = nullptr;
  QLabel* hero_status_copy_ = nullptr;
  QLabel* hero_client_ = nullptr;
  QLabel* hero_status_ = nullptr;
  QLabel* hero_dot_ = nullptr;
  QLabel* hero_face_ = nullptr;
  QLabel* hero_account_ = nullptr;
  QLabel* hero_account_detail_ = nullptr;
  QPushButton* hero_sign_in_ = nullptr;
  QPushButton* manage_account_ = nullptr;
  QLineEdit* named_nick_ = nullptr;
  QPushButton* named_button_ = nullptr;
  QLabel* named_error_ = nullptr;
  QPushButton* play_ = nullptr;
  QLabel* play_hint_ = nullptr;

  QWidget* progress_card_ = nullptr;
  QLabel* stage_ = nullptr;
  QLabel* percent_label_ = nullptr;
  QString dismissed_failure_;
  bool failure_dismissed_ = false;
  QProgressBar* bar_ = nullptr;
  QPropertyAnimation* progress_motion_ = nullptr;
  QLabel* run_diagnostics_ = nullptr;
  QLabel* progress_detail_ = nullptr;
  QPushButton* cancel_ = nullptr;
  QWidget* banner_ = nullptr;
  QLabel* banner_title_ = nullptr;
  QLabel* banner_text_ = nullptr;
  QLabel* client_state_ = nullptr;
  QLabel* client_value_ = nullptr;
  QLabel* client_sub_ = nullptr;
  QPushButton* client_action_ = nullptr;
  QLabel* integrity_state_ = nullptr;
  QLabel* integrity_value_ = nullptr;
  QLabel* java_state_ = nullptr;
  QLabel* java_value_ = nullptr;
  QLabel* java_sub_ = nullptr;
  QLabel* java_problem_ = nullptr;
  QLabel* java_path_ = nullptr;
  QPushButton* java_install_ = nullptr;
  QPushButton* java_choose_ = nullptr;
  QLabel* folder_value_ = nullptr;
  QLabel* folder_sub_ = nullptr;
  QWidget* last_card_ = nullptr;
  QLabel* last_at_ = nullptr;
  QLabel* last_mode_ = nullptr;
  QLabel* last_client_ = nullptr;
  QLabel* last_exit_ = nullptr;
  QLabel* last_uptime_ = nullptr;

  // news
  QPushButton* release_button_ = nullptr;
  QLabel* news_launcher_ = nullptr;
  QLabel* news_client_ = nullptr;
  QLabel* news_launcher_notes_ = nullptr;
  QLabel* news_client_notes_ = nullptr;

  // versions
  QLabel* profile_name_ = nullptr;
  QLabel* profile_sub_ = nullptr;
  QLabel* profile_state_ = nullptr;
  QLabel* profile_dir_ = nullptr;
  QListWidget* versions_list_ = nullptr;

  // accounts
  QLineEdit* accounts_nick_ = nullptr;
  QLabel* accounts_hint_ = nullptr;
  QVBoxLayout* accounts_list_ = nullptr;
  QString accounts_rows_signature_;

  // servers
  QLineEdit* server_name_ = nullptr;
  QLineEdit* server_address_ = nullptr;
  QListWidget* servers_list_ = nullptr;
  QLabel* servers_empty_ = nullptr;

  // skins
  QLabel* skins_state_ = nullptr;
  QLabel* skins_name_ = nullptr;
  QLabel* skins_uuid_ = nullptr;
  QLabel* skins_hint_ = nullptr;
  QWidget* skins_code_row_ = nullptr;
  QLabel* skins_code_ = nullptr;
  QLabel* skins_address_ = nullptr;
  QPushButton* skins_connect_ = nullptr;
  QPushButton* skins_cancel_ = nullptr;
  QPushButton* skins_disconnect_ = nullptr;
  QLabel* skins_face_ = nullptr;
  QImage preview_skin_;
  bool preview_slim_ = false;
  QPushButton* rotate_ = nullptr;
  QLabel* skins_stage_ = nullptr;
  QComboBox* skins_model_ = nullptr;
  QPushButton* skins_upload_ = nullptr;
  QPushButton* skins_delete_ = nullptr;
  QLabel* skins_file_hint_ = nullptr;
  QListWidget* skins_history_ = nullptr;
  QLabel* skins_history_empty_ = nullptr;
  QString current_skin_url_;
  QStringList server_ids_;
  QStringList server_rows_signature_;
  QString account_skin_url_;
  QString avatar_profile_uuid_;
  QString avatar_cache_checked_;
  QString avatar_profile_skin_;
  bool avatar_profile_requested_ = false;
  QStringList account_signature_;
  std::string chosen_skin_base64_;
  bool chosen_skin_ready_ = false;

  // settings
  QLineEdit* set_game_dir_ = nullptr;
  QLabel* set_java_ = nullptr;
  QLabel* set_java_path_ = nullptr;
  QPushButton* set_java_install_ = nullptr;
  QPushButton* set_java_choose_ = nullptr;
  QComboBox* memory_combo_ = nullptr;
  QSpinBox* window_width_ = nullptr;
  QSpinBox* window_height_ = nullptr;
  QLineEdit* jvm_args_ = nullptr;
  QComboBox* language_combo_ = nullptr;
  QCheckBox* animations_ = nullptr;
  QLabel* launcher_version_ = nullptr;
  QLabel* launcher_latest_ = nullptr;
  QLabel* launcher_hint_ = nullptr;
  QPushButton* update_launcher_ = nullptr;
  QLabel* set_platform_ = nullptr;
  QLabel* set_install_dir_ = nullptr;
  QLabel* set_integrity_ = nullptr;
  QLabel* set_log_file_ = nullptr;
  QLabel* about_launcher_ = nullptr;
  QLabel* about_client_ = nullptr;
  QLabel* about_game_ = nullptr;
  QPushButton* menu_sign_in_ = nullptr;
  QPushButton* menu_refresh_ = nullptr;
  QPushButton* menu_sign_out_ = nullptr;
  QComboBox* account_switch_ = nullptr;

  bool editing_memory_ = false;
  bool editing_jvm_ = false;
};

// The module. `ui.run` builds the window on this thread, hands it the state Core
// answers, and returns when the window is closed: one event loop, one window.
class UI final : public nebula::Module {
 public:
  using Module::Module;

  static const NebulaModuleInfo& info() {
    static const NebulaDep dependencies[] = {
        {NEBULA_LIT("Nebula.Core"), NEBULA_LIT("1.0.0")},
    };
    static const NebulaModuleInfo value = {sizeof(NebulaModuleInfo),
                                          NEBULA_ABI_VERSION,
                                          NEBULA_LIT("Nebula.UI"),
                                          NEBULA_LIT("1.0.0"),
                                          NEBULA_LIT("1.0.0"),
                                          1,
                                          dependencies,
                                          1,
                                          NEBULA_LIT("Nebula.UI")};
    return value;
  }

  int32_t handle(const std::string& command, const std::string& args, std::string& out,
                 std::string& error) override {
    if (command == "selftest") {
      out = "{\"module\":\"Nebula.UI\",\"abi\":" + std::to_string(NEBULA_ABI_VERSION) +
            ",\"qt\":true,\"pages\":7}";
      return NEBULA_OK;
    }
    if (command == "ui.run") return run_window(out, error);
    error = "unknown command " + command;
    return NEBULA_E_NOT_FOUND;
  }

 private:
  int32_t run_window(std::string& out, std::string& error) {
    if (!host().available("Nebula.Core")) {
      error = "the Nebula.Core module is not loaded: the window has nothing to render";
      return NEBULA_E_STATE;
    }
    int argc = 1;
    static char name[] = "Nebula";
    static char* argv[] = {name, nullptr};
    QApplication application(argc, argv);
    application.setApplicationName("Nebula");
    application.setApplicationDisplayName("Nebula");
    application.setStyleSheet(qt(kStyle));

    auto call = [this](std::string_view command, const std::string& args, std::string& answer) {
      return host().call("Nebula.Core", command, args, answer);
    };
    LauncherWindow window(call, [] {});
    QScreen* screen = QGuiApplication::screenAt(QCursor::pos());
    if (screen == nullptr) screen = QGuiApplication::primaryScreen();
    if (screen != nullptr) {
      const QRect bounds = screen->availableGeometry();
      window.resize(window.size().boundedTo(bounds.size()));
      window.move(bounds.x() + qMax(0, (bounds.width() - window.width()) / 2),
                  bounds.y() + qMax(0, (bounds.height() - window.height()) / 2));
    }
    window.show();
    // Core asks the window to close when NebulaUpdater.exe is about to replace
    // or remove the files that are running: the updater waits for this process
    // to exit before it touches them, so a window that never closed would
    // leave the update waiting. The queued call closes the window on this
    // thread after the command that emitted the event has returned.
    void* subscription = host().subscribe("core:quit", &UI::core_quit, &window);

    // The window reads the state Core publishes: its own poll is what keeps the
    // bar moving while a preparation runs, and every action refreshes it.
    const std::string state = state_json();
    const auto document = nebula::parse_json(state, nullptr);
    if (document && document->is_object()) window.apply_state(*document);
    application.exec();
    host().unsubscribe(subscription);
    out = "{\"closed\":true}";
    return NEBULA_OK;
  }

  static void NEBULA_CALL core_quit(void* user, NebulaStr, NebulaStr) {
    auto* window = static_cast<LauncherWindow*>(user);
    if (window == nullptr) return;
    QMetaObject::invokeMethod(window, [window] { window->close(); }, Qt::QueuedConnection);
  }

  std::string state_json() {
    std::string answer;
    if (host().call("Nebula.Core", "state", "{}", answer) != NEBULA_OK) return "{}";
    return answer;
  }
};

}  // namespace

NEBULA_EXPORTS(UI)
