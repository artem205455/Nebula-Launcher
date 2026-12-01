// Nebula.UI: the launcher's window, on Qt 6 Widgets.
//
// The window is the one design in cpp/design — a graphite surface with blue and
// cyan accents — drawn here with Qt widgets and one stylesheet rather than with
// a WebView: the launcher is one executable and a few DLLs, and a browser
// engine would be a second runtime to ship, to keep patched and to keep warm in
// the background.
//
// Every control calls a Nebula.Core command and shows what came back. Nothing
// here invents a value: a version, a player's name, a server's player count and
// a launch's progress are all read from the state Core publishes, and a refusal
// is shown with the sentence Core gave.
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
#include <QtCore/QEvent>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QPropertyAnimation>
#include <QtCore/QRect>
#include <QtCore/QSignalBlocker>
#include <QtCore/QString>
#include <QtCore/QStringList>
#include <QtCore/QTimer>
#include <QtCore/QUrl>
#include <QtGui/QCloseEvent>
#include <QtGui/QResizeEvent>
#include <QtGui/QColor>
#include <QtGui/QFont>
#include <QtGui/QIcon>
#include <QtGui/QImage>
#include <QtGui/QPainter>
#include <QtGui/QPixmap>
#include <QtNetwork/QNetworkAccessManager>
#include <QtNetwork/QNetworkReply>
#include <QtNetwork/QNetworkRequest>
#include <QtWidgets/QApplication>
#include <QtWidgets/QCheckBox>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QFileDialog>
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
#include <QtWidgets/QSpinBox>
#include <QtWidgets/QStackedWidget>
#include <QtWidgets/QStatusBar>
#include <QtWidgets/QStyle>
#include <QtWidgets/QVBoxLayout>
#include <QtWidgets/QWidget>

#include <cstdio>
#include <cstring>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace {

using nebula::JsonValue;

