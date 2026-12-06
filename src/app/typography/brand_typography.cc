// SPDX-License-Identifier: GPL-3.0-only
#include "app/typography/brand_typography.h"

#include <QCryptographicHash>
#include <QFile>
#include <QFontDatabase>
#include <QGuiApplication>

namespace narcissus::app {

int BrandTypography::LoadFont() {
  if (!qobject_cast<QGuiApplication*>(QCoreApplication::instance())) return -1;
  static const int font_id = [] {
    QFile file(QStringLiteral(":/fonts/NotoSerif.ttf"));
    if (!file.open(QIODevice::ReadOnly)) return -1;
    const QByteArray data = file.readAll();
    if (QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex() !=
        "4d8e6761424656867019081a1a01336f3cb086982682698714054fc33f782713")
      return -1;
    const int id = QFontDatabase::addApplicationFontFromData(data);
    if (id < 0) return -1;
    if (!QFontDatabase::applicationFontFamilies(id).contains("Noto Serif")) {
      QFontDatabase::removeApplicationFont(
          id);  // Only our failed registration.
      return -1;
    }
    return id;
  }();
  return font_id;
}

BrandTypography::BrandTypography(QObject* parent)
    : QObject(parent), ready_(LoadFont() >= 0) {}

QFont BrandTypography::captionFont() const {
  if (!ready_) return {};
  QFont font(QStringLiteral("Noto Serif"));
  font.setStyleName(QStringLiteral("Regular"));
  font.setStyle(QFont::StyleNormal);
  font.setWeight(QFont::Normal);
  font.setStretch(QFont::Unstretched);
  font.setVariableAxis("wght", 400);
  font.setVariableAxis("wdth", 100);
  font.setPixelSize(20);
  return font;
}

}  // namespace narcissus::app
