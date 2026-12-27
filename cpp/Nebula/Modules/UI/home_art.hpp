#pragma once

// Home artwork is compiled into the UI module. Nothing is fetched at launch.
#ifdef _WIN32
extern "C" IMAGE_DOS_HEADER __ImageBase;
#endif

namespace {
QPixmap home_art(int resource) {
#ifdef _WIN32
  const auto module = reinterpret_cast<HMODULE>(&__ImageBase);
  HRSRC entry = FindResourceW(module, MAKEINTRESOURCEW(resource), MAKEINTRESOURCEW(10));
  if (entry) {
    const auto* bytes = static_cast<const uchar*>(LockResource(LoadResource(module, entry)));
    QPixmap pixmap;
    if (bytes && pixmap.loadFromData(bytes, SizeofResource(module, entry), "PNG")) return pixmap;
  }
#endif
  return {};
}

class HomeSurface final : public QWidget {
 public:
  explicit HomeSurface(const QPixmap& image, bool glass = false) : image_(image), glass_(glass) {
    if (glass_) {
      image_ = image.scaled(22, 14, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    }
  }

 protected:
  void paintEvent(QPaintEvent*) override {
    const qreal dpr = devicePixelRatioF();
    const QSize pixels = size() * dpr;
    if (cache_.size() != pixels || cache_.devicePixelRatio() != dpr) {
      cache_ = QPixmap(pixels);
      cache_.setDevicePixelRatio(dpr);
      cache_.fill(Qt::transparent);
      QPainter p(&cache_);
      p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
      const QRectF box = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
      QPainterPath path;
      path.addRoundedRect(box, glass_ ? 0 : 19, glass_ ? 0 : 19);
      p.setClipPath(path);
      p.fillRect(box, QColor("#0b1125"));
      if (!image_.isNull()) {
        QSizeF crop = box.size();
        crop.scale(image_.size(), Qt::KeepAspectRatio);
        QRectF source(QPointF(), crop);
        source.moveCenter(QRectF(image_.rect()).center());
        p.drawPixmap(box, image_, source);
      }
      if (glass_) {
        QLinearGradient wash(box.topLeft(), box.bottomRight());
        wash.setColorAt(0, QColor(0, 47, 64, 150));
        wash.setColorAt(.46, QColor(7, 10, 28, 235));
        wash.setColorAt(1, QColor(36, 9, 91, 186));
        p.fillRect(box, wash);
        QRadialGradient light(box.bottomRight(), box.width() * .67);
        light.setColorAt(0, QColor(72, 29, 174, 100));
        light.setColorAt(1, Qt::transparent);
        p.fillRect(box, light);
      } else {
        QLinearGradient shade(box.topLeft(), box.topRight());
        shade.setColorAt(0, QColor(6, 13, 38, 165));
        shade.setColorAt(.56, QColor(15, 9, 42, 28));
        shade.setColorAt(1, Qt::transparent);
        p.fillRect(box, shade);
        QLinearGradient veil(box.topLeft(), box.bottomLeft());
        veil.setColorAt(.40, Qt::transparent);
        veil.setColorAt(1, QColor(12, 8, 40, 192));
        p.fillRect(box, veil);
        p.setPen(QColor(223, 230, 255, 58));
        p.drawPath(path);
      }
    }
    QPainter p(this);
    p.drawPixmap(0, 0, cache_);
  }

 private:
  QPixmap image_;
  QPixmap cache_;
  bool glass_;
};

class HomeShortcut final : public QPushButton {
 public:
  HomeShortcut(const QString& title, const QPixmap& sheet, int column) : QPushButton(title) {
    const int slice = sheet.width() / 3;
    image_ = sheet.copy(column * slice + 2, 0, slice - 4, sheet.height());
    setCursor(Qt::PointingHandCursor);
    setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Expanding);
    setMinimumHeight(86);
    setMaximumHeight(185);
    hover_ = new QVariantAnimation(this);
    hover_->setDuration(170);
    hover_->setEasingCurve(QEasingCurve::OutCubic);
    connect(hover_, &QVariantAnimation::valueChanged, this, [this](const QVariant& value) {
      mix_ = value.toReal();
      update();
    });
  }

 protected:
  void enterEvent(QEnterEvent* event) override {
    QPushButton::enterEvent(event);
    transition(1);
  }
  void leaveEvent(QEvent* event) override {
    QPushButton::leaveEvent(event);
    transition(0);
  }
  void paintEvent(QPaintEvent*) override {
    QPainter p(this);
    p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
    const QRectF box = QRectF(rect()).adjusted(1, 1, -1, -1);
    QPainterPath path;
    path.addRoundedRect(box, 14, 14);
    p.setClipPath(path);
    QSizeF crop = box.size();
    crop.scale(image_.size(), Qt::KeepAspectRatio);
    crop *= 1 - .045 * mix_;
    QRectF source(QPointF(), crop);
    source.moveCenter(QPointF(image_.width() * .5, image_.height() * .47));
    p.drawPixmap(box, image_, source);
    QLinearGradient shadow(box.topLeft(), box.bottomLeft());
    shadow.setColorAt(0, QColor(8, 8, 30, isDown() ? 110 : 36 - int(mix_ * 35)));
    shadow.setColorAt(.5, QColor(6, 9, 30, 35));
    shadow.setColorAt(1, QColor(4, 6, 24, 236));
    p.fillRect(box, shadow);
    p.setPen(QPen(hasFocus() ? Qt::white : QColor(235, 238, 255, 62 + int(145 * mix_)), 2));
    p.drawPath(path);
    QFont label = font();
    label.setPixelSize(width() < 145 ? 13 : 15);
    label.setWeight(QFont::DemiBold);
    p.setFont(label);
    p.setPen(Qt::white);
    p.drawText(box.adjusted(13, 0, -6, -11), Qt::AlignLeft | Qt::AlignBottom, text());
  }

 private:
  void transition(qreal end) {
    hover_->stop();
    if (!qApp->property("homeMotion").toBool()) {
      mix_ = end;
      update();
      return;
    }
    hover_->setStartValue(mix_);
    hover_->setEndValue(end);
    hover_->start();
  }
  QPixmap image_;
  QVariantAnimation* hover_;
  qreal mix_ = 0;
};
}  // namespace
