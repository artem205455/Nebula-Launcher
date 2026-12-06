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
#include <QtCore/QCoreApplication>
#include <QtCore/QEasingCurve>
#include <QtCore/QEvent>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QHash>
#include <QtCore/QPointF>
#include <QtCore/QPropertyAnimation>
#include <QtCore/QRect>
#include <QtCore/QSignalBlocker>
#include <QtCore/QString>
#include <QtCore/QStringList>
#include <QtCore/QTimer>
#include <QtCore/QUrl>
#include <QtCore/QVariant>
#include <QtGui/QCloseEvent>
#include <QtGui/QColor>
#include <QtGui/QFont>
#include <QtGui/QIcon>
#include <QtGui/QImage>
#include <QtGui/QPaintEvent>
#include <QtGui/QPainter>
#include <QtGui/QPixmap>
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
#include <QtWidgets/QGridLayout>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QListWidget>
#include <QtWidgets/QListWidgetItem>
#include <QtWidgets/QMainWindow>
#include <QtWidgets/QMessageBox>
#include <QtWidgets/QProgressBar>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QScrollArea>
#include <QtWidgets/QSizePolicy>
#include <QtWidgets/QSpinBox>
#include <QtWidgets/QStackedWidget>
#include <QtWidgets/QStatusBar>
#include <QtWidgets/QStyle>
#include <QtWidgets/QVBoxLayout>
#include <QtWidgets/QWidget>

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
  background: #0a0e16; color: #edf2f8; font-size: 13px;
  font-family: "Manrope", "Segoe UI", Arial, sans-serif;
  selection-background-color: #168cff; selection-color: #ffffff;
}
QWidget#sidebar { background: #0b1017; border-right: 1px solid rgba(140,168,205,26); }
QWidget#card, QWidget#tile, QWidget#hero, QWidget#account {
  border: 1px solid rgba(173,198,228,36); border-radius: 10px; background: #101722;
}
QWidget#tile { background: #111926; }
QWidget#hero { border-radius: 10px; background: #101722; }
QWidget#account { border-radius: 10px; background: #0d131d; }
QWidget#banner { background: #1a1420; border: 1px solid #4a2b45; border-radius: 12px; }
QWidget#hairline { background: rgba(140,168,205,26); }
QScrollArea, QScrollArea > QWidget > QWidget { background: transparent; border: none; }
QLabel { background: transparent; }
QLabel[role="eyebrow"] { color: #6b7a8f; font-size: 11px; font-weight: 700; letter-spacing: 1px; }
QLabel[role="title"] { color: #edf2f8; font-size: 24px; font-weight: 700; }
QLabel[role="sub"] { color: #9aa7b8; font-size: 13px; }
QLabel[role="label"] { color: #edf2f8; font-weight: 600; }
QLabel[role="hint"] { color: #8b99ac; font-size: 12px; }
QLabel[role="value"] { color: #edf2f8; font-size: 14px; font-weight: 600; }
QLabel[role="big"] { color: #f3f7ff; font-size: 17px; font-weight: 700; }
QLabel[role="path"] { color: #8b99ac; font-size: 11px; font-family: "Cascadia Mono", "Consolas", monospace; }
QLabel[role="warn"] { color: #ffc46b; font-size: 12px; }
QLabel[role="error"] { color: #ff8a8a; font-size: 12px; }
QLabel[role="accent"] { color: #58b4ff; font-weight: 700; }
QLabel[role="heroTitle"] { color: #edf2f8; font-size: 30px; font-weight: 800; }
QLabel[role="heroSub"] { color: #9aa7b8; font-size: 13px; }
QLabel[role="heroAccount"] { color: #edf2f8; font-size: 14px; font-weight: 600; }
QLabel#brand { color: #f3f7ff; font-size: 16px; font-weight: 800; }
QLabel#brandSub { color: #6f7f96; font-size: 10px; font-weight: 700; }
QLabel#heroName { color: #f3f7ff; font-size: 19px; font-weight: 700; }
QLabel#heroHint { color: #93a1b4; font-size: 12px; }
QLabel#sideName { color: #dfe8f4; font-size: 12px; font-weight: 600; }
QLabel#sideHint { color: #7f8ea3; font-size: 11px; }
QLabel#mark {
  background: #12203a; border: 1px solid #24457a; border-radius: 11px;
  color: #60a5fa; font-size: 20px; font-weight: 800;
}
QLabel#markImage { background: transparent; border: none; }
QLabel#pill, QLabel#pillOff, QLabel#pillMuted {
  border-radius: 8px; padding: 2px 8px; font-size: 11px; font-weight: 700;
}
QLabel#pill { background: rgba(47,124,246,26); border: 1px solid rgba(53,184,255,64); color: #8fd8ff; }
QLabel#pillOff { background: rgba(255,196,107,20); border: 1px solid rgba(255,196,107,58); color: #ffc46b; }
QLabel#pillMuted { background: rgba(140,168,205,16); border: 1px solid rgba(140,168,205,44); color: #9aa7b8; }
QLabel#dotOk { background: #58d19a; border-radius: 4px; }
QLabel#dotWarn { background: #ffc46b; border-radius: 4px; }
QPushButton {
  background: #131c29; border: 1px solid rgba(173,198,228,56); border-radius: 7px;
  padding: 7px 14px; color: #dfe7f2; font-weight: 600;
}
QPushButton:hover { background: #18212f; border-color: rgba(88,180,255,130); color: #ffffff; }
QPushButton:pressed { background: #0e1723; border-color: rgba(22,140,255,150); }
QPushButton:disabled { color: #5a6879; background: #0d141d; border-color: rgba(173,198,228,20); }
QPushButton:focus { border-color: #58b4ff; }
QPushButton[primary="true"] {
  background: qlineargradient(x1:0, y1:0, x2:1, y2:0.45, stop:0 #1388f4, stop:1 #1264ce);
  border: 1px solid rgba(88,180,255,150); color: #ffffff; font-weight: 700;
}
QPushButton[primary="true"]:hover {
  background: qlineargradient(x1:0, y1:0, x2:1, y2:0.45, stop:0 #2a9bfb, stop:1 #1472e0);
  border-color: rgba(88,180,255,190);
}
QPushButton[primary="true"]:pressed { background: #1264ce; }
QPushButton[primary="true"]:disabled { background: #17233a; border-color: #1e2f49; color: #56688a; }
QPushButton[danger="true"] { background: #241722; border-color: #5c3a4c; color: #ffb4c8; }
QPushButton[danger="true"]:hover { background: #33202e; border-color: #8f5570; }
QPushButton#nav { background: transparent; border: none; padding: 0; }
QPushButton[tab="true"] {
  background: transparent; border: 1px solid transparent; border-radius: 7px;
  padding: 8px 12px; color: #9aa7b8; font-weight: 600; text-align: left;
}
QPushButton[tab="true"]:hover { background: rgba(88,180,255,20); color: #edf2f8; }
QPushButton[tab="true"]:checked {
  background: qlineargradient(x1:0, y1:0, x2:1, y2:0.45, stop:0 rgba(19,136,244,70),
                              stop:1 rgba(18,100,206,30));
  border-color: rgba(88,180,255,120); color: #ffffff;
}
QPushButton#play {
  background: qlineargradient(x1:0, y1:0, x2:1, y2:0.45, stop:0 #1388f4, stop:1 #1264ce);
  border: 1px solid rgba(88,180,255,170); border-radius: 10px; color: #ffffff;
  font-size: 19px; font-weight: 800;
}
QPushButton#play:hover {
  background: qlineargradient(x1:0, y1:0, x2:1, y2:0.45, stop:0 #2a9bfb, stop:1 #1472e0);
}
QPushButton#play:pressed { background: #1264ce; }
QPushButton#play:disabled { background: #17233a; border-color: #1e2f49; color: #56688a; }
QLineEdit, QComboBox, QSpinBox {
  background: #0c131c; border: 1px solid rgba(140,168,205,44); border-radius: 9px;
  padding: 7px 10px; color: #e8eef7;
}
QLineEdit:hover, QComboBox:hover, QSpinBox:hover { border-color: rgba(140,168,205,80); }
QLineEdit:focus, QComboBox:focus, QSpinBox:focus { border-color: #35b8ff; }
QLineEdit:disabled, QComboBox:disabled, QSpinBox:disabled {
  color: #5a6879; background: #0d141d;
}
QLineEdit::placeholder { color: #63728a; }
QComboBox QAbstractItemView {
  background: #0f1620; border: 1px solid rgba(140,168,205,44);
  selection-background-color: #1d4ed8; selection-color: #ffffff;
  border-radius: 9px; padding: 4px;
}
QSpinBox::up-button, QSpinBox::down-button { width: 16px; border: none; background: transparent; }
QSpinBox::up-arrow, QSpinBox::down-arrow { image: none; border: none; width: 0; height: 0; }
QProgressBar {
  background: #0c131c; border: 1px solid rgba(140,168,205,30); border-radius: 5px;
  height: 8px; text-align: center; color: transparent;
}
QProgressBar::chunk { background: #35b8ff; border-radius: 4px; }
QListWidget {
  background: #0c131c; border: 1px solid rgba(140,168,205,30); border-radius: 10px; padding: 4px;
}
QListWidget::item { padding: 8px 10px; border-radius: 8px; }
QListWidget::item:hover { background: #16202e; }
QListWidget::item:selected { background: rgba(47,124,246,54); color: #ffffff; }
QCheckBox { color: #d5e0ee; spacing: 8px; }
QCheckBox::indicator {
  width: 16px; height: 16px; border-radius: 5px;
  border: 1px solid rgba(140,168,205,64); background: #0c131c;
}
QCheckBox::indicator:hover { border-color: #35b8ff; }
QCheckBox::indicator:checked { background: #2f7cf6; border-color: #35b8ff; }
QCheckBox::indicator:disabled { background: #0d141d; border-color: rgba(140,168,205,16); }
QStatusBar { background: #0b1017; color: #8b99ac; border-top: 1px solid rgba(140,168,205,26); }
QScrollBar:vertical { background: transparent; width: 10px; margin: 2px; }
QScrollBar::handle:vertical { background: #22314a; border-radius: 5px; min-height: 32px; }
QScrollBar::handle:vertical:hover { background: #2f4368; }
QScrollBar::add-line, QScrollBar::sub-line { height: 0; }
QScrollBar::add-page, QScrollBar::sub-page { background: transparent; }
QToolTip {
  background: #0f1620; color: #e8eef7; border: 1px solid rgba(140,168,205,44); padding: 4px;
}
)QSS";

QString qt(std::string_view text) {
  return QString::fromUtf8(text.data(), static_cast<int>(text.size()));
}

QString field(const JsonValue& value, const char* key) {
  return qt(value.string_or(key));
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
  layout->addLayout(texts, 1);
  if (control != nullptr) layout->addWidget(control, 0, Qt::AlignRight | Qt::AlignVCenter);
  return row;
}

QWidget* page_header(const QString& eyebrow, const QString& title, const QString& sub) {
  auto* head = new QWidget();
  auto* layout = new QVBoxLayout(head);
  layout->setContentsMargins(2, 0, 2, 2);
  layout->setSpacing(3);
  layout->addWidget(text_label(eyebrow, "eyebrow"));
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
  animation->setDuration(150);
  animation->setStartValue(0.0);
  animation->setEndValue(1.0);
  animation->setEasingCurve(QEasingCurve::InOutQuad);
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
    widgets_.push_back(widget);
    reflow(columns_ > 0 ? columns_ : 1);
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

// The rail is the design's waybar: one vertical strip of glyphs on the left of
// the window, and nothing else. A page is one glyph, the glyph carries the name
// in a tooltip rather than in the rail, and the current page is marked by a blue
// fill with an accent bar on its left edge. Four pages are four glyphs: Play,
// Friends, News and Settings, which is the whole navigation the window has.
class NavButton final : public QPushButton {
 public:
  enum class Glyph { Play, Friends, News, Settings };

  NavButton(Glyph glyph, const QString& name) : QPushButton(name), glyph_(glyph) {
    setCheckable(true);
    setCursor(Qt::PointingHandCursor);
    setToolTip(name);
    setAccessibleName(name);
    setObjectName("nav");
    setFixedSize(48, 48);
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
  }

 protected:
  void paintEvent(QPaintEvent* event) override {
    Q_UNUSED(event);
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const QRectF box = QRectF(rect()).adjusted(4.0, 4.0, -4.0, -4.0);
    const bool current = isChecked();
    if (current || underMouse()) {
      painter.setPen(Qt::NoPen);
      painter.setBrush(current ? QColor(0x16, 0x8c, 0xff, 0x2e) : QColor(0xff, 0xff, 0xff, 0x0c));
      painter.drawRoundedRect(box, 10, 10);
    }
    if (current) {
      painter.setPen(Qt::NoPen);
      painter.setBrush(QColor(0x16, 0x8c, 0xff));
      painter.drawRoundedRect(QRectF(0.0, box.center().y() - 15.0, 3.0, 30.0), 1.5, 1.5);
    }
    if (hasFocus()) {
      QPen focus(QColor(0x58, 0xb4, 0xff));
      focus.setWidthF(1.2);
      painter.setPen(focus);
      painter.setBrush(Qt::NoBrush);
      painter.drawRoundedRect(box, 10, 10);
    }
    const QColor colour = current ? QColor(0x58, 0xb4, 0xff)
                                  : (underMouse() ? QColor(0xed, 0xf2, 0xf8)
                                                  : QColor(0x9a, 0xa7, 0xb8));
    QPen pen(colour);
    pen.setWidthF(1.7);
    pen.setCapStyle(Qt::RoundCap);
    pen.setJoinStyle(Qt::RoundJoin);
    painter.setPen(pen);
    painter.setBrush(Qt::NoBrush);
    draw_glyph(painter, box.center());
  }

 private:
  void draw_glyph(QPainter& painter, const QPointF& centre) const {
    const double x = centre.x();
    const double y = centre.y();
    switch (glyph_) {
      case Glyph::Play: {
        QPolygonF triangle;
        triangle << QPointF(x - 5.5, y - 8.0) << QPointF(x + 8.0, y)
                 << QPointF(x - 5.5, y + 8.0);
        painter.setBrush(colour_of(painter));
        painter.drawPolygon(triangle);
        painter.setBrush(Qt::NoBrush);
        break;
      }
      case Glyph::Friends: {
        painter.drawEllipse(QPointF(x - 3.0, y - 4.0), 3.0, 3.0);
        painter.drawEllipse(QPointF(x + 4.6, y - 2.6), 2.4, 2.4);
        painter.drawArc(QRectF(x - 8.2, y + 0.6, 10.4, 8.0), 0, 180 * 16);
        painter.drawArc(QRectF(x - 0.4, y + 1.6, 9.0, 7.0), 0, 180 * 16);
        break;
      }
      case Glyph::News: {
        painter.drawRoundedRect(QRectF(x - 8.0, y - 8.0, 13.0, 16.0), 2.0, 2.0);
        painter.drawRoundedRect(QRectF(x + 5.0, y - 4.0, 3.0, 12.0), 1.5, 1.5);
        painter.drawLine(QPointF(x - 5.4, y - 4.2), QPointF(x + 2.0, y - 4.2));
        painter.drawLine(QPointF(x - 5.4, y - 0.6), QPointF(x + 2.0, y - 0.6));
        painter.drawLine(QPointF(x - 5.4, y + 3.0), QPointF(x - 0.6, y + 3.0));
        break;
      }
      case Glyph::Settings: {
        const double rows[] = {-5.4, 0.0, 5.4};
        const double knobs[] = {-2.6, 3.2, -1.0};
        for (int index = 0; index < 3; ++index) {
          painter.drawLine(QPointF(x - 8.0, y + rows[index]), QPointF(x + 8.0, y + rows[index]));
          painter.setBrush(colour_of(painter));
          painter.drawEllipse(QPointF(x + knobs[index], y + rows[index]), 2.2, 2.2);
          painter.setBrush(Qt::NoBrush);
        }
        break;
      }
    }
  }

  QColor colour_of(const QPainter& painter) const { return painter.pen().color(); }

  Glyph glyph_;
};

// The window's own icon comes from the EXE's real icon resource: Explorer,
// Properties, the taskbar and the title bar then show the same picture. A PNG
// beside the executable would be a second source an update could forget.
QIcon brand_icon() {
#ifdef _WIN32
  HICON handle = LoadIcon(GetModuleHandle(nullptr), MAKEINTRESOURCE(1));
  if (handle != nullptr) {
    const QImage image = QImage::fromHICON(handle);
    DestroyIcon(handle);
    if (!image.isNull()) return QIcon(QPixmap::fromImage(image));
  }
#endif
  return QApplication::windowIcon();
}

// The skin is one 64x64 (or 64x32) texture, and the window draws the player
// from it: the face for the account row, and the body for the Skins page.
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

QImage skin_body(const QImage& texture, bool slim) {
  if (texture.isNull() || texture.width() < 64 || texture.height() < 32) return QImage();
  QImage canvas(16, 32, QImage::Format_ARGB32);
  canvas.fill(Qt::transparent);
  QPainter painter(&canvas);
  auto part = [&painter, &texture](int x, int y, int w, int h, int dx, int dy) {
    painter.drawImage(QRect(dx, dy, w, h), texture, QRect(x, y, w, h));
  };
  part(8, 8, 8, 8, 4, 0);                              // head
  if (texture.height() >= 64) part(40, 8, 8, 8, 4, 0);   // hat
  part(20, 20, 8, 12, 4, 8);                             // body
  if (texture.height() >= 64) part(20, 36, 8, 12, 4, 8);  // body overlay
  const int arm = slim ? 3 : 4;
  part(44, 20, arm, 12, 4 + 8, 8);                        // right arm
  if (texture.height() >= 64) part(44, 36, arm, 12, 4 + 8, 8);
  part(4, 20, arm, 12, 4 - arm, 8);                        // left arm
  if (texture.height() >= 64) part(4, 36, arm, 12, 4 - arm, 8);
  part(4, 20, 4, 12, 4, 20);                              // right leg
  if (texture.height() >= 64) part(4, 36, 4, 12, 4, 20);
  part(20, 20, 4, 12, 8, 20);                             // left leg
  if (texture.height() >= 64) part(20, 36, 4, 12, 8, 20);
  painter.end();
  return canvas;
}

// The window. It is one QMainWindow with a rail and five pages, and it never
// does work of its own: every action is one Nebula.Core command.
class LauncherWindow final : public QMainWindow {
 public:
  using Call = std::function<int32_t(std::string_view, const std::string&, std::string&)>;
  using Quit = std::function<void()>;

  LauncherWindow(Call call, Quit on_quit)
      : call_(std::move(call)), on_quit_(std::move(on_quit)) {
    setWindowTitle("Nebula");
    setWindowIcon(brand_icon());
    resize(1240, 780);
    setMinimumSize(940, 600);
    network_ = new QNetworkAccessManager(this);

    auto* central = new QWidget();
    auto* layout = new QHBoxLayout(central);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(build_sidebar(), 0);
    pages_ = new QStackedWidget();
    pages_->addWidget(build_home());
    pages_->addWidget(build_friends());
    pages_->addWidget(build_news());
    pages_->addWidget(build_settings());
    layout->addWidget(pages_, 1);
    setCentralWidget(central);
    statusBar()->showMessage("Ready");
    set_page(0);

    timer_ = new QTimer(this);
    timer_->setInterval(400);
    QObject::connect(timer_, &QTimer::timeout, this, [this] { poll(); });
    timer_->start();
  }

  LauncherWindow(const LauncherWindow&) = delete;
  LauncherWindow& operator=(const LauncherWindow&) = delete;

  void apply_state(const JsonValue& state) {
    state_ = state;
    if (flag(state_, "quit", false)) {
      // The launcher update is downloaded and its updater waits for this
      // process to exit: closing the window releases the files it has loaded.
      // Core published this in the state because the window polls the state and
      // had no listener for the event the update used to rely on.
      QCoreApplication::quit();
    }
    const JsonValue& account = node("account");
    const JsonValue& client = node("client");
    const JsonValue& java = node("java");
    const JsonValue& profile = node("profile");
    const JsonValue& optifine = node("optifine");
    const JsonValue& integrity = node("integrity");
    const JsonValue& run = node("run");
    const JsonValue& skins = node("skins");
    const JsonValue& servers = node("servers");
    const JsonValue& last = node("lastLaunch");
    const JsonValue& sign_in = node("signIn");

    const bool signed_in = flag(account, "signedIn", false);
    const QString player = signed_in ? field(account, "name") : QStringLiteral("Not signed in");
    hero_account_->setText(player);
    top_account_->setText(player);
    hero_sign_in_->setVisible(!signed_in);
    hero_sign_out_->setVisible(signed_in);
    // The Nebula Account form is the way in for a player who has no Microsoft
    // account: it is hidden once either identity is signed in, so one window
    // shows one way in at a time.
    if (named_nick_ != nullptr) {
      named_nick_->setVisible(!signed_in);
      named_password_->setVisible(!signed_in);
      named_button_->setVisible(!signed_in);
      named_error_->setVisible(!signed_in);
    }
    // The form follows Core's own state: a request that is in flight keeps the
    // button disabled, and the sentence a refusal carried is shown under the
    // form until the next attempt. Nothing here waits for the request itself.
    const JsonValue& named_sign_in = node("namedSignIn");
    if (named_button_ != nullptr) {
      const bool waiting = field(named_sign_in, "state") == "waiting";
      const QString detail = field(named_sign_in, "detail");
      named_button_->setEnabled(!waiting);
      named_button_->setText(waiting ? QStringLiteral("Signing in…")
                                    : QStringLiteral("Sign in with a Nebula Account"));
      named_nick_->setEnabled(!waiting);
      named_password_->setEnabled(!waiting);
      if (!waiting) named_error_->setText(signed_in ? QString() : detail);
    }
    menu_sign_in_->setVisible(!signed_in);
    menu_refresh_->setVisible(signed_in);
    menu_sign_out_->setVisible(signed_in);
    // The product is free: a signed-in account plays, and nothing of it is
    // checked before the button works.
    const QString account_detail = signed_in ? QStringLiteral("Minecraft Java Edition")
                                             : field(sign_in, "detail");
    hero_account_detail_->setText(account_detail);
    // The rail is one strip of glyphs, so what stands under it is the picture,
    // the name and one short line; the rest is in the settings tab.
    hero_status_copy_->setText(signed_in ? field(account, "name") : QStringLiteral("1.8.9"));
    hero_status_copy_->setToolTip(signed_in
                                      ? field(account, "name") + " · Minecraft 1.8.9"
                                      : "Minecraft 1.8.9 · Forge 11.15.1.2318");
    account_head_name_->setText(signed_in ? player : QStringLiteral("Not signed in"));
    account_license_->setText(signed_in ? player + " · " + account_detail : account_detail);

    const QString client_version = field(client, "version");
    const bool client_installed = flag(client, "installed", false);
    const bool client_healthy = flag(client, "healthy", false);
    const QString mode = field(state_, "mode");
    const bool optifine_wanted = mode == "forge-optifine";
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
    hero_subtitle_->setText(optifine_wanted ? QStringLiteral("Minecraft 1.8.9 · Forge + OptiFine")
                                           : QStringLiteral("Minecraft 1.8.9 · Forge 11.15.1.2318"));
    hero_status_->setText(!client_installed ? QStringLiteral("The client is not installed")
                                           : (prepared ? QStringLiteral("Ready to play")
                                                       : QStringLiteral("The profile is not prepared")));
    set_dot(hero_dot_, prepared && client_healthy && java_found);

    // --- the launch bar ---------------------------------------------------
    if (home_mode_label_ != nullptr) {
      home_mode_label_->setText(optifine_wanted ? QStringLiteral("Forge 11.15.1.2318 · OptiFine")
                                                : QStringLiteral("Forge 11.15.1.2318"));
    }
    for (QPushButton* segment : {mode_forge_, mode_optifine_, profile_forge_, profile_optifine_}) {
      if (segment == nullptr) continue;
      const bool active = segment->property("modeValue").toString() == mode;
      if (segment->property("primary").toBool() != active) {
        segment->setProperty("primary", active);
        segment->style()->unpolish(segment);
        segment->style()->polish(segment);
      }
    }

    // --- the run bar ------------------------------------------------------
    stage_->setText(stage.isEmpty() ? QStringLiteral("idle") : stage);
    percent_label_->setText(QString::number(percent) + "%");
    bar_->setValue(percent);
    progress_detail_->setText(field(run, "detail"));
    progress_card_->setVisible(working || failed);
    // Cancel stops a preparation between two files; it cannot stop the game,
    // which is the player's own process. Presenting it as Stop was a lie.
    cancel_->setVisible(working);
    play_->setEnabled(!running && !busy);
    play_->setText(running_game
                       ? QStringLiteral("Minecraft is running")
                       : (working ? QStringLiteral("Preparing…") : QStringLiteral("Play")));
    play_hint_->setText(
        running_game
            ? QStringLiteral("The launcher can be closed: the game keeps running")
            : (working
                   ? QStringLiteral("Cancel stops between two files, so nothing is half-written")
                   : (signed_in
                          ? QStringLiteral("Starts Minecraft 1.8.9 as ") + player
                          : QStringLiteral("Play installs what is missing, then starts the game"))));
    if (!failed) banner_->setVisible(false);
    else if (!banner_->isVisible()) {
      banner_->setVisible(true);
      banner_title_->setText("The run stopped");
      banner_text_->setText(field(run, "detail"));
    }
    skip_integrity_->setChecked(flag(state_, "skipIntegrity", false));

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
    java_value_->setText(java_found ? QStringLiteral("Java 8 is ready")
                                   : QStringLiteral("Java 8 is not installed"));
    java_sub_->setText(java_found ? QStringLiteral("Minecraft 1.8.9 runs on Java 8")
                                  : QStringLiteral("Downloaded from Adoptium into this "
                                                   "launcher's own folder"));
    java_problem_->setText(field(java, "problem"));
    java_problem_->setVisible(!java_found);
    java_path_->setText(field(java, "path"));
    const bool installing_java = working && stage == "java";
    java_install_->setVisible(!java_found);
    java_install_->setText(installing_java ? QStringLiteral("Installing Java 8…")
                                           : QStringLiteral("Install Java 8"));
    java_install_->setEnabled(!working && !running_game);
    java_choose_->setVisible(!java_found);
    java_choose_->setEnabled(!working && !running_game);
    set_java_->setText(java_found ? QStringLiteral("Java 8 · ") + java_version
                                  : QStringLiteral("Not found"));
    set_java_path_->setText(field(java, "path"));
    set_java_install_->setVisible(!java_found);
    set_java_install_->setText(installing_java ? QStringLiteral("Installing…")
                                               : QStringLiteral("Install Java 8"));
    set_java_install_->setEnabled(!working && !running_game);
    set_java_choose_->setVisible(!java_found);
    set_java_choose_->setEnabled(!working && !running_game);

    const QString game_dir = field(state_, "gameDir");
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
    about_game_->setText(game_dir);

    const bool waiting_sign_in = field(sign_in, "state") == "waiting";
    hero_sign_in_->setText(waiting_sign_in ? QStringLiteral("Cancel sign-in")
                                          : QStringLiteral("Sign in with Microsoft"));
    menu_sign_in_->setText(waiting_sign_in ? QStringLiteral("Cancel sign-in")
                                          : QStringLiteral("Sign in with Microsoft"));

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
    profile_sub_->setText("Minecraft " + field(profile, "minecraft") + " · Forge " +
                          field(profile, "forge"));
    set_pill(profile_state_, prepared ? QStringLiteral("Prepared") : QStringLiteral("Not prepared"),
             prepared ? "pill" : "pillMuted");
    profile_dir_->setText(field(profile, "dir"));
    set_pill(optifine_state_,
             flag(optifine, "installed", false) ? "OptiFine " + field(optifine, "version")
                                               : QStringLiteral("Not installed"),
             flag(optifine, "installed", false) ? "pill" : "pillMuted");
    optifine_detail_->setText(field(optifine, "detail"));
    versions_list_->clear();
    auto add_version = [this](const QString& name, const QString& note, bool installed) {
      auto* item = new QListWidgetItem(name + "   ·   " + note);
      item->setForeground(installed ? QColor(0xe8, 0xee, 0xf7) : QColor(0x8b, 0x99, 0xac));
      versions_list_->addItem(item);
    };
    add_version("Minecraft 1.8.9", "the version this launcher prepares", true);
    add_version("1.8.9-forge " + field(profile, "forge"),
                prepared ? QStringLiteral("prepared on disk") : QStringLiteral("not prepared"),
                prepared);

    // --- servers ----------------------------------------------------------
    servers_list_->clear();
    const JsonValue* list = servers.get("list");
    if (list != nullptr && list->is_array()) {
      for (const JsonValue& entry : list->array) {
        if (!entry.is_object()) continue;
        const bool checked = flag(entry, "checked", false);
        const bool online = flag(entry, "online", false);
        QString line = field(entry, "name").isEmpty() ? field(entry, "address")
                                                     : field(entry, "name");
        line += "   ·   " + field(entry, "address");
        if (!checked) {
          line += "   ·   not checked";
        } else if (online) {
          line += "   ·   " + QString::number(number(entry, "players", 0)) + "/" +
                  QString::number(number(entry, "max", 0)) + "   ·   " +
                  field(entry, "version") + "   ·   " +
                  QString::number(number(entry, "latencyMs", 0)) + " ms";
        } else {
          line += "   ·   " + field(entry, "error");
        }
        auto* item = new QListWidgetItem(line);
        item->setData(Qt::UserRole, field(entry, "id"));
        item->setForeground(checked && online ? QColor(0xe8, 0xee, 0xf7) : QColor(0x8b, 0x99, 0xac));
        servers_list_->addItem(item);
      }
    }
    servers_empty_->setVisible(servers_list_->count() == 0);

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
          const QImage body = skin_body(texture, field(node("skins"), "model") == "slim");
          if (!body.isNull()) {
            skins_stage_->setPixmap(QPixmap::fromImage(body).scaled(200, 400, Qt::KeepAspectRatio,
                                                                    Qt::FastTransformation));
          }
        });
      }
    } else {
      skins_stage_->clear();
    }
    if (!field(account, "skin").isEmpty() && field(account, "skin") != account_skin_url_) {
      account_skin_url_ = field(account, "skin");
      load_texture(account_skin_url_, [this](const QImage& texture) {
        const QImage face = skin_face(texture);
        if (face.isNull()) return;
        const QPixmap pixmap = QPixmap::fromImage(face).scaled(44, 44, Qt::KeepAspectRatio,
                                                               Qt::FastTransformation);
        hero_face_->setPixmap(pixmap);
        hero_face_->setVisible(true);
        top_face_->setPixmap(QPixmap::fromImage(face).scaled(30, 30, Qt::KeepAspectRatio,
                                                             Qt::FastTransformation));
        top_face_->setVisible(true);
      });
    } else if (field(account, "skin").isEmpty() && !account_skin_url_.isEmpty()) {
      // Signing out leaves no skin: the face of the player who was signed in is
      // not the face of the account the window now shows.
      account_skin_url_.clear();
      hero_face_->clear();
      hero_face_->setVisible(false);
      top_face_->clear();
      top_face_->setVisible(false);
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
        account_names << uuid + "\n" + field(entry, "name");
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

    // --- friends -----------------------------------------------------------
    // Every row is the service's own answer, kept in Core's state: the name, the
    // player's own UUID, whether the follow is mutual and whether that player
    // holds a live session. The list is rebuilt only when it changed, so a poll
    // never clears the row a player has selected under the cursor.
    const JsonValue& friends_view = node("friends");
    const QString friends_status = field(friends_view, "state");
    const JsonValue* friend_rows = friends_view.get("list");
    const int friend_count =
        friend_rows != nullptr && friend_rows->is_array() ? static_cast<int>(friend_rows->array.size()) : 0;
    friends_state_->setText(
        friends_status == "ready"
            ? QString::number(friend_count) + (friend_count == 1 ? QStringLiteral(" friend")
                                                                : QStringLiteral(" friends"))
            : (friends_status == "unavailable" || friends_status == "failed"
                   ? field(friends_view, "detail")
                   : QStringLiteral("The list is read when this page is opened")));
    QStringList friends_signature;
    if (friend_rows != nullptr && friend_rows->is_array()) {
      for (const JsonValue& entry : friend_rows->array) {
        if (!entry.is_object()) continue;
        friends_signature << field(entry, "uuid") + "|" + field(entry, "name") + "|" +
                                 (flag(entry, "online", false) ? "1" : "0") +
                                 (flag(entry, "mutual", false) ? "1" : "0");
      }
    }
    if (friends_signature != friends_signature_) {
      friends_signature_ = friends_signature;
      friends_list_->clear();
      if (friend_rows != nullptr && friend_rows->is_array()) {
        for (const JsonValue& entry : friend_rows->array) {
          if (!entry.is_object()) continue;
          const QString uuid = field(entry, "uuid");
          const QString name = field(entry, "name");
          if (uuid.isEmpty() || name.isEmpty()) continue;
          const bool online = flag(entry, "online", false);
          auto* item = new QListWidgetItem(
              name + "   ·   " + (online ? QStringLiteral("online") : QStringLiteral("offline")) +
              (flag(entry, "mutual", false) ? QStringLiteral("   ·   friend")
                                            : QStringLiteral("   ·   you follow")));
          item->setData(Qt::UserRole, name);
          item->setForeground(online ? QColor(0xed, 0xf2, 0xf8) : QColor(0x8b, 0x99, 0xac));
          friends_list_->addItem(item);
          load_avatar(uuid, item);
        }
      }
    }
    friends_empty_->setVisible(friends_list_->count() == 0);
    friends_add_->setEnabled(!friends_nick_->text().trimmed().isEmpty());

    // --- news --------------------------------------------------------------
    // The notes of the two signed release manifests: the version, the date the
    // release document states and its own notes. Nothing is written here that a
    // manifest did not carry, and an empty answer shows an empty list.
    QStringList news_signature;
    for (const char* key : {"launcher", "client"}) {
      const JsonValue* info = node("update").get(key);
      if (info == nullptr || !info->is_object()) continue;
      news_signature << field(*info, "latest") + "|" + field(*info, "releasedAt") + "|" +
                            field(*info, "notes");
    }
    if (news_signature != news_signature_) {
      news_signature_ = news_signature;
      news_list_->clear();
      auto add_release = [this](const char* component, const char* key) {
        const JsonValue* info = node("update").get(key);
        if (info == nullptr || !info->is_object()) return;
        const QString version = field(*info, "latest");
        const QString notes = field(*info, "notes");
        if (version.isEmpty() || notes.isEmpty()) return;
        const QString when = field(*info, "releasedAt");
        auto* item = new QListWidgetItem(qt(component) + " " + version +
                                          (when.isEmpty() ? QString() : "   ·   " + when) +
                                          "   ·   " + notes.section('\n', 0, 0).trimmed());
        item->setData(Qt::UserRole, qt(component) + " " + version);
        item->setData(Qt::UserRole + 1, notes);
        news_list_->addItem(item);
      };
      add_release("Launcher", "launcher");
      add_release("Client", "client");
    }
    news_empty_->setVisible(news_list_->count() == 0);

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
    const int columns = width >= 1340 ? 4 : (width >= 1050 ? 2 : 1);
    if (tile_grid_ != nullptr) tile_grid_->reflow(columns);
    const int pairs = width >= 1010 ? 2 : 1;
    for (FlowGrid* grid : {version_grid_, servers_grid_, skins_grid_}) {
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
  // A Nebula Account signs in with its nickname and its password. The command
  // is Core's, and its refusal is shown under the form: a wrong password is
  // answered by the service there, and the status bar alone hides it.
  void sign_in_named() {
    if (named_button_ == nullptr || named_nick_ == nullptr || named_password_ == nullptr) {
      return;
    }
    const std::string nick = named_nick_->text().trimmed().toStdString();
    const std::string password = named_password_->text().toStdString();
    if (nick.empty() || password.empty()) {
      named_error_->setText(QStringLiteral("The nickname and the password are needed"));
      return;
    }
    named_error_->setText(QString());
    named_button_->setText(QStringLiteral("Signing in…"));
    named_button_->setEnabled(false);
    named_nick_->setEnabled(false);
    named_password_->setEnabled(false);
    // The command starts the request on Core's worker and answers at once, so
    // the window keeps drawing while the service answers: the state Core
    // publishes says when the attempt ended and what it refused.
    act("account.login", "{\"nick\":" + nebula::json_quote(nick) +
                             ",\"password\":" + nebula::json_quote(password) + "}");
    named_password_->clear();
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
        named_button_->setText(QStringLiteral("Sign in with a Nebula Account"));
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
      else if (command == "optifine.remove" || command == "optifine.install") message = "Done";
    }
    if (!message.empty()) statusBar()->showMessage(qt(message), 6000);
    return true;
  }

 public:
  // The start-of-session check: the launcher used to run for months without
  // news about its replacement, because the check waited for the player to find
  // Check Releases on the news page. Both components are checked on every
  // start, independently, and only a newer launcher is applied here. The client
  // is installed through the same command the Install client button sends, so a
  // newer client reaches a player who never opens the news page either.
  //
  // A window reads Core's state once per poll, so a check's answer is read from
  // that state rather than from a second call: two calls would be two answers
  // to one question, and the window would show one and install from the other.
  void auto_update() {
    auto apply_launcher = [this]() -> bool {
      const JsonValue* launcher = node("update").get("launcher");
      if (launcher == nullptr || !launcher->is_object() ||
          !flag(*launcher, "available", false)) {
        return false;
      }
      const JsonValue* package = launcher->get("package");
      if (package == nullptr || !package->is_object()) return false;
      const std::string url = package->string_or("url");
      const std::string digest = package->string_or("sha256");
      const std::string version = launcher->string_or("latest");
      if (url.empty() || digest.empty() || version.empty()) return false;
      return act("update.apply", "{\"url\":" + nebula::json_quote(url) +
                                    ",\"sha256\":" + nebula::json_quote(digest) +
                                    ",\"version\":" + nebula::json_quote(version) + "}");
    };
    // The launcher first: its replacement starts the process that would install
    // the client, and applying both at once replaces the one reading the second
    // answer. The client is then installed on the next start, after Core's own
    // release check has named a newer package.
    if (!act("update.check", "{\"component\":\"launcher\"}")) return;
    if (apply_launcher()) return;
    if (!act("update.check", "{\"component\":\"client\"}")) return;
    const JsonValue* client = node("update").get("client");
    if (client != nullptr && client->is_object() && flag(*client, "available", false)) {
      install_client();
    }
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
    if (client == nullptr || package == nullptr || !package->is_object() ||
        package->string_or("url").empty()) {
      const JsonValue* info = client != nullptr ? client->get("message") : nullptr;
      statusBar()->showMessage(
          info != nullptr && info->is_string()
              ? qt(info->text)
              : qt("no client release is configured: a signed release manifest and key are "
                   "needed before a package is trusted"),
          8000);
      return false;
    }
    // The signed format decides how the release is installed: `jar` is the mod
    // itself, which is installed into the launcher's own folder, and `zip` is
    // the older package. A window that left it out installed a jar through the
    // package path, and the launcher refused its own release.
    std::string request = "{\"url\":" + nebula::json_quote(package->string_or("url")) +
                          ",\"sha256\":" + nebula::json_quote(package->string_or("sha256")) +
                          ",\"size\":" + std::to_string(package->integer_or("size", 0)) +
                          ",\"version\":" + nebula::json_quote(client->string_or("version"));
    const std::string format = nebula::lower(nebula::trim(package->string_or("format")));
    if (!format.empty()) request += ",\"format\":" + nebula::json_quote(format);
    request += "}";
    return act("client.install", request);
  }

  // A Java runtime the player picked themselves. It is checked by starting it:
  // Minecraft 1.8.9 needs Java 8, and a Java 17 path saved without a check is
  // a launch that fails later with a message about the game.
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
          qt(message.empty() ? std::string("that file is not a Java 8 runtime") : message), 8000);
      return;
    }
    act("settings.set", "{\"javaPath\":" + nebula::json_quote(file.toStdString()) + "}");
  }

  void poll() {
    std::string answer;
    if (run("state", "{}", answer) != NEBULA_OK) return;
    const auto document = nebula::parse_json(answer, nullptr);
    if (document && document->is_object()) apply_state(*document);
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
    fade_in(pages_->currentWidget(), flag(state_, "animations", true));
    // The friends list is the service's answer, so it is asked for when the
    // page is opened rather than on every poll: one request, and not one on
    // each tick of the window's clock.
    if (index == 1) act("friends.refresh", "{}");
  }

  // The rail is one strip of glyphs and always the same width: the window's own
  // narrowest size still leaves the pages room, so the rail never has to turn
  // itself into a column of names.
  void apply_rail() {
    if (sidebar_ != nullptr) sidebar_->setFixedWidth(76);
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

  QWidget* build_sidebar() {
    auto* sidebar = new QWidget();
    sidebar_ = sidebar;
    sidebar->setObjectName("sidebar");
    sidebar->setFixedWidth(76);
    auto* layout = new QVBoxLayout(sidebar);
    layout->setContentsMargins(0, 16, 0, 14);
    layout->setSpacing(10);
    layout->setAlignment(Qt::AlignHCenter);

    // The mark is the executable's own icon resource, the picture Explorer and
    // the taskbar show: a second file beside the window would be a second mark
    // an update could forget.
    auto* mark = new QLabel();
    mark->setFixedSize(44, 44);
    mark->setAlignment(Qt::AlignCenter);
    brand_mark_ = mark;
    const QIcon icon = brand_icon();
    if (!icon.isNull()) {
      mark->setObjectName("markImage");
      mark->setPixmap(icon.pixmap(36, 36));
    } else {
      mark->setObjectName("mark");
      mark->setText("N");
    }
    layout->addWidget(mark, 0, Qt::AlignHCenter);
    auto* rule = hairline();
    rule->setFixedWidth(36);
    layout->addWidget(rule, 0, Qt::AlignHCenter);

    // Four glyphs, and nothing else: Play, Friends, News and Settings.
    const struct {
      NavButton::Glyph glyph;
      const char* name;
    } pages[] = {{NavButton::Glyph::Play, "Play"},
                 {NavButton::Glyph::Friends, "Friends"},
                 {NavButton::Glyph::News, "News"},
                 {NavButton::Glyph::Settings, "Settings"}};
    for (int index = 0; index < 4; ++index) {
      auto* item = new NavButton(pages[index].glyph, qt(pages[index].name));
      QObject::connect(item, &QPushButton::clicked, this, [this, index] { set_page(index); });
      nav_.push_back(item);
      layout->addWidget(item, 0, Qt::AlignHCenter);
    }
    layout->addStretch(1);

    // Who is signed in, as a line rather than a menu: the account itself is
    // set up in Settings, so the rail keeps its four glyphs and nothing more.
    auto* account = new QWidget();
    account->setObjectName("account");
    account_box_ = account;
    auto* account_layout = new QVBoxLayout(account);
    account_layout->setContentsMargins(4, 8, 4, 8);
    account_layout->setSpacing(4);
    account_layout->setAlignment(Qt::AlignHCenter);
    top_face_ = new QLabel();
    top_face_->setFixedSize(30, 30);
    top_face_->setVisible(false);
    top_account_ = new QLabel("N");
    top_account_->setObjectName("sideName");
    top_account_->setAlignment(Qt::AlignCenter);
    top_account_->setToolTip("The account the game starts as");
    hero_status_copy_ = text_label("1.8.9", "sideHint");
    hero_status_copy_->setAlignment(Qt::AlignCenter);
    account_layout->addWidget(top_face_, 0, Qt::AlignHCenter);
    account_layout->addWidget(top_account_, 0, Qt::AlignHCenter);
    account_layout->addWidget(hero_status_copy_);
    layout->addWidget(account);
    return sidebar;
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

  QWidget* build_home() {
    auto* content = new QWidget();
    auto* layout = new QVBoxLayout(content);
    layout->setSpacing(14);
    layout->addWidget(page_header("PLAY", "Launch Minecraft",
                                 "Nebula Client · Minecraft 1.8.9 · Forge 11.15.1.2318"));

    // --- the hero ---------------------------------------------------------
    // The centre of the window is the design's home: the mark, the product's own
    // name, the version it installs, and one Play button. Nothing competes with
    // that button, and the account the game starts as is a line under it.
    auto* hero = new QWidget();
    hero->setObjectName("hero");
    hero->setMinimumHeight(330);
    auto* hero_layout = new QVBoxLayout(hero);
    hero_layout->setContentsMargins(28, 26, 28, 26);
    hero_layout->setSpacing(10);
    hero_layout->setAlignment(Qt::AlignCenter);

    auto* mark = new QLabel();
    mark->setFixedSize(124, 124);
    mark->setAlignment(Qt::AlignCenter);
    const QIcon icon = brand_icon();
    if (!icon.isNull()) {
      mark->setObjectName("markImage");
      mark->setPixmap(icon.pixmap(116, 116));
    } else {
      mark->setObjectName("mark");
      mark->setText("N");
    }
    hero_layout->addWidget(mark, 0, Qt::AlignHCenter);

    auto* title = text_label("Nebula Client", "heroTitle");
    title->setAlignment(Qt::AlignCenter);
    hero_layout->addWidget(title);

    hero_subtitle_ = text_label("Minecraft 1.8.9 · Forge 11.15.1.2318", "heroSub");
    hero_subtitle_->setAlignment(Qt::AlignCenter);
    hero_layout->addWidget(hero_subtitle_);

    auto* state_row = new QHBoxLayout();
    state_row->setSpacing(8);
    state_row->setAlignment(Qt::AlignCenter);
    hero_dot_ = new QLabel();
    hero_dot_->setFixedSize(9, 9);
    hero_dot_->setObjectName("dotWarn");
    hero_status_ = text_label("The client is not installed", "hint", true);
    state_row->addWidget(hero_dot_);
    state_row->addWidget(hero_status_);
    hero_layout->addLayout(state_row);

    play_ = button("Play", false);
    play_->setObjectName("play");
    play_->setMinimumSize(268, 64);
    play_->setMaximumWidth(320);
    play_->setCursor(Qt::PointingHandCursor);
    QObject::connect(play_, &QPushButton::clicked, this, [this] { act("run.start", "{}"); });
    play_hint_ = text_label("Play installs what is missing, then starts the game", "hint", true);
    play_hint_->setAlignment(Qt::AlignCenter);
    play_hint_->setMaximumWidth(380);
    hero_layout->addWidget(play_, 0, Qt::AlignHCenter);
    hero_layout->addWidget(play_hint_);
    layout->addWidget(hero);

    // --- the account -------------------------------------------------------
    // Who the game starts as, with both ways in: Microsoft's, which owns the
    // game, and a Nebula Account's, whose cosmetics the client draws.
    auto* account = card();
    auto* account_layout = new QVBoxLayout(account);
    account_layout->setContentsMargins(20, 16, 20, 16);
    account_layout->setSpacing(8);
    auto* account_head = new QHBoxLayout();
    account_head->setSpacing(12);
    hero_face_ = new QLabel();
    hero_face_->setFixedSize(46, 46);
    hero_face_->setVisible(false);
    auto* account_texts = new QVBoxLayout();
    account_texts->setSpacing(1);
    hero_account_ = text_label("Not signed in", "heroAccount");
    hero_account_detail_ = text_label("No account is signed in", "hint");
    account_texts->addWidget(hero_account_);
    account_texts->addWidget(hero_account_detail_);
    account_head->addWidget(hero_face_);
    account_head->addLayout(account_texts, 1);
    hero_sign_in_ = button("Sign in with Microsoft", true);
    hero_sign_out_ = button("Sign out");
    hero_sign_out_->setVisible(false);
    QObject::connect(hero_sign_in_, &QPushButton::clicked, this, [this] {
      act(field(node("signIn"), "state") == "waiting" ? "account.cancel" : "account.signin", "{}");
    });
    QObject::connect(hero_sign_out_, &QPushButton::clicked, this,
                     [this] { act("account.signout", "{}"); });
    account_head->addWidget(hero_sign_in_);
    account_head->addWidget(hero_sign_out_);
    account_layout->addLayout(account_head);

    // The Nebula Account form: a nickname, a password and one button. It is the
    // second way to sign in, not a second interface: the one command of Core,
    // with the two values that account proves.
    auto* named_row = new QHBoxLayout();
    named_row->setSpacing(6);
    named_nick_ = new QLineEdit(this);
    named_nick_->setPlaceholderText(QStringLiteral("Nebula Account nickname"));
    named_nick_->setMaxLength(16);
    named_password_ = new QLineEdit(this);
    named_password_->setEchoMode(QLineEdit::Password);
    named_password_->setPlaceholderText(QStringLiteral("password"));
    named_button_ = button("Sign in with a Nebula Account");
    named_error_ = text_label("", "error", true);
    QObject::connect(named_button_, &QPushButton::clicked, this, [this] { sign_in_named(); });
    QObject::connect(named_password_, &QLineEdit::returnPressed, this,
                     [this] { sign_in_named(); });
    named_row->addWidget(named_nick_, 1);
    named_row->addWidget(named_password_, 1);
    named_row->addWidget(named_button_);
    account_layout->addLayout(named_row);
    account_layout->addWidget(named_error_);
    layout->addWidget(account);

    // --- the launch bar ---------------------------------------------------
    auto* bar = card();
    auto* bar_layout = new QHBoxLayout(bar);
    bar_layout->setContentsMargins(22, 16, 22, 16);
    bar_layout->setSpacing(26);
    auto* version_field = new QVBoxLayout();
    version_field->setSpacing(3);
    version_field->addWidget(text_label("VERSION", "eyebrow"));
    version_field->addWidget(text_label("Minecraft 1.8.9", "value"));
    bar_layout->addLayout(version_field);
    auto* divider_one = hairline();
    divider_one->setFixedHeight(34);
    divider_one->setFixedWidth(1);
    bar_layout->addWidget(divider_one);
    auto* mode_field = new QVBoxLayout();
    mode_field->setSpacing(5);
    mode_field->addWidget(text_label("INSTALLATION", "eyebrow"));
    auto* mode_row = new QHBoxLayout();
    mode_row->setSpacing(6);
    mode_forge_ = button("Forge");
    mode_forge_->setProperty("modeValue", "forge");
    mode_optifine_ = button("Forge + OptiFine");
    mode_optifine_->setProperty("modeValue", "forge-optifine");
    QObject::connect(mode_forge_, &QPushButton::clicked, this,
                     [this] { act("settings.set", "{\"mode\":\"forge\"}"); });
    QObject::connect(mode_optifine_, &QPushButton::clicked, this,
                     [this] { act("settings.set", "{\"mode\":\"forge-optifine\"}"); });
    mode_row->addWidget(mode_forge_);
    mode_row->addWidget(mode_optifine_);
    mode_row->addStretch(1);
    mode_field->addLayout(mode_row);
    bar_layout->addLayout(mode_field, 1);
    auto* what = new QVBoxLayout();
    what->setSpacing(3);
    what->addWidget(text_label("WHAT WILL BE INSTALLED", "eyebrow"));
    home_mode_label_ = text_label("Forge 11.15.1.2318", "value");
    what->addWidget(home_mode_label_);
    bar_layout->addLayout(what);
    layout->addWidget(bar);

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
    bar_->setTextVisible(false);
    bar_->setFixedHeight(8);
    progress_layout->addWidget(bar_);
    auto* progress_foot = new QHBoxLayout();
    progress_detail_ = text_label("", "hint", true);
    cancel_ = button("Cancel");
    cancel_->setVisible(false);
    QObject::connect(cancel_, &QPushButton::clicked, this, [this] { act("run.cancel", "{}"); });
    progress_foot->addWidget(progress_detail_, 1);
    progress_foot->addWidget(cancel_);
    progress_layout->addLayout(progress_foot);
    progress_card_->setVisible(false);
    layout->addWidget(progress_card_);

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
    banner_texts->addWidget(banner_title_);
    banner_texts->addWidget(banner_text_);
    auto* start_anyway = button("Start anyway");
    QObject::connect(start_anyway, &QPushButton::clicked, this, [this] {
      act("settings.set", "{\"skipIntegrity\":true}");
      banner_->setVisible(false);
      act("run.start", "{}");
    });
    auto* dismiss = button("Dismiss");
    QObject::connect(dismiss, &QPushButton::clicked, this, [this] { banner_->setVisible(false); });
    banner_layout->addLayout(banner_texts, 1);
    banner_layout->addWidget(start_anyway);
    banner_layout->addWidget(dismiss);
    banner_->setVisible(false);
    layout->addWidget(banner_);

    // --- the four tiles ---------------------------------------------------
    tile_grid_ = new FlowGrid();
    layout->addLayout(tile_grid_);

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
    integrity_value_ = text_label("Not checked", "big");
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
    java_head->addWidget(text_label("JAVA 8", "eyebrow"));
    java_head->addStretch(1);
    java_state_ = text_label("Missing", "hint");
    java_state_->setObjectName("pillOff");
    java_head->addWidget(java_state_);
    java_layout->addLayout(java_head);
    java_value_ = text_label("Java 8 is not installed", "big");
    java_layout->addWidget(java_value_);
    java_sub_ = text_label("", "hint", true);
    java_layout->addWidget(java_sub_);
    java_problem_ = text_label("", "warn", true);
    java_problem_->setVisible(false);
    java_layout->addWidget(java_problem_);
    java_path_ = text_label("", "path");
    java_layout->addWidget(java_path_);
    java_layout->addStretch(1);
    auto* java_actions = new QHBoxLayout();
    java_actions->setSpacing(6);
    java_install_ = button("Install Java 8", true);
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
    // The game folder lives on the Settings page, in its Launcher tab: a button
    // that switched to a fifth page did nothing at all, because the rail has
    // four pages and set_page refuses an index past the last one.
    QObject::connect(change, &QPushButton::clicked, this, [this] {
      set_page(3);
      set_settings_tab(0);
    });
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
    const char* names[] = {"WHEN", "MODE", "CLIENT", "EXIT CODE", "DURATION"};
    QLabel** values[] = {&last_at_, &last_mode_, &last_client_, &last_exit_, &last_uptime_};
    for (int index = 0; index < 5; ++index) {
      last_grid->addWidget(text_label(qt(names[index]), "eyebrow"), 0, index);
      *values[index] = text_label("-", "value");
      last_grid->addWidget(*values[index], 1, index);
    }
    last_layout->addLayout(last_grid);
    last_card_->setVisible(false);
    layout->addWidget(last_card_);
    layout->addStretch(1);
    return page_of(content);
  }

  // Friends: the service's own list, with the player's own avatar from that
  // service's route, the name, and whether that player holds a live session.
  // Adding asks the service for the Nebula Account that plays under a nickname,
  // and removing deletes the caller's own row. No player is listed here that
  // the service did not answer, and no status is invented.
  QWidget* build_friends() {
    auto* content = new QWidget();
    auto* layout = new QVBoxLayout(content);
    layout->setSpacing(14);
    layout->addWidget(page_header("NEBULA", "Friends",
                                  "The players of your Nebula Account, as the service answers them"));

    auto* add = card();
    auto* add_layout = new QVBoxLayout(add);
    add_layout->setContentsMargins(20, 16, 20, 16);
    add_layout->setSpacing(8);
    auto* add_head = new QHBoxLayout();
    add_head->setSpacing(12);
    add_head->addWidget(text_label("ADD A PLAYER", "eyebrow"), 1);
    friends_state_ = text_label("The list is read when this page is opened", "hint", true);
    add_head->addWidget(friends_state_);
    add_layout->addLayout(add_head);
    auto* fields = new QHBoxLayout();
    fields->setSpacing(8);
    friends_nick_ = new QLineEdit();
    friends_nick_->setPlaceholderText("The Nebula Account's nickname");
    friends_nick_->setMaxLength(16);
    friends_add_ = button("Add", true);
    friends_add_->setEnabled(false);
    QObject::connect(friends_nick_, &QLineEdit::textChanged, this, [this](const QString& text) {
      friends_add_->setEnabled(!text.trimmed().isEmpty());
    });
    QObject::connect(friends_add_, &QPushButton::clicked, this, [this] {
      const QString nick = friends_nick_->text().trimmed();
      if (nick.isEmpty()) return;
      if (act("friends.add", "{\"nick\":" + nebula::json_quote(nick.toStdString()) + "}")) {
        friends_nick_->clear();
      }
    });
    QObject::connect(friends_nick_, &QLineEdit::returnPressed, this,
                     [this] { friends_add_->click(); });
    fields->addWidget(friends_nick_, 1);
    fields->addWidget(friends_add_);
    add_layout->addLayout(fields);
    layout->addWidget(add);

    auto* list = card();
    auto* list_layout = new QVBoxLayout(list);
    list_layout->setContentsMargins(20, 16, 20, 16);
    list_layout->setSpacing(8);
    auto* list_head = new QHBoxLayout();
    list_head->setSpacing(8);
    list_head->addWidget(text_label("Your friends", "big"), 1);
    auto* refresh = button("Refresh");
    QObject::connect(refresh, &QPushButton::clicked, this, [this] { act("friends.refresh", "{}"); });
    auto* remove = button("Remove");
    remove->setProperty("danger", true);
    QObject::connect(remove, &QPushButton::clicked, this, [this] {
      QListWidgetItem* item = friends_list_->currentItem();
      if (item == nullptr) {
        statusBar()->showMessage("choose a player first", 6000);
        return;
      }
      const QString name = item->data(Qt::UserRole).toString();
      if (name.isEmpty()) return;
      act("friends.remove", "{\"nick\":" + nebula::json_quote(name.toStdString()) + "}");
    });
    list_head->addWidget(refresh);
    list_head->addWidget(remove);
    list_layout->addLayout(list_head);
    friends_list_ = new QListWidget();
    friends_list_->setMinimumHeight(280);
    friends_list_->setIconSize(QSize(36, 36));
    list_layout->addWidget(friends_list_);
    friends_empty_ = text_label("No friends yet: add a Nebula Account by its nickname", "hint", true);
    list_layout->addWidget(friends_empty_);
    list_layout->addStretch(1);
    layout->addWidget(list);
    layout->addStretch(1);
    return page_of(content);
  }

  // A friend's face is the route the service already answers for a user's skin,
  // and a picture that does not arrive leaves the row's own text: the window
  // never draws a face it did not receive.
  void load_avatar(const QString& uuid, QListWidgetItem* item) {
    if (uuid.isEmpty() || item == nullptr) return;
    const auto cached = friend_icons_.constFind(uuid);
    if (cached != friend_icons_.constEnd()) {
      item->setIcon(*cached);
      return;
    }
    const QString base = field(state_, "skinsApi");
    if (base.isEmpty()) return;
    load_texture(base + "/v1/users/" + uuid + "/skin.png", [this, uuid, item](const QImage& texture) {
      const QImage face = skin_face(texture);
      if (face.isNull()) return;
      const QIcon icon(QPixmap::fromImage(face));
      friend_icons_.insert(uuid, icon);
      if (friends_list_->row(item) >= 0) item->setIcon(icon);
    });
  }

  // News: the notes of the two signed release manifests, with the version, the
  // date the release document states and the notes themselves in full view.
  // Nothing is written here that a manifest did not carry.
  QWidget* build_news() {
    auto* content = new QWidget();
    auto* layout = new QVBoxLayout(content);
    layout->setSpacing(14);
    layout->addWidget(page_header("RELEASES", "What's new",
                                  "The notes of the signed releases, as their manifests state them"));

    auto* list = card();
    auto* list_layout = new QVBoxLayout(list);
    list_layout->setContentsMargins(20, 16, 20, 16);
    list_layout->setSpacing(8);
    auto* list_head = new QHBoxLayout();
    list_head->setSpacing(8);
    list_head->addWidget(text_label("Releases", "big"), 1);
    auto* refresh = button("Check the releases");
    QObject::connect(refresh, &QPushButton::clicked, this, [this] {
      // Each component's manifest is its own signed document, so each is asked
      // for by its own name; the state the window polls carries both.
      act("update.check", "{\"component\":\"launcher\"}");
      act("update.check", "{\"component\":\"client\"}");
    });
    list_head->addWidget(refresh);
    list_layout->addLayout(list_head);
    news_list_ = new QListWidget();
    news_list_->setMinimumHeight(300);
    QObject::connect(news_list_, &QListWidget::itemClicked, this, [this](QListWidgetItem* item) {
      if (item == nullptr) return;
      const QString notes = item->data(Qt::UserRole + 1).toString();
      QMessageBox box(this);
      box.setWindowTitle("Nebula " + item->data(Qt::UserRole).toString());
      box.setText(notes.isEmpty() ? QStringLiteral("This release carries no notes") : notes);
      box.exec();
    });
    list_layout->addWidget(news_list_);
    news_empty_ = text_label("No release is read yet: check them to see what changed",
                              "hint", true);
    list_layout->addWidget(news_empty_);
    list_layout->addStretch(1);
    layout->addWidget(list);
    layout->addStretch(1);
    return page_of(content);
  }

  QWidget* build_versions() {
    auto* content = new QWidget();
    auto* layout = new QVBoxLayout(content);
    layout->setSpacing(14);
    layout->addWidget(page_header("BUILD", "Versions",
                                 "The profile this launcher prepares, and what is on disk"));

    version_grid_ = new FlowGrid();
    layout->addLayout(version_grid_);

    auto* profile = card();
    auto* profile_layout = new QVBoxLayout(profile);
    profile_layout->setContentsMargins(20, 18, 20, 16);
    profile_layout->setSpacing(8);
    auto* profile_head = new QHBoxLayout();
    profile_head->setSpacing(10);
    auto* profile_texts = new QVBoxLayout();
    profile_texts->setSpacing(2);
    profile_name_ = text_label("1.8.9-forge", "big");
    profile_sub_ = text_label("Minecraft 1.8.9 · Forge 11.15.1.2318", "hint");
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
    auto* profile_mode = new QHBoxLayout();
    profile_mode->setSpacing(6);
    profile_forge_ = button("Forge");
    profile_forge_->setProperty("modeValue", "forge");
    profile_optifine_ = button("Forge + OptiFine");
    profile_optifine_->setProperty("modeValue", "forge-optifine");
    QObject::connect(profile_forge_, &QPushButton::clicked, this,
                     [this] { act("settings.set", "{\"mode\":\"forge\"}"); });
    QObject::connect(profile_optifine_, &QPushButton::clicked, this,
                     [this] { act("settings.set", "{\"mode\":\"forge-optifine\"}"); });
    profile_mode->addWidget(profile_forge_);
    profile_mode->addWidget(profile_optifine_);
    profile_mode->addStretch(1);
    profile_layout->addLayout(profile_mode);
    auto* profile_actions = new QHBoxLayout();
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
                                "Delete versions/1.8.9-forge? Worlds, mods, screenshots and the "
                                "client's settings are not touched.") != QMessageBox::Yes) {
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

    auto* optifine = card();
    auto* optifine_layout = new QVBoxLayout(optifine);
    optifine_layout->setContentsMargins(20, 18, 20, 16);
    optifine_layout->setSpacing(8);
    auto* optifine_head = new QHBoxLayout();
    optifine_head->setSpacing(10);
    auto* optifine_texts = new QVBoxLayout();
    optifine_texts->setSpacing(2);
    optifine_texts->addWidget(text_label("OptiFine", "big"));
    optifine_detail_ = text_label("", "hint", true);
    optifine_texts->addWidget(optifine_detail_);
    optifine_state_ = text_label("Not installed", "hint");
    optifine_state_->setObjectName("pillMuted");
    optifine_head->addLayout(optifine_texts, 1);
    optifine_head->addWidget(optifine_state_, 0, Qt::AlignTop);
    optifine_layout->addLayout(optifine_head);
    optifine_layout->addWidget(hairline());
    optifine_layout->addWidget(
        text_label("OptiFine is never downloaded for the player: save the file from its own page and "
                   "choose it here",
                   "hint", true));
    auto* optifine_actions = new QHBoxLayout();
    optifine_actions->setSpacing(6);
    auto* page = button("Official page");
    QObject::connect(page, &QPushButton::clicked, this,
                     [this] { act("shell.open", "{\"which\":\"page\"}"); });
    auto* choose = button("Choose the file", true);
    QObject::connect(choose, &QPushButton::clicked, this, [this] {
      const QString file = QFileDialog::getOpenFileName(this, "Choose the OptiFine file", QString(),
                                                       "OptiFine jar (*.jar)");
      if (file.isEmpty()) return;
      act("optifine.install", "{\"source\":" + nebula::json_quote(file.toStdString()) + "}");
    });
    auto* remove_optifine = button("Remove OptiFine");
    QObject::connect(remove_optifine, &QPushButton::clicked, this,
                     [this] { act("optifine.remove", "{}"); });
    optifine_actions->addWidget(page);
    optifine_actions->addWidget(choose);
    optifine_actions->addWidget(remove_optifine);
    optifine_actions->addStretch(1);
    optifine_layout->addLayout(optifine_actions);
    version_grid_->add(optifine);

    auto* versions = card();
    auto* versions_layout = new QVBoxLayout(versions);
    versions_layout->setContentsMargins(20, 18, 20, 16);
    versions_layout->setSpacing(8);
    versions_layout->addWidget(text_label("ON DISK", "eyebrow"));
    versions_list_ = new QListWidget();
    versions_list_->setMinimumHeight(120);
    versions_layout->addWidget(versions_list_);
    layout->addWidget(versions);
    layout->addStretch(1);
    return page_of(content);
  }

  QWidget* build_servers() {
    auto* content = new QWidget();
    auto* layout = new QVBoxLayout(content);
    layout->setSpacing(14);
    layout->addWidget(page_header("FAVOURITES", "Servers",
                                 "Your list, and each server's own status"));

    servers_grid_ = new FlowGrid();
    layout->addLayout(servers_grid_);

    auto* add = card();
    auto* add_layout = new QVBoxLayout(add);
    add_layout->setContentsMargins(20, 18, 20, 16);
    add_layout->setSpacing(8);
    add_layout->addWidget(text_label("Add a server", "big"));
    add_layout->addWidget(
        text_label("An address such as play.example.com or play.example.com:25565", "hint", true));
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
    servers_grid_->add(add);

    auto* list_card = card();
    auto* list_layout = new QVBoxLayout(list_card);
    list_layout->setContentsMargins(20, 18, 20, 16);
    list_layout->setSpacing(8);
    auto* list_head = new QHBoxLayout();
    list_head->setSpacing(8);
    list_head->addWidget(text_label("Favourites", "big"));
    list_head->addStretch(1);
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
    list_head->addWidget(refresh);
    list_head->addWidget(remove);
    list_layout->addLayout(list_head);
    servers_list_ = new QListWidget();
    servers_list_->setMinimumHeight(220);
    list_layout->addWidget(servers_list_);
    servers_empty_ = text_label("No favourites yet", "hint");
    list_layout->addWidget(servers_empty_);
    list_layout->addStretch(1);
    servers_grid_->add(list_card);
    layout->addStretch(1);
    return page_of(content);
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
    connection_layout->addStretch(1);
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
    skins_grid_->add(connection);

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
    skins_stage_->setFixedSize(200, 400);
    skins_stage_->setAlignment(Qt::AlignCenter);
    skins_stage_->setObjectName("card");
    preview_layout->addWidget(skins_stage_, 0, Qt::AlignHCenter);
    preview_layout->addStretch(1);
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
      const QImage body = skin_body(image, false);
      if (!body.isNull()) {
        skins_stage_->setPixmap(QPixmap::fromImage(body).scaled(200, 400, Qt::KeepAspectRatio,
                                                                Qt::FastTransformation));
      }
      skins_file_hint_->setText(QFileInfo(file).fileName());
      skins_upload_->setEnabled(true);
    });
    skins_model_ = new QComboBox();
    skins_model_->addItem("Classic", "classic");
    skins_model_->addItem("Slim", "slim");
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
    layout->addWidget(texture);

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
        const QImage body = skin_body(texture, false);
        if (!body.isNull()) {
          skins_stage_->setPixmap(QPixmap::fromImage(body).scaled(200, 400, Qt::KeepAspectRatio,
                                                                  Qt::FastTransformation));
        }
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

  // Settings keeps every page this launcher already had. The outer rail is the
  // four glyphs and nothing else, so the pages that used to have their own
  // button live here, one tab each: the launcher, the client and its versions,
  // the skins, the servers, and the account.
  QWidget* build_settings() {
    auto* page = new QWidget();
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(26, 22, 26, 22);
    layout->setSpacing(14);
    layout->addWidget(page_header("LAUNCHER", "Settings",
                                  "Every change is applied at once and survives a restart"));

    auto* body = new QHBoxLayout();
    body->setSpacing(14);
    auto* rail = new QWidget();
    rail->setFixedWidth(204);
    auto* rail_layout = new QVBoxLayout(rail);
    rail_layout->setContentsMargins(0, 0, 0, 0);
    rail_layout->setSpacing(4);
    settings_stack_ = new QStackedWidget();
    settings_stack_->addWidget(build_settings_general());
    settings_stack_->addWidget(build_versions());
    settings_stack_->addWidget(build_skins());
    settings_stack_->addWidget(build_servers());
    settings_stack_->addWidget(build_account_settings());
    const char* tabs[] = {"Launcher", "Client and versions", "Skins", "Servers", "Account"};
    for (int index = 0; index < 5; ++index) {
      auto* tab = new QPushButton(qt(tabs[index]));
      tab->setCheckable(true);
      tab->setCursor(Qt::PointingHandCursor);
      tab->setProperty("tab", true);
      QObject::connect(tab, &QPushButton::clicked, this,
                       [this, index] { set_settings_tab(index); });
      settings_tabs_.push_back(tab);
      rail_layout->addWidget(tab);
    }
    rail_layout->addStretch(1);
    body->addWidget(rail, 0);
    body->addWidget(settings_stack_, 1);
    layout->addLayout(body, 1);
    set_settings_tab(0);
    return page;
  }

  void set_settings_tab(int index) {
    if (settings_stack_ == nullptr || index < 0 ||
        index >= static_cast<int>(settings_tabs_.size())) {
      return;
    }
    for (int i = 0; i < static_cast<int>(settings_tabs_.size()); ++i) {
      settings_tabs_[i]->setChecked(i == index);
    }
    settings_stack_->setCurrentIndex(index);
    fade_in(settings_stack_->currentWidget(), flag(state_, "animations", true));
  }

  QWidget* build_account_settings() {
    auto* content = new QWidget();
    auto* layout = new QVBoxLayout(content);
    layout->setSpacing(14);
    layout->addWidget(page_header("ACCOUNT", "Account",
                                  "The Microsoft account that owns the game, and the Nebula Account "
                                  "whose cosmetics the client draws"));

    auto* account = card();
    auto* account_layout = new QVBoxLayout(account);
    account_layout->setContentsMargins(20, 16, 20, 16);
    account_layout->setSpacing(8);
    account_layout->addWidget(text_label("SIGNED IN AS", "eyebrow"));
    account_head_name_ = text_label("Not signed in", "big");
    account_layout->addWidget(account_head_name_);
    account_license_ = text_label("", "hint", true);
    account_layout->addWidget(account_license_);
    auto* actions = new QHBoxLayout();
    actions->setSpacing(6);
    menu_sign_in_ = button("Sign in with Microsoft", true);
    QObject::connect(menu_sign_in_, &QPushButton::clicked, this, [this] {
      act(field(node("signIn"), "state") == "waiting" ? "account.cancel" : "account.signin", "{}");
    });
    menu_refresh_ = button("Renew the session");
    menu_refresh_->setVisible(false);
    QObject::connect(menu_refresh_, &QPushButton::clicked, this,
                     [this] { act("account.refresh", "{}"); });
    menu_sign_out_ = button("Sign out");
    menu_sign_out_->setVisible(false);
    QObject::connect(menu_sign_out_, &QPushButton::clicked, this,
                     [this] { act("account.signout", "{}"); });
    actions->addWidget(menu_sign_in_);
    actions->addWidget(menu_refresh_);
    actions->addWidget(menu_sign_out_);
    actions->addStretch(1);
    account_layout->addLayout(actions);
    auto* switching = new QHBoxLayout();
    switching->setSpacing(6);
    switching->addWidget(text_label("Switch the account", "hint"), 0);
    account_switch_ = new QComboBox();
    account_switch_->setVisible(false);
    QObject::connect(account_switch_, &QComboBox::activated, this, [this](int index) {
      const QString uuid = account_switch_->itemData(index).toString();
      if (uuid.isEmpty()) return;
      act("account.switch", "{\"uuid\":" + nebula::json_quote(uuid.toStdString()) + "}");
    });
    switching->addWidget(account_switch_, 1);
    account_layout->addLayout(switching);
    layout->addWidget(account);
    layout->addStretch(1);
    return page_of(content);
  }

  QWidget* build_settings_general() {
    auto* content = new QWidget();
    auto* layout = new QVBoxLayout(content);
    layout->setSpacing(14);
    layout->addWidget(page_header("LAUNCHER", "Settings",
                                 "Every change is applied at once and survives a restart"));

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
    set_java_install_ = button("Install Java 8", true);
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
        card_row("Java 8", "Minecraft 1.8.9 runs on Java 8 and on nothing newer", java_control));
    auto* check_client = button("Check the client files");
    QObject::connect(check_client, &QPushButton::clicked, this, [this] { act("refresh", "{}"); });
    game_layout->addWidget(
        card_row("Minecraft", "The version and the Forge this launcher prepares", check_client));
    layout->addWidget(game);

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
      // The index the state sets is blocked by apply_state, so a change here is
      // the player's own and is saved at once.
      const int value = memory_combo_->currentData().toInt();
      act("settings.set", "{\"memoryMB\":" + std::to_string(value) + "}");
    });
    performance_layout->addWidget(
        card_row("Memory", "How much heap the game receives at launch", memory_combo_));
    layout->addWidget(performance);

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
    layout->addWidget(launch);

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
    layout->addWidget(interface_card);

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
    layout->addWidget(launcher);

    // --- diagnostics ------------------------------------------------------
    auto* advanced = card();
    auto* advanced_layout = new QVBoxLayout(advanced);
    advanced_layout->setContentsMargins(16, 14, 16, 14);
    advanced_layout->setSpacing(0);
    advanced_layout->addWidget(text_label("DIAGNOSTICS", "eyebrow"));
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
    advanced_layout->addWidget(
        card_row("Logs", "What the launcher and the game wrote", log_control));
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
    skip_integrity_ = new QCheckBox("Start even when a file does not match");
    QObject::connect(skip_integrity_, &QCheckBox::toggled, this, [this](bool on) {
      act("settings.set", std::string("{\"skipIntegrity\":") + (on ? "true" : "false") + "}");
    });
    advanced_layout->addWidget(
        card_row("Start anyway", "Skips the integrity pass for the next launch", skip_integrity_));
    layout->addWidget(advanced);

    // --- about ------------------------------------------------------------
    auto* about = card();
    auto* about_layout = new QVBoxLayout(about);
    about_layout->setContentsMargins(16, 14, 16, 14);
    about_layout->setSpacing(0);
    about_layout->addWidget(text_label("ABOUT", "eyebrow"));
    auto* about_control = new QWidget();
    auto* about_control_layout = new QVBoxLayout(about_control);
    about_control_layout->setContentsMargins(0, 0, 0, 0);
    about_control_layout->setSpacing(3);
    about_launcher_ = text_label("Launcher 1.0.0", "value");
    about_client_ = text_label("", "hint");
    about_game_ = text_label("", "path", true);
    about_control_layout->addWidget(about_launcher_);
    about_control_layout->addWidget(about_client_);
    about_control_layout->addWidget(about_game_);
    about_layout->addWidget(
        card_row("About", "One mark, one window, one product", about_control));
    layout->addWidget(about);
    layout->addStretch(1);
    return page_of(content);
  }

  Call call_;
  Quit on_quit_;
  QNetworkAccessManager* network_ = nullptr;
  QTimer* timer_ = nullptr;
  QStackedWidget* pages_ = nullptr;
  JsonValue state_;
  bool busy_ = false;

  std::vector<NavButton*> nav_;
  QWidget* sidebar_ = nullptr;
  QLabel* brand_mark_ = nullptr;
  QWidget* account_box_ = nullptr;

  FlowGrid* tile_grid_ = nullptr;
  FlowGrid* version_grid_ = nullptr;
  FlowGrid* servers_grid_ = nullptr;
  FlowGrid* skins_grid_ = nullptr;

  // home
  QLabel* top_face_ = nullptr;
  QLabel* top_account_ = nullptr;
  QLabel* hero_status_copy_ = nullptr;
  QLabel* hero_subtitle_ = nullptr;
  QLabel* hero_status_ = nullptr;
  QLabel* hero_dot_ = nullptr;
  QLabel* hero_face_ = nullptr;
  QLabel* hero_account_ = nullptr;
  QLabel* hero_account_detail_ = nullptr;
  QPushButton* hero_sign_in_ = nullptr;
  QPushButton* hero_sign_out_ = nullptr;
  QLineEdit* named_nick_ = nullptr;
  QLineEdit* named_password_ = nullptr;
  QPushButton* named_button_ = nullptr;
  QLabel* named_error_ = nullptr;

  // friends
  QLabel* friends_state_ = nullptr;
  QLabel* friends_empty_ = nullptr;
  QLineEdit* friends_nick_ = nullptr;
  QPushButton* friends_add_ = nullptr;
  QListWidget* friends_list_ = nullptr;
  QHash<QString, QIcon> friend_icons_;
  QStringList friends_signature_;

  // news
  QListWidget* news_list_ = nullptr;
  QLabel* news_empty_ = nullptr;
  QStringList news_signature_;

  // the settings page: one inner rail and the pages it shows
  QStackedWidget* settings_stack_ = nullptr;
  std::vector<QPushButton*> settings_tabs_;
  QLabel* account_head_name_ = nullptr;
  QLabel* account_license_ = nullptr;

  QPushButton* play_ = nullptr;
  QLabel* play_hint_ = nullptr;
  QPushButton* mode_forge_ = nullptr;
  QPushButton* mode_optifine_ = nullptr;
  QLabel* home_mode_label_ = nullptr;
  QWidget* progress_card_ = nullptr;
  QLabel* stage_ = nullptr;
  QLabel* percent_label_ = nullptr;
  QProgressBar* bar_ = nullptr;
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

  // versions
  QLabel* profile_name_ = nullptr;
  QLabel* profile_sub_ = nullptr;
  QLabel* profile_state_ = nullptr;
  QLabel* profile_dir_ = nullptr;
  QPushButton* profile_forge_ = nullptr;
  QPushButton* profile_optifine_ = nullptr;
  QLabel* optifine_state_ = nullptr;
  QLabel* optifine_detail_ = nullptr;
  QListWidget* versions_list_ = nullptr;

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
  QLabel* skins_stage_ = nullptr;
  QComboBox* skins_model_ = nullptr;
  QPushButton* skins_upload_ = nullptr;
  QPushButton* skins_delete_ = nullptr;
  QLabel* skins_file_hint_ = nullptr;
  QListWidget* skins_history_ = nullptr;
  QLabel* skins_history_empty_ = nullptr;
  QString current_skin_url_;
  QString account_skin_url_;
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
  QCheckBox* skip_integrity_ = nullptr;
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

  // Set while the player is typing the arguments, so the poll never rewrites
  // the box under the cursor; cleared by Apply.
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
            ",\"qt\":true,\"pages\":4}";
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
    window.show();

    // The start-of-session release check: the launcher used to wait for the
    // player to find Check Releases on the news page, which meant a build from
    // months ago kept running without any news about its replacement. Both
    // components are checked, independently; a package is then applied if a
    // newer launcher is published, or installed for the client if a new client
    // or a missing one is published. The check runs in the background of the Qt
    // event loop, so the window is never blocked.
    QTimer::singleShot(400, &window, [&window]() {
      window.auto_update();
    });

    const auto document = nebula::parse_json(state_json(), nullptr);
    if (document.has_value() && document->is_object()) window.apply_state(*document);
    application.exec();
    out = "{\"closed\":true}";
    return NEBULA_OK;
  }

  std::string state_json() {
    std::string answer;
    if (host().call("Nebula.Core", "state", "{}", answer) != NEBULA_OK) return "{}";
    return answer;
  }
};

}  // namespace

NEBULA_EXPORTS(UI)
