#pragma once


namespace {
QPixmap local_cover() {
    const QString base = qEnvironmentVariable("LOCALAPPDATA");
    if (!base.isEmpty()) {
        const QString preferred = base + "/Nebula/Launcher.png";
        const QString file = QFileInfo::exists(preferred) ? preferred : base + "/Nebula/Backdrop.png";
        if (QFileInfo::exists(file) && QFileInfo(file).size() <= 16777216) {
            QFile input(file);
            if (input.open(QIODevice::ReadOnly)) {
                const QByteArray data = input.read(16777216);
                if (data.size() >= 33 && data.mid(12, 4) == "IHDR") {
                    const auto dimension = [&data](int i) {
                        unsigned value = 0;
                        for (int n = 0; n < 4; ++n) {
                            value = value * 256u + static_cast<unsigned char>(data.at(i+n));
                        }
                        return value;
                    };
                    if (dimension(16) <= 4096 && dimension(20) <= 2160) {
                        QPixmap image;
                        if (image.loadFromData(data, "PNG")) return image;
                    }
                }
            }
        }
    }

#ifdef _WIN32
    static const QPixmap bundled = [] {
        HMODULE module = nullptr;
        QPixmap image;
        if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                               GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               reinterpret_cast<LPCWSTR>(&local_cover), &module)) {
            HRSRC resource = FindResourceW(module, MAKEINTRESOURCEW(101), MAKEINTRESOURCEW(10));
            if (resource) {
                HGLOBAL loaded = LoadResource(module, resource);
                if (loaded) {
                    image.loadFromData(static_cast<const uchar*>(LockResource(loaded)),
                                       SizeofResource(module, resource), "PNG");
                }
            }
        }
        return image;
    }();
    if (!bundled.isNull()) return bundled;
#endif

    // The capture is optional. A release must still have the same useful home
    // surface on a clean PC, so draw a deterministic Nebula scene as a fallback
    // instead of leaving the whole background flat and empty.
    QPixmap fallback(1600, 900);
    fallback.fill(QColor("#081226"));
    QPainter painter(&fallback);
    painter.setRenderHint(QPainter::Antialiasing);
    QLinearGradient sky(0, 0, 1600, 900);
    sky.setColorAt(0, QColor("#172a50"));
    sky.setColorAt(.48, QColor("#101b39"));
    sky.setColorAt(1, QColor("#090c1b"));
    painter.fillRect(fallback.rect(), sky);
    QRadialGradient nebula(QPointF(1200, 240), 560);
    nebula.setColorAt(0, QColor(95, 70, 220, 120));
    nebula.setColorAt(1, Qt::transparent);
    painter.fillRect(fallback.rect(), nebula);
    for (int i = 0; i < 90; ++i) {
        const int x = (i * 97 + 31) % fallback.width();
        const int y = (i * 53 + 19) % 510;
        const int radius = 1 + (i % 3);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(210, 226, 255, 90 + (i % 5) * 25));
        painter.drawEllipse(QPointF(x, y), radius, radius);
    }
    painter.setPen(QPen(QColor(130, 166, 255, 55), 2));
    painter.drawEllipse(QRectF(980, 110, 330, 330));
    painter.drawEllipse(QRectF(1030, 160, 230, 230));
    painter.end();
    return fallback;
}

class HomeSurface final : public QWidget {
 public:
  explicit HomeSurface(const QPixmap& image, bool glass = false) : image_(image), glass_(glass) {
    if (glass_ && !image_.isNull()) {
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
      path.addRoundedRect(box, glass_ ? 0 : 14, glass_ ? 0 : 14);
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
        wash.setColorAt(1, QColor(11, 26, 51, 214));
        p.fillRect(box, wash);
        QRadialGradient light(box.bottomRight(), box.width() * .67);
        light.setColorAt(0, QColor(54, 91, 151, 56));
        light.setColorAt(1, Qt::transparent);
        p.fillRect(box, light);
      } else {
        QLinearGradient shade(box.topLeft(), box.topRight());
        shade.setColorAt(0, QColor(6, 13, 25, 235));
        shade.setColorAt(.56, QColor(9, 15, 24, 114));
        shade.setColorAt(1, Qt::transparent);
        p.fillRect(box, shade);
        QLinearGradient veil(box.topLeft(), box.bottomLeft());
        veil.setColorAt(.40, Qt::transparent);
        veil.setColorAt(1, QColor(7, 12, 20, 227));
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
  HomeShortcut(const QString& title, int column) : QPushButton(title), column_(column) {
    setCursor(Qt::PointingHandCursor);
    setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Expanding);
    setMinimumHeight(58);
    setMaximumHeight(80);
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
    QColor accent(qApp->property("nebulaAccent").toString());
    const int wash = isDown() ? 14 : 20 + int(22 * mix_);
    p.setBrush(QColor(191, 220, 255, wash));
    p.setPen(hasFocus() ? QPen(accent, 1.4) : QPen(Qt::NoPen));
    p.drawRoundedRect(box, 7, 7);
    p.setBrush(Qt::NoBrush);
    p.save();
    const qreal size = width() < 135 ? 20 : 26;
    p.translate(width() < 135 ? 8 : 14, (height() - size) / 2);
    p.scale(size / 24, size / 24);
    p.setPen(QPen(QColor("#b2d6f6"), 1.55, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    if (column_ == 0) {
      for (int y : {3, 14}) {
        p.drawRoundedRect(QRectF(2, y, 20, 7), 2, 2);
        p.drawLine(QPointF(6, y+3.5), QPointF(8, y+3.5));
      }
    } else if (column_ == 1) {
      p.drawPolygon(QPolygonF{{8,3},{10,5},{14,5},{16,3},{22,6},{20,12},{17,11},
                              {17,21},{7,21},{7,11},{4,12},{2,6}});
    } else {
      p.drawPolygon(QPolygonF{{12,2},{22,7},{12,12},{2,7}});
      for (int y : {12, 17}) p.drawPolyline(QPolygonF{{2.,double(y)},{12.,double(y+5)},{22.,double(y)}});
    }
    p.restore();
    QFont label = font();
    label.setPixelSize(width() < 145 ? 13 : 15);
    label.setWeight(QFont::DemiBold);
    p.setFont(label);
    p.setPen(QColor("#edf2f8"));
    const auto area = box.adjusted(width() < 135 ? 34 : 50, 0, width() < 152 ? -4 : -32, 0);
    p.drawText(area, Qt::AlignLeft | Qt::AlignVCenter, p.fontMetrics().elidedText(text(), Qt::ElideRight, int(area.width())));
    if (width() >= 152) {
      p.translate(width() - 21 + 2 * mix_, height() / 2);
      p.setPen(QPen(QColor("#b0c0d3"), 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
      p.drawPolyline(QPolygonF{{-3,-4},{1,0},{-3,4}});
    }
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
  int column_;
  QVariantAnimation* hover_;
  qreal mix_ = 0;
};
}  // namespace