// One design system for all five pages: graphite surfaces, blue and cyan
// accents, one radius scale, one hairline and one motion curve. Every control
// has hover, pressed, checked and disabled states defined here, so no page can
// fall back to a platform button. The design reference is cpp/design/styles.css.
const char kStyle[] = R"QSS(
* { outline: none; }
QWidget {
  background: #0a0e16; color: #edf2f8;
  font-family: "Segoe UI", "Manrope", sans-serif; font-size: 13px;
  selection-background-color: #1d4ed8; selection-color: #ffffff;
}
QWidget#sidebar {
  background: #0d131d; border-right: 1px solid rgba(173,198,228,32);
}
QWidget#card, QWidget#banner {
  background: #101722; border: 1px solid rgba(173,198,228,36); border-radius: 14px;
}
QWidget#banner { background: #171724; border-color: #4a3550; }
QScrollArea, QScrollArea > QWidget > QWidget { background: transparent; border: none; }
QLabel { background: transparent; }
QLabel[role="eyebrow"] { color: #7d8ca4; font-size: 11px; font-weight: 700; }
QLabel[role="title"] { color: #f4f8ff; font-size: 27px; font-weight: 700; }
QLabel[role="sub"] { color: #9aa7b8; font-size: 13px; }
QLabel[role="label"] { color: #edf2f8; font-weight: 600; }
QLabel[role="hint"] { color: #9aa7b8; font-size: 12px; }
QLabel[role="value"] { color: #edf2f8; font-size: 15px; font-weight: 600; }
QLabel[role="path"] { color: #9aa7b8; font-size: 12px; font-family: "Consolas", monospace; }
QLabel[role="warn"] { color: #ffc46b; font-size: 12px; }
QLabel[role="error"] { color: #ff8d8d; font-size: 12px; }
QLabel[role="accent"] { color: #35b8ff; font-weight: 700; }
QLabel#brand { font-size: 20px; font-weight: 800; color: #edf2f8; }
QLabel#mark {
  background: #12203a; border: 1px solid #24457a; border-radius: 12px;
  color: #60a5fa; font-size: 22px; font-weight: 800;
}
QLabel#pill, QLabel#pillOff {
  border-radius: 9px; padding: 2px 8px; font-size: 11px; font-weight: 700;
}
QLabel#pill { background: rgba(22,140,255,26); border: 1px solid rgba(53,184,255,70); color: #7dd3fc; }
QLabel#pillOff { background: rgba(255,196,107,22); border: 1px solid rgba(255,196,107,64); color: #ffc46b; }
QPushButton {
  background: #111a28; border: 1px solid rgba(173,198,228,36); border-radius: 9px;
  padding: 7px 14px; color: #cfdbef;
}
QPushButton:hover { background: #17243a; border-color: rgba(53,184,255,96); color: #f4f8ff; }
QPushButton:pressed { background: #0b1624; border-color: rgba(22,140,255,120); }
QPushButton:disabled { color: #5b6b80; background: #0e1520; border-color: rgba(173,198,228,16); }
QPushButton:focus-visible { border: 2px solid #35b8ff; }
QPushButton[nav="true"] {
  background: transparent; border: none; border-left: 2px solid transparent;
  border-radius: 9px; padding: 9px 12px; text-align: left;
  color: #9aa7b8; font-weight: 600;
}
QPushButton[nav="true"]:hover { background: #16202e; color: #f4f8ff; }
QPushButton[nav="true"]:checked {
  background: rgba(22,140,255,26); border-left: 2px solid #35b8ff; color: #ffffff;
}
QPushButton[nav="true"]:disabled { color: #4d5b70; background: transparent; }
QPushButton[primary="true"] {
  background: #1264ce; border: 1px solid #35b8ff; color: #ffffff;
  font-weight: 700; padding: 10px 22px; border-radius: 11px;
}
QPushButton[primary="true"]:hover { background: #168cff; border-color: #7dd3fc; }
QPushButton[primary="true"]:pressed { background: #0e4fa5; }
QPushButton[primary="true"]:disabled { background: #17233c; border-color: #1f2f4a; color: #56688a; }
QPushButton[danger="true"] { background: #2a1b28; border-color: #654256; color: #ffc0cb; }
QPushButton[danger="true"]:hover { background: #3a2233; border-color: #9a5c7a; }
QLineEdit, QComboBox, QSpinBox {
  background: #0d131d; border: 1px solid rgba(173,198,228,40); border-radius: 9px;
  padding: 7px 10px; color: #edf2f8;
}
QLineEdit:hover, QComboBox:hover, QSpinBox:hover { border-color: rgba(173,198,228,80); }
QLineEdit:focus, QComboBox:focus, QSpinBox:focus { border-color: #35b8ff; }
QLineEdit:disabled, QComboBox:disabled, QSpinBox:disabled { color: #5b6b80; background: #0e1520; }
QLineEdit::placeholder { color: #66768f; }
QComboBox QAbstractItemView {
  background: #101722; border: 1px solid rgba(173,198,228,40);
  selection-background-color: #1d4ed8; selection-color: #ffffff;
  border-radius: 9px; padding: 4px;
}
QSpinBox::up-button, QSpinBox::down-button { width: 16px; border: none; background: transparent; }
QSpinBox::up-arrow, QSpinBox::down-arrow { image: none; border: none; width: 0; height: 0; }
QProgressBar {
  background: #0d131d; border: 1px solid rgba(173,198,228,32); border-radius: 5px;
  height: 8px; text-align: center; color: transparent;
}
QProgressBar::chunk { background: #168cff; border-radius: 4px; }
QListWidget {
  background: #0d131d; border: 1px solid rgba(173,198,228,32);
  border-radius: 10px; padding: 4px;
}
QListWidget::item { padding: 8px 10px; border-radius: 8px; }
QListWidget::item:hover { background: #16202e; }
QListWidget::item:selected { background: rgba(22,140,255,40); color: #ffffff; }
QCheckBox { color: #cfdbef; spacing: 8px; }
QCheckBox::indicator {
  width: 16px; height: 16px; border-radius: 5px;
  border: 1px solid rgba(173,198,228,60); background: #0d131d;
}
QCheckBox::indicator:hover { border-color: #35b8ff; }
QCheckBox::indicator:checked { background: #168cff; border-color: #35b8ff; }
QCheckBox::indicator:disabled { background: #0e1520; border-color: rgba(173,198,228,16); }
QStatusBar { background: #0d131d; color: #9aa7b8; border-top: 1px solid rgba(173,198,228,32); }
QScrollBar:vertical { background: transparent; width: 10px; margin: 2px; }
QScrollBar::handle:vertical { background: #22314a; border-radius: 5px; min-height: 30px; }
QScrollBar::handle:vertical:hover { background: #2e4569; }
QScrollBar::add-line, QScrollBar::sub-line { height: 0; }
QScrollBar::add-page, QScrollBar::sub-page { background: transparent; }
QToolTip { background: #101722; color: #edf2f8; border: 1px solid rgba(173,198,228,40); padding: 4px; }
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

QLabel* text_label(const QString& text, const char* role = nullptr) {
  auto* label = new QLabel(text);
  label->setWordWrap(true);
  if (role != nullptr) label->setProperty("role", role);
  return label;
}

QPushButton* button(const QString& text, bool primary = false) {
  auto* created = new QPushButton(text);
  created->setCursor(Qt::PointingHandCursor);
  if (primary) created->setProperty("primary", true);
  return created;
}

// The window's own icon comes from the EXE's real icon resource: Explorer,
// Properties, the taskbar and the title bar then show the same picture. A PNG
// beside the executable would be a second source that an update can forget.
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

// A small, action-driven transition: a page change fades its new content in.
// Disabled by the saved setting and by the platform's reduced-motion hint.
void fade_in(QWidget* widget, bool animations) {
  if (!animations || widget == nullptr) return;
  auto* effect = new QGraphicsOpacityEffect(widget);
  widget->setGraphicsEffect(effect);
  auto* animation = new QPropertyAnimation(effect, "opacity", widget);
  animation->setDuration(160);
  animation->setStartValue(0.0);
  animation->setEndValue(1.0);
  animation->setEasingCurve(QEasingCurve::InOutQuad);
  QObject::connect(animation, &QPropertyAnimation::finished, widget, [widget] {
    widget->setGraphicsEffect(nullptr);
  });
  animation->start(QAbstractAnimation::DeleteWhenStopped);
}

QWidget* card() {
  auto* panel = new QWidget();
  panel->setObjectName("card");
  return panel;
}

QWidget* card_row(const QString& label, const QString& hint, QWidget* control) {
  auto* row = new QWidget();
  auto* layout = new QHBoxLayout(row);
  layout->setContentsMargins(16, 12, 16, 12);
  layout->setSpacing(16);
  auto* texts = new QVBoxLayout();
  texts->setSpacing(2);
  texts->addWidget(text_label(label, "label"));
  if (!hint.isEmpty()) texts->addWidget(text_label(hint, "hint"));
  layout->addLayout(texts, 1);
  if (control != nullptr) layout->addWidget(control, 0, Qt::AlignRight | Qt::AlignVCenter);
  return row;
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
  // A 16x32 canvas: head, body, two arms and two legs, front side only.
  QImage canvas(16, 32, QImage::Format_ARGB32);
  canvas.fill(Qt::transparent);
  QPainter painter(&canvas);
  painter.setRenderHint(QPainter::SmoothPixmapTransform, false);
  auto part = [&painter, &texture](int x, int y, int w, int h, int dx, int dy) {
    painter.drawImage(QRect(dx, dy, w, h), texture, QRect(x, y, w, h));
  };
  part(8, 8, 8, 8, 4, 0);                       // head
  if (texture.height() >= 64) part(40, 8, 8, 8, 4, 0);  // hat
  part(20, 20, 8, 12, 4, 8);                     // body
  if (texture.height() >= 64) part(20, 36, 8, 12, 4, 8);
  const int arm = slim ? 3 : 4;
  part(44, 20, arm, 12, 4 + 8, 8);               // right arm
  if (texture.height() >= 64) part(44, 36, arm, 12, 4 + 8, 8);
  part(4, 20, arm, 12, 4 - arm, 8);                // left arm
  if (texture.height() >= 64) part(4, 36, arm, 12, 4 - arm, 8);
  part(4, 20, 4, 12, 4, 20);                      // right leg
  if (texture.height() >= 64) part(4, 36, 4, 12, 4, 20);
  part(20, 20, 4, 12, 8, 20);                     // left leg
  if (texture.height() >= 64) part(20, 36, 4, 12, 8, 20);
  painter.end();
  return canvas;
}

// The window. It is one QMainWindow with a sidebar and five pages, and it never
// does work of its own: every action is one Nebula.Core command.
class LauncherWindow final : public QMainWindow {
 public:
  using Call = std::function<int32_t(std::string_view, const std::string&, std::string&)>;
  using Quit = std::function<void()>;

  LauncherWindow(Call call, Quit on_quit)
      : call_(std::move(call)), on_quit_(std::move(on_quit)) {
    setWindowTitle("Nebula");
    setWindowIcon(brand_icon());
    resize(1180, 720);
    setMinimumSize(880, 560);
    network_ = new QNetworkAccessManager(this);

    auto* central = new QWidget();
    auto* layout = new QHBoxLayout(central);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(build_sidebar(), 0);
    pages_ = new QStackedWidget();
    pages_->addWidget(build_home());
    pages_->addWidget(build_versions());
    pages_->addWidget(build_servers());
    pages_->addWidget(build_skins());
    pages_->addWidget(build_settings());
    layout->addWidget(pages_, 1);
    setCentralWidget(central);
    statusBar()->showMessage("Ready");
    set_page(0);

    timer_ = new QTimer(this);
    timer_->setInterval(500);
    QObject::connect(timer_, &QTimer::timeout, this, [this] { poll(); });
    timer_->start();
  }

  LauncherWindow(const LauncherWindow&) = delete;
  LauncherWindow& operator=(const LauncherWindow&) = delete;

  void apply_state(const JsonValue& state) {
    state_ = state;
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

    // --- home ------------------------------------------------------------
    const QString player = flag(account, "signedIn", false)
                              ? field(account, "name")
                              : QStringLiteral("Not signed in");
    hero_account_->setText(player);
    top_account_->setText(player);
    hero_sign_in_->setVisible(!flag(account, "signedIn", false));
    hero_sign_out_->setVisible(flag(account, "signedIn", false));
    menu_refresh_->setVisible(flag(account, "signedIn", false));
    const QString license = flag(account, "signedIn", false)
                                ? (flag(account, "entitled", false)
                                       ? QStringLiteral("Minecraft Java Edition")
                                       : field(account, "detail"))
                                : field(sign_in, "detail");
    hero_account_detail_->setText(license);
    menu_sign_in_->setVisible(!flag(account, "signedIn", false));
    menu_sign_out_->setVisible(flag(account, "signedIn", false));

    const QString client_version = field(client, "version");
    const bool client_installed = flag(client, "installed", false);
    const bool client_healthy = flag(client, "healthy", false);
    hero_client_->setText(client_version.isEmpty() ? QStringLiteral("1.0.0") : client_version);
    client_state_->setText(client_installed ? (client_healthy ? "Ready" : "Broken") : "Missing");
    client_value_->setText(client_version.isEmpty() ? QStringLiteral("Not installed")
                                                   : "Nebula Client " + client_version);
    client_sub_->setText(field(client, "detail"));
    client_action_->setVisible(!client_installed || !client_healthy);

    const QString mode = field(state_, "mode");
    const QString mode_label = field(state_, "modeLabel");
    hero_mode_->setText(mode_label);
    for (QPushButton* segment : {mode_forge_, mode_optifine_, profile_forge_, profile_optifine_}) {
      if (segment == nullptr) continue;
      const bool active = segment->property("modeValue").toString() == mode;
      segment->setProperty("primary", active);
      segment->style()->unpolish(segment);
      segment->style()->polish(segment);
    }
    home_mode_label_->setText(mode == "forge-optifine" ? "Forge + OptiFine" : "Forge");

    const QString java_version = field(java, "version");
    const bool java_found = flag(java, "found", false);
    java_state_->setText(java_found ? "Java " + java_version : "Missing");
    java_value_->setText(java_found ? QStringLiteral("Java ") + java_version
                                    : QStringLiteral("Java 8 not found"));
    java_sub_->setText(field(java, "problem"));
    java_problem_->setText(field(java, "problem"));
    java_problem_->setVisible(!flag(java, "found", false));
    java_path_->setText(field(java, "path"));
    set_java_->setText(java_found ? QStringLiteral("Java ") + java_version
                                  : QStringLiteral("Not found"));
    set_java_path_->setText(field(java, "path"));

    integrity_state_->setText(field(integrity, "status") == "ok" ? "OK"
                              : field(integrity, "status") == "mismatch" ? "Mismatch"
                                                                        : "Not checked");
    integrity_value_->setText(field(integrity, "detail"));

    const QString game_dir = field(state_, "gameDir");
    folder_value_->setText(game_dir);
    folder_sub_->setText(game_dir.isEmpty() ? QStringLiteral("The game folder is not known yet")
                                           : QStringLiteral("Worlds, mods and screenshots live here"));
    set_game_dir_->setText(game_dir);
    set_game_dir_->setEnabled(!editing_game_dir_);
    about_game_->setText(game_dir);

    const QString platform = field(state_, "platform");
    set_platform_->setText(platform);
    set_install_dir_->setText(field(state_, "installDir"));
    set_log_file_->setText(field(state_, "logFile"));
    set_integrity_->setText(field(integrity, "status") + " — " + field(integrity, "detail"));
    launcher_version_->setText("Launcher " + field(state_, "launcherVersion"));
    about_launcher_->setText(field(state_, "launcherVersion"));
    about_client_->setText(client_version.isEmpty() ? QStringLiteral("not installed") : client_version);

    const bool prepared = flag(profile, "prepared", false);
    hero_status_->setText(!client_installed
                              ? QStringLiteral("Client install required")
                              : (prepared ? QStringLiteral("Ready to play")
                                          : QStringLiteral("Profile install required")));
    hero_dot_->setStyleSheet(prepared && client_healthy
                                 ? QStringLiteral("background:#58d19a;border-radius:5px;")
                                 : QStringLiteral("background:#ffc46b;border-radius:5px;"));
    const bool waiting_sign_in = field(sign_in, "state") == "waiting";
    hero_sign_in_->setText(waiting_sign_in ? QStringLiteral("Cancel sign-in")
                                           : QStringLiteral("Sign in with Microsoft"));
    menu_sign_in_->setText(waiting_sign_in ? QStringLiteral("Cancel sign-in")
                                           : QStringLiteral("Sign in with Microsoft"));

    // The launch panel: the bar, the stage and the two buttons.
    const bool running = flag(run, "running", false);
    const bool busy = flag(run, "busy", false);
    const bool failed = flag(run, "failed", false);
    const int percent = number(run, "percent", 0);
    stage_->setText(field(run, "stage"));
    percent_label_->setText(QString::number(percent) + "%");
    bar_->setValue(percent);
    progress_detail_->setText(field(run, "detail"));
    progress_card_->setVisible(busy || running || failed);
    // Cancel stops a preparation between two files; it cannot stop the game,
    // which is the player's own process. Presenting it as Stop was a lie.
    cancel_->setVisible(busy);
    cancel_->setText("Cancel");
    play_->setEnabled(!running && !busy);
    play_->setText(running ? "Minecraft is running"
                           : (busy ? "Preparing…" : "Play"));
    play_->setProperty("primary", !running && !busy);
    play_->style()->unpolish(play_);
    play_->style()->polish(play_);
    launch_hint_->setText(
        running ? QStringLiteral("Minecraft is running: closing the launcher keeps it running")
                : (busy ? QStringLiteral("Cancel stops between two files; nothing is left half-written")
                        : (client_installed && client_healthy && prepared
                               ? QStringLiteral("The game starts as the signed-in account")
                               : QStringLiteral("Play installs what is missing, then starts the game"))));
    if (!failed) banner_->setVisible(false);
    else if (!banner_->isVisible()) {
      banner_->setVisible(true);
      banner_title_->setText("The run stopped");
      banner_text_->setText(field(run, "detail"));
    }
    skip_integrity_->setChecked(flag(state_, "skipIntegrity", false));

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
    profile_sub_->setText("Minecraft " + field(profile, "minecraft") + " - Forge " +
                          field(profile, "forge"));
    profile_state_->setText(prepared ? "Prepared" : "Not prepared");
    profile_dir_->setText(field(profile, "dir"));
    optifine_state_->setText(flag(optifine, "installed", false)
                                 ? "OptiFine " + field(optifine, "version")
                                 : "Not installed");
    optifine_detail_->setText(field(optifine, "detail"));
    versions_list_->clear();
    auto add_version = [this](const QString& name, const QString& note, bool installed) {
      auto* item = new QListWidgetItem(name + (installed ? "   ·   " + note : "   ·   not installed"));
      item->setForeground(installed ? QColor(0xed, 0xf2, 0xf8) : QColor(0x9a, 0xa7, 0xb8));
      versions_list_->addItem(item);
    };
    add_version("Minecraft 1.8.9", "the version this launcher prepares", true);
    add_version("1.8.9-forge " + field(profile, "forge"),
                prepared ? "prepared on disk" : "not prepared", prepared);

    // --- servers ----------------------------------------------------------
    servers_list_->clear();
    const JsonValue* list = servers.get("list");
    if (list != nullptr && list->is_array()) {
      for (const JsonValue& entry : list->array) {
        if (!entry.is_object()) continue;
        const bool checked = flag(entry, "checked", false);
        const bool online = flag(entry, "online", false);
        QString line = field(entry, "name") + "   -   " + field(entry, "address");
        if (!checked) {
          line += "   -   not checked";
        } else if (online) {
          line += "   -   " + QString::number(number(entry, "players", 0)) + "/" +
                  QString::number(number(entry, "max", 0)) + "   -   " +
                  field(entry, "version") + "   -   " +
                  QString::number(number(entry, "latencyMs", 0)) + " ms";
        } else {
          line += "   -   " + field(entry, "error");
        }
        auto* item = new QListWidgetItem(line);
        item->setData(Qt::UserRole, field(entry, "id"));
        item->setForeground(checked && online ? QColor(0xe6, 0xed, 0xf7) : QColor(0x8b, 0x9b, 0xb4));
        servers_list_->addItem(item);
      }
    }
    servers_empty_->setVisible(servers_list_->count() == 0);

    // --- skins ------------------------------------------------------------
    const bool linked = flag(skins, "linked", false);
    skins_state_->setText(linked ? "Connected" : "Not connected");
    skins_name_->setText(linked ? field(skins, "name") : QStringLiteral("Nebula Skins"));
    skins_uuid_->setText(field(skins, "uuid"));
    skins_hint_->setText(field(skins, "detail"));
    const QString status = field(skins, "status");
    skins_connect_->setVisible(!linked && status != "waiting");
    skins_cancel_->setVisible(status == "waiting");
    skins_disconnect_->setVisible(linked);
    skins_code_->setText(field(skins, "code"));
    skins_code_row_->setVisible(!field(skins, "code").isEmpty());
    skins_address_->setText(field(skins, "url"));
    skins_address_->setVisible(!field(skins, "url").isEmpty());
    skins_upload_->setEnabled(chosen_skin_ready_ && !chosen_skin_base64_.empty());
    skins_delete_->setEnabled(linked);
    skins_history_->clear();
    const JsonValue& history = node("skins");
    const JsonValue* entries = history.get("history");
    if (entries != nullptr && entries->is_array()) {
      for (const JsonValue& entry : entries->array) {
        if (!entry.is_object()) continue;
        const bool current = flag(entry, "current", false);
        auto* item = new QListWidgetItem(
            (current ? QStringLiteral("current   -   ") : QString()) +
            field(entry, "model") + "   -   " +
            (flag(entry, "current", false) ? QStringLiteral("in use") : field(entry, "updatedAt")));
        item->setData(Qt::UserRole, field(entry, "url"));
        skins_history_->addItem(item);
      }
    }
    skins_history_empty_->setVisible(skins_history_->count() == 0);
    const JsonValue& skin = node("skins");
    const JsonValue* current_skin = skin.get("skin");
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
            skins_stage_->setPixmap(QPixmap::fromImage(body).scaled(256, 512, Qt::KeepAspectRatio,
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
        const QPixmap pixmap = QPixmap::fromImage(face).scaled(32, 32, Qt::KeepAspectRatio,
                                                               Qt::FastTransformation);
        hero_face_->setPixmap(pixmap);
        hero_face_->setVisible(true);
        top_face_->setPixmap(pixmap);
        top_face_->setVisible(true);
      });
    }

    // --- settings ---------------------------------------------------------
    if (!editing_game_dir_) set_game_dir_->setText(game_dir);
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
    const QString language = field(state_, "language");
    const int language_index = language_combo_->findData(language);
    if (language_index >= 0) {
      QSignalBlocker blocker(language_combo_);
      language_combo_->setCurrentIndex(language_index);
    }
    const JsonValue& launcher_update = node("update");
    const JsonValue& launcher_info = launcher_update.get("launcher") != nullptr
                                        ? *launcher_update.get("launcher")
                                        : empty_object();
    launcher_hint_->setText(field(launcher_info, "message"));
    launcher_latest_->setText(field(launcher_info, "latest"));
    update_launcher_->setVisible(flag(launcher_info, "available", false));

    // The switcher lists every account remembered in launcher.json. Rebuilding
    // it only when the list changed keeps an open drop-down from closing under
    // the player's cursor on every 500 ms poll.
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
          if (flag(entry, "active", false)) account_switch_->setCurrentIndex(
              account_switch_->count() - 1);
        }
      }
      account_switch_->setVisible(account_switch_->count() > 1);
    }

    // --- the frame's own state -------------------------------------------
    set_busy(busy || running);
    setWindowTitle("Nebula — " + player);
  }

 protected:
  void closeEvent(QCloseEvent* event) override {
    if (on_quit_) on_quit_();
    event->accept();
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
  // answers most actions with the whole state, but run.start/cancel and
  // update.check answer with their own document; applying those as state used
  // to wipe the account, the pages and the progress out of the window. The
  // authoritative state always comes from `state`.
  bool act(std::string_view command, const std::string& args) {
    std::string answer;
    const int32_t status = run(command, args, answer);
    if (status != NEBULA_OK) {
      std::string message = answer;
      const auto document = nebula::parse_json(answer, nullptr);
      if (document && document->is_object()) message = document->string_or("error", answer);
      if (message.empty()) message = "the launcher refused the command";
      statusBar()->showMessage(qt(message));
      poll();
      return false;
    }
    const auto document = nebula::parse_json(answer, nullptr);
    std::string message;
    if (document && document->is_object()) message = document->string_or("message");
    const bool waiting = command == "account.signin" || command == "skins.connect" ||
                         command == "servers.refresh" || command == "profile.prepare" ||
                         command == "client.install" || command == "run.start" ||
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
    if (!message.empty()) statusBar()->showMessage(qt(message));
    return true;
  }

  // Installing the client needs a signed release. Core keeps that release in
  // the state only after a check, so ask for the check first instead of
  // looking at a field that has never been filled and reporting a false
  // "not configured".
  bool install_client() {
    auto package_of = [this]() -> const JsonValue* {
      const JsonValue* client = node("update").get("client");
      if (client == nullptr || !client->is_object()) return nullptr;
      return client->get("package");
    };
    if (package_of() == nullptr) {
      act("update.check", "{\"component\":\"client\"}");
      poll();
    }
    const JsonValue* client = node("update").get("client");
    const JsonValue* package = package_of();
    if (client == nullptr || package == nullptr || !package->is_object() ||
        package->string_or("url").empty()) {
      const JsonValue* info = client != nullptr ? client->get("message") : nullptr;
      statusBar()->showMessage(info != nullptr && info->is_string()
                                   ? qt(info->text)
                                   : qt("no client release is configured: a signed release "
                                        "manifest and key are needed before a package is trusted"));
      return false;
    }
    return act("client.install",
               "{\"url\":" + nebula::json_quote(package->string_or("url")) +
                   ",\"sha256\":" + nebula::json_quote(package->string_or("sha256")) +
                   ",\"size\":" + std::to_string(package->integer_or("size", 0)) +
                   ",\"version\":" + nebula::json_quote(client->string_or("version")) + "}");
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
  }

  void resizeEvent(QResizeEvent* event) override {
    QMainWindow::resizeEvent(event);
    // Two columns on a narrow window, four on a wide one; the sidebar becomes
    // a rail with no text. No page is clipped or horizontally scrolled.
    const bool narrow = width() < 1100;
    if (sidebar_ != nullptr) sidebar_->setFixedWidth(narrow ? 68 : 232);
    if (brand_label_ != nullptr) brand_label_->setVisible(!narrow);
    for (int i = 0; i < static_cast<int>(nav_.size()) && i < 5; ++i) {
      const char* names[] = {"Home", "Versions", "Servers", "Skins", "Settings"};
      nav_[i]->setText(narrow ? QString() : QString::fromUtf8(names[i]));
      nav_[i]->setToolTip(narrow ? QString::fromUtf8(names[i]) : QString());
    }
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
    sidebar->setFixedWidth(232);
    auto* layout = new QVBoxLayout(sidebar);
    layout->setContentsMargins(16, 18, 16, 16);
    layout->setSpacing(6);

    auto* brand_row = new QHBoxLayout();
    auto* mark = new QLabel();
    mark->setObjectName("mark");
    mark->setFixedSize(40, 40);
    mark->setAlignment(Qt::AlignCenter);
    const QIcon icon = brand_icon();
    if (!icon.isNull()) {
      mark->setPixmap(icon.pixmap(32, 32));
      mark->setStyleSheet("background: transparent; border: none;");
    } else {
      mark->setText("N");
    }
    auto* brand = new QLabel("NEBULA");
    brand->setObjectName("brand");
    brand_label_ = brand;
    brand_row->addWidget(mark);
    brand_row->addSpacing(8);
    brand_row->addWidget(brand);
    brand_row->addStretch(1);
    layout->addLayout(brand_row);
    layout->addSpacing(14);

    const char* names[] = {"Home", "Versions", "Servers", "Skins", "Settings"};
    for (int index = 0; index < 5; ++index) {
      auto* item = button(qt(names[index]));
      item->setProperty("nav", true);
      item->setCheckable(true);
      item->setCursor(Qt::PointingHandCursor);
      QObject::connect(item, &QPushButton::clicked, this, [this, index] { set_page(index); });
      nav_.push_back(item);
      layout->addWidget(item);
    }
    layout->addStretch(1);

    auto* account = new QWidget();
    account->setObjectName("card");
    auto* account_layout = new QVBoxLayout(account);
    account_layout->setContentsMargins(12, 10, 12, 10);
    auto* face_row = new QHBoxLayout();
    top_face_ = new QLabel();
    top_face_->setFixedSize(32, 32);
    top_face_->setVisible(false);
    top_account_ = new QLabel("Not signed in");
    top_account_->setProperty("role", "label");
    face_row->addWidget(top_face_);
    face_row->addWidget(top_account_, 1);
    account_layout->addLayout(face_row);
    hero_status_copy_ = new QLabel("Minecraft 1.8.9 - Forge 11.15.1.2318");
    hero_status_copy_->setProperty("role", "hint");
    account_layout->addWidget(hero_status_copy_);
    layout->addWidget(account);
    return sidebar;
  }

  QWidget* page_of(QWidget* content) {
    auto* scroll = new QScrollArea();
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    content->setContentsMargins(28, 24, 28, 24);
    scroll->setWidget(content);
    return scroll;
  }

  QWidget* build_home() {
    auto* content = new QWidget();
    auto* layout = new QVBoxLayout(content);
    layout->setSpacing(16);

    auto* head = new QVBoxLayout();
    head->setSpacing(2);
    head->addWidget(text_label("NEBULA LAUNCHER", "eyebrow"));
    head->addWidget(text_label("Welcome back", "title"));
    auto* sub = text_label("Nebula Client - Minecraft 1.8.9 - Forge 11.15.1.2318", "sub");
    head->addWidget(sub);
    layout->addLayout(head);

    // --- the hero ---------------------------------------------------------
    auto* hero = card();
    auto* hero_layout = new QHBoxLayout(hero);
    hero_layout->setContentsMargins(20, 18, 20, 18);
    hero_layout->setSpacing(20);

    auto* hero_left = new QVBoxLayout();
    hero_left->setSpacing(6);
    auto* titles = new QHBoxLayout();
    auto* hero_title = new QLabel("NEBULA");
    hero_title->setStyleSheet("font-size:24px;font-weight:800;letter-spacing:4px;");
    hero_client_ = new QLabel("1.0.0");
    hero_client_->setObjectName("pill");
    titles->addWidget(hero_title);
    titles->addWidget(hero_client_);
    titles->addStretch(1);
    hero_left->addLayout(titles);
    hero_status_ = text_label("Client install required", "sub");
    hero_left->addWidget(hero_status_);
    auto* account_line = new QHBoxLayout();
    hero_face_ = new QLabel();
    hero_face_->setFixedSize(24, 24);
    hero_face_->setVisible(false);
    hero_account_ = text_label("Not signed in", "value");
    hero_account_detail_ = text_label("No Microsoft account is signed in", "hint");
    hero_sign_in_ = button("Sign in with Microsoft");
    hero_sign_out_ = button("Sign out");
    hero_sign_out_->setVisible(false);
    QObject::connect(hero_sign_in_, &QPushButton::clicked, this, [this] {
      act(field(node("signIn"), "state") == "waiting" ? "account.cancel" : "account.signin", "{}");
    });
    QObject::connect(hero_sign_out_, &QPushButton::clicked, this,
                     [this] { act("account.signout", "{}"); });
    account_line->addWidget(hero_face_);
    account_line->addWidget(hero_account_);
    account_line->addWidget(hero_sign_in_);
    account_line->addWidget(hero_sign_out_);
    account_line->addStretch(1);
    hero_left->addLayout(account_line);
    hero_left->addWidget(hero_account_detail_);
    auto* tags = new QHBoxLayout();
    auto* tag_mc = new QLabel("Minecraft 1.8.9");
    tag_mc->setObjectName("pill");
    hero_mode_ = new QLabel("Forge");
    hero_mode_->setObjectName("pill");
    tags->addWidget(tag_mc);
    tags->addWidget(hero_mode_);
    tags->addStretch(1);
    hero_left->addLayout(tags);
    hero_layout->addLayout(hero_left, 1);

    auto* hero_right = new QVBoxLayout();
    hero_right->setSpacing(8);
    hero_right->setAlignment(Qt::AlignCenter);
    hero_dot_ = new QLabel();
    hero_dot_->setFixedSize(10, 10);
    hero_dot_->setStyleSheet("background:#fbbf24;border-radius:5px;");
    play_ = button("Play", true);
    play_->setMinimumWidth(180);
    play_->setMinimumHeight(48);
    QObject::connect(play_, &QPushButton::clicked, this, [this] {
      if (flag(node("run"), "running", false)) {
        act("run.cancel", "{}");
      } else {
        act("run.start", "{}");
      }
    });
    cancel_ = button("Cancel");
    cancel_->setVisible(false);
    QObject::connect(cancel_, &QPushButton::clicked, this, [this] { act("run.cancel", "{}"); });
    launch_hint_ = text_label("The first press installs the client and Minecraft", "hint");
    launch_hint_->setAlignment(Qt::AlignCenter);
    hero_right->addWidget(hero_dot_, 0, Qt::AlignHCenter);
    hero_right->addWidget(play_, 0, Qt::AlignHCenter);
    hero_right->addWidget(cancel_, 0, Qt::AlignHCenter);
    hero_right->addWidget(launch_hint_);
    hero_layout->addLayout(hero_right, 0);
    layout->addWidget(hero);

    // --- the launch bar ---------------------------------------------------
    auto* launch_bar = card();
    auto* launch_layout = new QHBoxLayout(launch_bar);
    launch_layout->setContentsMargins(20, 14, 20, 14);
    launch_layout->setSpacing(18);
    auto* version_field = new QVBoxLayout();
    version_field->setSpacing(4);
    version_field->addWidget(text_label("Minecraft version", "hint"));
    auto* version_combo = new QComboBox();
    version_combo->addItem("1.8.9");
    version_combo->setEnabled(false);
    version_field->addWidget(version_combo);
    launch_layout->addLayout(version_field);
    auto* mode_field = new QVBoxLayout();
    mode_field->setSpacing(4);
    mode_field->addWidget(text_label("Installation", "hint"));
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
    launch_layout->addLayout(mode_field, 1);
    auto* info_field = new QVBoxLayout();
    info_field->setSpacing(4);
    info_field->addWidget(text_label("What will be installed", "hint"));
    home_mode_label_ = text_label("Forge 11.15.1.2318", "value");
    info_field->addWidget(home_mode_label_);
    launch_layout->addLayout(info_field);
    layout->addWidget(launch_bar);

    // --- progress ---------------------------------------------------------
    progress_card_ = card();
    auto* progress_layout = new QVBoxLayout(progress_card_);
    progress_layout->setContentsMargins(20, 14, 20, 14);
    progress_layout->setSpacing(6);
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
    progress_detail_ = text_label("", "hint");
    auto* progress_cancel = button("Cancel");
    QObject::connect(progress_cancel, &QPushButton::clicked, this,
                     [this] { act("run.cancel", "{}"); });
    progress_foot->addWidget(progress_detail_, 1);
    progress_foot->addWidget(progress_cancel);
    progress_layout->addLayout(progress_foot);
    progress_card_->setVisible(false);
    layout->addWidget(progress_card_);

    // --- the banner -------------------------------------------------------
    banner_ = new QWidget();
    banner_->setObjectName("banner");
    auto* banner_layout = new QHBoxLayout(banner_);
    banner_layout->setContentsMargins(16, 12, 16, 12);
    auto* banner_texts = new QVBoxLayout();
    banner_texts->setSpacing(2);
    banner_title_ = text_label("The run stopped", "label");
    banner_text_ = text_label("", "hint");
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

    // --- the four cards ---------------------------------------------------
    auto* grid = new QGridLayout();
    grid->setSpacing(12);

    auto* client_card = card();
    auto* client_layout = new QVBoxLayout(client_card);
    client_layout->setContentsMargins(16, 14, 16, 14);
    auto* client_head = new QHBoxLayout();
    client_head->addWidget(text_label("Client", "label"));
    client_head->addStretch(1);
    client_state_ = text_label("-", "hint");
    client_head->addWidget(client_state_);
    client_layout->addLayout(client_head);
    client_value_ = text_label("Not installed", "value");
    client_layout->addWidget(client_value_);
    client_sub_ = text_label("", "hint");
    client_layout->addWidget(client_sub_);
    client_action_ = button("Install client");
    QObject::connect(client_action_, &QPushButton::clicked, this,
                     [this] { install_client(); });
    client_layout->addWidget(client_action_);
    grid->addWidget(client_card, 0, 0);

    auto* integrity_card = card();
    auto* integrity_layout = new QVBoxLayout(integrity_card);
    integrity_layout->setContentsMargins(16, 14, 16, 14);
    auto* integrity_head = new QHBoxLayout();
    integrity_head->addWidget(text_label("Integrity", "label"));
    integrity_head->addStretch(1);
    integrity_state_ = text_label("-", "hint");
    integrity_head->addWidget(integrity_state_);
    integrity_layout->addLayout(integrity_head);
    integrity_value_ = text_label("Not checked", "value");
    integrity_layout->addWidget(integrity_value_);
    auto* recheck = button("Check the files");
    QObject::connect(recheck, &QPushButton::clicked, this, [this] { act("refresh", "{}"); });
    integrity_layout->addWidget(recheck);
    grid->addWidget(integrity_card, 0, 1);

    auto* java_card = card();
    auto* java_layout = new QVBoxLayout(java_card);
    java_layout->setContentsMargins(16, 14, 16, 14);
    auto* java_head = new QHBoxLayout();
    java_head->addWidget(text_label("Java 8", "label"));
    java_head->addStretch(1);
    java_state_ = text_label("-", "hint");
    java_head->addWidget(java_state_);
    java_layout->addLayout(java_head);
    java_value_ = text_label("Java 8 not found", "value");
    java_layout->addWidget(java_value_);
    java_sub_ = text_label("", "hint");
    java_layout->addWidget(java_sub_);
    java_problem_ = text_label("", "warn");
    java_problem_->setVisible(false);
    java_layout->addWidget(java_problem_);
    java_path_ = text_label("", "path");
    java_layout->addWidget(java_path_);
    grid->addWidget(java_card, 0, 2);

    auto* folder_card = card();
    auto* folder_layout = new QVBoxLayout(folder_card);
    folder_layout->setContentsMargins(16, 14, 16, 14);
    auto* folder_head = new QHBoxLayout();
    folder_head->addWidget(text_label("Game folder", "label"));
    folder_head->addStretch(1);
    folder_head->addWidget(text_label("1.8.9", "hint"));
    folder_layout->addLayout(folder_head);
    folder_value_ = text_label("", "path");
    folder_layout->addWidget(folder_value_);
    folder_sub_ = text_label("", "hint");
    folder_layout->addWidget(folder_sub_);
    auto* change = button("Change");
    QObject::connect(change, &QPushButton::clicked, this, [this] { set_page(4); });
    folder_layout->addWidget(change);
    grid->addWidget(folder_card, 0, 3);
    layout->addLayout(grid);
    home_grid_ = grid;

    // --- the last launch --------------------------------------------------
    last_card_ = card();
    auto* last_layout = new QVBoxLayout(last_card_);
    last_layout->setContentsMargins(16, 14, 16, 14);
    last_layout->addWidget(text_label("Last launch", "label"));
    auto* last_grid = new QGridLayout();
    last_grid->setHorizontalSpacing(18);
    last_grid->setVerticalSpacing(4);
    const char* names[] = {"When", "Mode", "Client", "Exit code", "Duration"};
    QLabel** values[] = {&last_at_, &last_mode_, &last_client_, &last_exit_, &last_uptime_};
    for (int index = 0; index < 5; ++index) {
      last_grid->addWidget(text_label(qt(names[index]), "hint"), 0, index);
      *values[index] = text_label("-", "value");
      last_grid->addWidget(*values[index], 1, index);
    }
    last_layout->addLayout(last_grid);
    last_card_->setVisible(false);
    layout->addWidget(last_card_);
    layout->addStretch(1);
    return page_of(content);
  }

  QWidget* build_versions() {
    auto* content = new QWidget();
    auto* layout = new QVBoxLayout(content);
    layout->setSpacing(14);
    layout->addWidget(text_label("BUILD", "eyebrow"));
    layout->addWidget(text_label("Versions", "title"));
    layout->addWidget(text_label("The profile this launcher prepares, and what is on disk", "sub"));

    auto* profile = card();
    auto* profile_layout = new QVBoxLayout(profile);
    profile_layout->setContentsMargins(20, 16, 20, 16);
    profile_layout->setSpacing(8);
    auto* head = new QHBoxLayout();
    profile_name_ = text_label("1.8.9-forge", "value");
    profile_sub_ = text_label("Minecraft 1.8.9 - Forge 11.15.1.2318", "hint");
    profile_state_ = text_label("-", "hint");
    head->addWidget(profile_name_);
    head->addWidget(profile_sub_, 1);
    head->addWidget(profile_state_);
    profile_layout->addLayout(head);
    profile_dir_ = text_label("", "path");
    profile_layout->addWidget(profile_dir_);
    auto* mode_row = new QHBoxLayout();
    profile_forge_ = button("Forge");
    profile_forge_->setProperty("modeValue", "forge");
    profile_optifine_ = button("Forge + OptiFine");
    profile_optifine_->setProperty("modeValue", "forge-optifine");
    QObject::connect(profile_forge_, &QPushButton::clicked, this,
                     [this] { act("settings.set", "{\"mode\":\"forge\"}"); });
    QObject::connect(profile_optifine_, &QPushButton::clicked, this,
                     [this] { act("settings.set", "{\"mode\":\"forge-optifine\"}"); });
    mode_row->addWidget(profile_forge_);
    mode_row->addWidget(profile_optifine_);
    mode_row->addStretch(1);
    profile_layout->addLayout(mode_row);
    auto* actions = new QHBoxLayout();
    auto* install_profile = button("Install profile", true);
    QObject::connect(install_profile, &QPushButton::clicked, this, [this] {
      const QString mode = field(state_, "mode");
      const std::string args = mode.isEmpty() ? std::string("{}")
          : "{\"mode\":" + nebula::json_quote(mode.toStdString()) + "}";
      act("profile.prepare", args);
    });
    auto* install_client_button = button("Install client");
    QObject::connect(install_client_button, &QPushButton::clicked, this,
                     [this] { install_client(); });
    auto* check = button("Check the files");
    QObject::connect(check, &QPushButton::clicked, this, [this] { act("refresh", "{}"); });
    auto* remove_profile = button("Remove profile");
    QObject::connect(remove_profile, &QPushButton::clicked, this, [this] {
      if (QMessageBox::question(this, "Remove profile",
                                "Delete versions/1.8.9-forge? Worlds, mods, screenshots and the "
                                "client's settings are not touched.") != QMessageBox::Yes) {
        return;
      }
      act("profile.remove", "{}");
    });
    actions->addWidget(install_profile);
    actions->addWidget(install_client_button);
    actions->addWidget(check);
    actions->addWidget(remove_profile);
    actions->addStretch(1);
    profile_layout->addLayout(actions);
    layout->addWidget(profile);

    auto* optifine = card();
    auto* optifine_layout = new QVBoxLayout(optifine);
    optifine_layout->setContentsMargins(20, 16, 20, 16);
    optifine_layout->setSpacing(8);
    auto* optifine_head = new QHBoxLayout();
    optifine_head->addWidget(text_label("OptiFine", "label"));
    optifine_head->addStretch(1);
    optifine_state_ = text_label("-", "hint");
    optifine_head->addWidget(optifine_state_);
    optifine_layout->addLayout(optifine_head);
    optifine_detail_ = text_label("", "hint");
    optifine_layout->addWidget(optifine_detail_);
    auto* optifine_actions = new QHBoxLayout();
    auto* page = button("Official page");
    QObject::connect(page, &QPushButton::clicked, this,
                     [this] { act("shell.open", "{\"which\":\"page\"}"); });
    auto* choose = button("Choose the file");
    QObject::connect(choose, &QPushButton::clicked, this, [this] {
      const QString file = QFileDialog::getOpenFileName(this, "Choose the OptiFine file",
                                                       QString(), "OptiFine jar (*.jar)");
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
    layout->addWidget(optifine);

    auto* versions = card();
    auto* versions_layout = new QVBoxLayout(versions);
    versions_layout->setContentsMargins(16, 14, 16, 14);
    versions_layout->addWidget(text_label("On disk", "label"));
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
    layout->addWidget(text_label("FAVOURITES", "eyebrow"));
    layout->addWidget(text_label("Servers", "title"));
    layout->addWidget(text_label("Your list, and each server's own status", "sub"));

    auto* add = card();
    auto* add_layout = new QVBoxLayout(add);
    add_layout->setContentsMargins(20, 16, 20, 16);
    add_layout->setSpacing(8);
    add_layout->addWidget(text_label("Add a server", "label"));
    add_layout->addWidget(text_label("An address such as play.example.com or play.example.com:25565",
                                     "hint"));
    auto* fields = new QHBoxLayout();
    server_name_ = new QLineEdit();
    server_name_->setPlaceholderText("Name");
    server_name_->setMaxLength(48);
    server_address_ = new QLineEdit();
    server_address_->setPlaceholderText("play.example.com");
    auto* add_button = button("Add");
    QObject::connect(add_button, &QPushButton::clicked, this, [this] {
      const std::string address = server_address_->text().trimmed().toStdString();
      if (address.empty()) {
        statusBar()->showMessage("a server needs an address");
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
    layout->addWidget(add);

    auto* list_card = card();
    auto* list_layout = new QVBoxLayout(list_card);
    list_layout->setContentsMargins(16, 14, 16, 14);
    auto* list_head = new QHBoxLayout();
    list_head->addWidget(text_label("Favourites", "label"));
    list_head->addStretch(1);
    auto* refresh = button("Check all");
    QObject::connect(refresh, &QPushButton::clicked, this, [this] { act("servers.refresh", "{}"); });
    auto* remove = button("Remove");
    QObject::connect(remove, &QPushButton::clicked, this, [this] {
      QListWidgetItem* item = servers_list_->currentItem();
      if (item == nullptr) {
        statusBar()->showMessage("choose a server first");
        return;
      }
      act("servers.remove",
          "{\"id\":" + nebula::json_quote(item->data(Qt::UserRole).toString().toStdString()) + "}");
    });
    list_head->addWidget(refresh);
    list_head->addWidget(remove);
    list_layout->addLayout(list_head);
    servers_list_ = new QListWidget();
    servers_list_->setMinimumHeight(260);
    list_layout->addWidget(servers_list_);
    servers_empty_ = text_label("No favourites yet", "hint");
    list_layout->addWidget(servers_empty_);
    layout->addWidget(list_card);
    layout->addStretch(1);
    return page_of(content);
  }

  QWidget* build_skins() {
    auto* content = new QWidget();
    auto* layout = new QVBoxLayout(content);
    layout->setSpacing(14);
    layout->addWidget(text_label("NEBULA SKINS", "eyebrow"));
    layout->addWidget(text_label("Skins", "title"));
    layout->addWidget(
        text_label("A session of its own, separate from the Microsoft account", "sub"));

    auto* top = new QHBoxLayout();
    top->setSpacing(12);

    auto* connection = card();
    auto* connection_layout = new QVBoxLayout(connection);
    connection_layout->setContentsMargins(20, 16, 20, 16);
    connection_layout->setSpacing(6);
    auto* head = new QHBoxLayout();
    head->addWidget(text_label("Connection", "label"));
    head->addStretch(1);
    skins_state_ = text_label("Not connected", "hint");
    head->addWidget(skins_state_);
    connection_layout->addLayout(head);
    skins_name_ = text_label("Nebula Skins", "value");
    connection_layout->addWidget(skins_name_);
    skins_uuid_ = text_label("", "path");
    connection_layout->addWidget(skins_uuid_);
    skins_hint_ = text_label("", "hint");
    connection_layout->addWidget(skins_hint_);
    skins_code_row_ = new QWidget();
    auto* code_layout = new QHBoxLayout(skins_code_row_);
    code_layout->setContentsMargins(0, 0, 0, 0);
    code_layout->addWidget(text_label("Code", "hint"));
    skins_code_ = text_label("", "accent");
    code_layout->addWidget(skins_code_, 1);
    skins_code_row_->setVisible(false);
    connection_layout->addWidget(skins_code_row_);
    skins_address_ = text_label("", "path");
    skins_address_->setVisible(false);
    connection_layout->addWidget(skins_address_);
    auto* skins_actions = new QHBoxLayout();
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
    top->addWidget(connection, 1);

    auto* preview = card();
    auto* preview_layout = new QVBoxLayout(preview);
    preview_layout->setContentsMargins(20, 16, 20, 16);
    preview_layout->setSpacing(6);
    auto* preview_head = new QHBoxLayout();
    preview_head->addWidget(text_label("Preview", "label"));
    preview_head->addStretch(1);
    skins_face_ = new QLabel();
    skins_face_->setFixedSize(64, 64);
    preview_head->addWidget(skins_face_);
    preview_layout->addLayout(preview_head);
    skins_stage_ = new QLabel();
    skins_stage_->setFixedSize(256, 512);
    skins_stage_->setAlignment(Qt::AlignCenter);
    skins_stage_->setStyleSheet("background:#0d1420;border:1px solid #1a2434;border-radius:12px;");
    preview_layout->addWidget(skins_stage_, 0, Qt::AlignHCenter);
    skins_preview_hint_ = text_label("", "hint");
    preview_layout->addWidget(skins_preview_hint_);
    top->addWidget(preview, 0);
    layout->addLayout(top);

    auto* texture = card();
    auto* texture_layout = new QVBoxLayout(texture);
    texture_layout->setContentsMargins(20, 16, 20, 16);
    texture_layout->setSpacing(8);
    texture_layout->addWidget(text_label("Texture", "label"));
    texture_layout->addWidget(text_label("A PNG of 64×64 or 64×32, up to 64 KiB", "hint"));
    auto* texture_actions = new QHBoxLayout();
    auto* choose = button("Choose a PNG");
    QObject::connect(choose, &QPushButton::clicked, this, [this] {
      const QString file = QFileDialog::getOpenFileName(this, "Choose a skin", QString(),
                                                       "PNG image (*.png)");
      if (file.isEmpty()) return;
      QFile input(file);
      if (!input.open(QIODevice::ReadOnly)) {
        statusBar()->showMessage("the skin cannot be read");
        return;
      }
      const QByteArray bytes = input.readAll();
      input.close();
      QImage image;
      if (!image.loadFromData(bytes) ||
          (image.width() != 64 || (image.height() != 64 && image.height() != 32))) {
        statusBar()->showMessage("a skin is a 64×64 or 64×32 PNG");
        return;
      }
      chosen_skin_base64_ = bytes.toBase64().toStdString();
      chosen_skin_ready_ = true;
      const QImage body = skin_body(image, false);
      if (!body.isNull()) {
        skins_stage_->setPixmap(QPixmap::fromImage(body).scaled(256, 512, Qt::KeepAspectRatio,
                                                                 Qt::FastTransformation));
      }
      skins_file_hint_->setText(QFileInfo(file).fileName());
      skins_upload_->setEnabled(true);
    });
    skins_model_ = new QComboBox();
    skins_model_->addItem("Classic", "classic");
    skins_model_->addItem("Slim", "slim");
    skins_upload_ = button("Set the skin", true);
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
    layout->addWidget(texture);

    auto* history = card();
    auto* history_layout = new QVBoxLayout(history);
    history_layout->setContentsMargins(16, 14, 16, 14);
    auto* history_head = new QHBoxLayout();
    history_head->addWidget(text_label("History", "label"));
    history_head->addWidget(text_label("the last 20 skins", "hint"));
    history_head->addStretch(1);
    history_layout->addLayout(history_head);
    skins_history_ = new QListWidget();
    skins_history_->setMinimumHeight(180);
    QObject::connect(skins_history_, &QListWidget::itemClicked, this, [this](QListWidgetItem* item) {
      if (item == nullptr) return;
      const QString url = item->data(Qt::UserRole).toString();
      if (url.isEmpty()) return;
      load_texture(url, [this](const QImage& texture) {
        const QImage body = skin_body(texture, false);
        if (!body.isNull()) {
          skins_stage_->setPixmap(QPixmap::fromImage(body).scaled(256, 512, Qt::KeepAspectRatio,
                                                                   Qt::FastTransformation));
        }
        const QImage face = skin_face(texture);
        if (!face.isNull()) {
          skins_face_->setPixmap(QPixmap::fromImage(face).scaled(64, 64, Qt::KeepAspectRatio,
                                                                 Qt::FastTransformation));
        }
      });
    });
    history_layout->addWidget(skins_history_);
    skins_history_empty_ = text_label("No skins yet", "hint");
    history_layout->addWidget(skins_history_empty_);
    layout->addWidget(history);
    layout->addStretch(1);
    return page_of(content);
  }

  QWidget* build_settings() {
    auto* content = new QWidget();
    auto* layout = new QVBoxLayout(content);
    layout->setSpacing(14);
    layout->addWidget(text_label("LAUNCHER", "eyebrow"));
    layout->addWidget(text_label("Settings", "title"));
    layout->addWidget(text_label("Every change is applied at once and survives a restart", "sub"));

    // --- Minecraft --------------------------------------------------------
    auto* game = card();
    auto* game_layout = new QVBoxLayout(game);
    game_layout->setContentsMargins(16, 8, 16, 8);
    game_layout->setSpacing(0);
    game_layout->addWidget(text_label("Minecraft", "eyebrow"));

    auto* game_dir_control = new QWidget();
    auto* game_dir_layout = new QVBoxLayout(game_dir_control);
    game_dir_layout->setContentsMargins(0, 0, 0, 0);
    game_dir_layout->setSpacing(4);
    auto* game_dir_row = new QHBoxLayout();
    set_game_dir_ = new QLineEdit();
    set_game_dir_->setReadOnly(true);
    auto* browse = button("Browse");
    QObject::connect(browse, &QPushButton::clicked, this, [this] {
      const QString folder = QFileDialog::getExistingDirectory(this, "Choose the game folder",
                                                               set_game_dir_->text());
      if (folder.isEmpty()) return;
      editing_game_dir_ = false;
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
    auto* game_hint = text_label("Mods, worlds, screenshots and the client's settings live here",
                                 "hint");
    game_dir_layout->addWidget(game_hint);
    game_layout->addWidget(card_row("Game folder", "", game_dir_control));

    auto* java_control = new QWidget();
    auto* java_control_layout = new QVBoxLayout(java_control);
    java_control_layout->setContentsMargins(0, 0, 0, 0);
    java_control_layout->setSpacing(2);
    set_java_ = text_label("Not found", "value");
    java_control_layout->addWidget(set_java_);
    set_java_path_ = text_label("", "path");
    java_control_layout->addWidget(set_java_path_);
    auto* find_java = button("Find again");
    QObject::connect(find_java, &QPushButton::clicked, this, [this] { act("refresh", "{}"); });
    java_control_layout->addWidget(find_java);
    game_layout->addWidget(card_row("Java 8", "Minecraft 1.8.9 runs on Java 8 and on nothing newer",
                                    java_control));
    auto* check_client = button("Check the client files");
    QObject::connect(check_client, &QPushButton::clicked, this, [this] { act("refresh", "{}"); });
    game_layout->addWidget(card_row("Minecraft", "The version and the Forge this launcher prepares",
                                    check_client));
    layout->addWidget(game);

    // --- performance ------------------------------------------------------
    auto* performance = card();
    auto* performance_layout = new QVBoxLayout(performance);
    performance_layout->setContentsMargins(16, 8, 16, 8);
    performance_layout->setSpacing(0);
    performance_layout->addWidget(text_label("Performance", "eyebrow"));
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
    layout->addWidget(performance);

    // --- launch -----------------------------------------------------------
    auto* launch = card();
    auto* launch_layout = new QVBoxLayout(launch);
    launch_layout->setContentsMargins(16, 8, 16, 8);
    launch_layout->setSpacing(0);
    launch_layout->addWidget(text_label("Launch", "eyebrow"));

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
        text_label("Passed to the JVM after the launcher's own; quotes are not interpreted", "hint"));
    launch_layout->addWidget(card_row("JVM arguments", "", jvm_control));
    layout->addWidget(launch);

    // --- interface --------------------------------------------------------
    auto* interface_card = card();
    auto* interface_layout = new QVBoxLayout(interface_card);
    interface_layout->setContentsMargins(16, 8, 16, 8);
    interface_layout->setSpacing(0);
    interface_layout->addWidget(text_label("Interface", "eyebrow"));
    language_combo_ = new QComboBox();
    language_combo_->addItem(QStringLiteral("English (this build)"), "en");
    language_combo_->setToolTip(
        "Russian interface strings are not present in this C++ build; the setting is kept so "
        "a later translation can use the same record");
    QObject::connect(language_combo_, &QComboBox::currentIndexChanged, this, [this](int) {
      act("settings.set",
          "{\"language\":" +
              nebula::json_quote(language_combo_->currentData().toString().toStdString()) + "}");
    });
    interface_layout->addWidget(card_row("Language", "The language of this window", language_combo_));
    animations_ = new QCheckBox("Smooth transitions");
    QObject::connect(animations_, &QCheckBox::toggled, this, [this](bool on) {
      act("settings.set", std::string("{\"animations\":") + (on ? "true" : "false") + "}");
    });
    interface_layout->addWidget(
        card_row("Animations", "Turn them off on a machine that stutters", animations_));
    layout->addWidget(interface_card);

    // --- the launcher -----------------------------------------------------
    auto* launcher = card();
    auto* launcher_layout = new QVBoxLayout(launcher);
    launcher_layout->setContentsMargins(16, 8, 16, 8);
    launcher_layout->setSpacing(0);
    launcher_layout->addWidget(text_label("Launcher", "eyebrow"));
    auto* launcher_control = new QWidget();
    auto* launcher_control_layout = new QVBoxLayout(launcher_control);
    launcher_control_layout->setContentsMargins(0, 0, 0, 0);
    launcher_control_layout->setSpacing(4);
    launcher_version_ = text_label("Launcher 1.0.0", "value");
    launcher_latest_ = text_label("", "hint");
    launcher_hint_ = text_label("", "hint");
    auto* launcher_actions = new QHBoxLayout();
    auto* check_update = button("Check for an update");
    QObject::connect(check_update, &QPushButton::clicked, this,
                     [this] { act("update.check", "{\"component\":\"launcher\"}"); });
    update_launcher_ = button("Update the launcher", true);
    update_launcher_->setVisible(false);
    QObject::connect(update_launcher_, &QPushButton::clicked, this, [this] {
      const JsonValue& update = node("update");
      const JsonValue* info = update.get("launcher");
      if (info == nullptr || !info->is_object()) return;
      const JsonValue* package = info->get("package");
      if (package == nullptr || !package->is_object()) {
        statusBar()->showMessage("the release names no package");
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

    // --- advanced ---------------------------------------------------------
    auto* advanced = card();
    auto* advanced_layout = new QVBoxLayout(advanced);
    advanced_layout->setContentsMargins(16, 8, 16, 8);
    advanced_layout->setSpacing(0);
    advanced_layout->addWidget(text_label("Diagnostics", "eyebrow"));
    auto* log_control = new QWidget();
    auto* log_layout = new QVBoxLayout(log_control);
    log_layout->setContentsMargins(0, 0, 0, 0);
    log_layout->setSpacing(2);
    set_log_file_ = text_label("", "path");
    auto* open_logs = button("Open the log");
    QObject::connect(open_logs, &QPushButton::clicked, this,
                     [this] { act("shell.open", "{\"which\":\"logs\"}"); });
    log_layout->addWidget(set_log_file_);
    log_layout->addWidget(open_logs);
    advanced_layout->addWidget(card_row("Logs", "What the launcher and the game wrote", log_control));
    auto* install_control = new QWidget();
    auto* install_control_layout = new QVBoxLayout(install_control);
    install_control_layout->setContentsMargins(0, 0, 0, 0);
    install_control_layout->setSpacing(2);
    set_platform_ = text_label("", "value");
    set_install_dir_ = text_label("", "path");
    set_integrity_ = text_label("", "hint");
    auto* open_install = button("Open the launcher folder");
    QObject::connect(open_install, &QPushButton::clicked, this,
                     [this] { act("shell.open", "{\"which\":\"install\"}"); });
    install_control_layout->addWidget(set_platform_);
    install_control_layout->addWidget(set_install_dir_);
    install_control_layout->addWidget(set_integrity_);
    install_control_layout->addWidget(open_install);
    advanced_layout->addWidget(card_row("Diagnostics", "For a problem report", install_control));
    skip_integrity_ = new QCheckBox("Start even when a file does not match");
    QObject::connect(skip_integrity_, &QCheckBox::toggled, this, [this](bool on) {
      act("settings.set", std::string("{\"skipIntegrity\":") + (on ? "true" : "false") + "}");
    });
    advanced_layout->addWidget(
        card_row("Start anyway", "Skips the integrity pass for the next launch", skip_integrity_));
    auto* about_control = new QWidget();
    auto* about_layout = new QVBoxLayout(about_control);
    about_layout->setContentsMargins(0, 0, 0, 0);
    about_layout->setSpacing(2);
    about_launcher_ = text_label("1.0.0", "value");
    about_client_ = text_label("", "hint");
    about_game_ = text_label("", "path");
    about_layout->addWidget(about_launcher_);
    about_layout->addWidget(about_client_);
    about_layout->addWidget(about_game_);
    advanced_layout->addWidget(card_row("About", "One mark, one window, one product", about_control));
    layout->addWidget(advanced);

    // --- the account menu is the sidebar's own ---------------------------
    auto* menu = new QWidget();
    menu->setObjectName("card");
    auto* menu_layout = new QVBoxLayout(menu);
    menu_layout->setContentsMargins(16, 8, 16, 8);
    menu_layout->setSpacing(4);
    menu_layout->addWidget(text_label("Account", "eyebrow"));
    menu_sign_in_ = button("Sign in with Microsoft");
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
    account_switch_ = new QComboBox();
    QObject::connect(account_switch_, &QComboBox::activated, this, [this](int index) {
      const QString uuid = account_switch_->itemData(index).toString();
      if (uuid.isEmpty()) return;
      act("account.switch", "{\"uuid\":" + nebula::json_quote(uuid.toStdString()) + "}");
    });
    menu_layout->addWidget(account_switch_);
    menu_layout->addWidget(menu_sign_in_);
    menu_layout->addWidget(menu_refresh_);
    menu_layout->addWidget(menu_sign_out_);
    layout->addWidget(menu);
    layout->addStretch(1);
    return page_of(content);
  }

  Call call_;
  Quit on_quit_;
  QNetworkAccessManager* network_ = nullptr;
  QTimer* timer_ = nullptr;
  QStackedWidget* pages_ = nullptr;
  JsonValue state_;
  QGridLayout* home_grid_ = nullptr;
  QWidget* sidebar_ = nullptr;
  QLabel* brand_label_ = nullptr;
  bool busy_ = false;

  std::vector<QPushButton*> nav_;

  // home
  QLabel* top_face_ = nullptr;
  QLabel* top_account_ = nullptr;
  QLabel* hero_status_copy_ = nullptr;
  QLabel* hero_client_ = nullptr;
  QLabel* hero_status_ = nullptr;
  QLabel* hero_mode_ = nullptr;
  QLabel* hero_dot_ = nullptr;
  QLabel* hero_face_ = nullptr;
  QLabel* hero_account_ = nullptr;
  QLabel* hero_account_detail_ = nullptr;
  QPushButton* hero_sign_in_ = nullptr;
  QPushButton* hero_sign_out_ = nullptr;
  QPushButton* play_ = nullptr;
  QPushButton* cancel_ = nullptr;
  QLabel* launch_hint_ = nullptr;
  QPushButton* mode_forge_ = nullptr;
  QPushButton* mode_optifine_ = nullptr;
  QLabel* home_mode_label_ = nullptr;
  QWidget* progress_card_ = nullptr;
  QLabel* stage_ = nullptr;
  QLabel* percent_label_ = nullptr;
  QProgressBar* bar_ = nullptr;
  QLabel* progress_detail_ = nullptr;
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
  QLabel* skins_preview_hint_ = nullptr;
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

  bool editing_game_dir_ = false;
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
            ",\"qt\":true,\"pages\":5}";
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
    application.setStyleSheet(qt(kStyle));

    auto call = [this](std::string_view command, const std::string& args, std::string& answer) {
      return host().call("Nebula.Core", command, args, answer);
    };
    LauncherWindow window(call, [] {});
    window.show();

    // The window reads the state Core publishes: its own poll is what keeps
    // the bar moving while a preparation runs, and every action refreshes it.
    const std::string state = state_json();
    const auto document = nebula::parse_json(state, nullptr);
    if (document && document->is_object()) window.apply_state(*document);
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
