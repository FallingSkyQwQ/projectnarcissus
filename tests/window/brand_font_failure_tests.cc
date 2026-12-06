// SPDX-License-Identifier: GPL-3.0-only
#include <QFile>
#include <QGuiApplication>

#include "app/typography/brand_typography.h"
#include "qt/platform/desktop_test_policy.h"

int main(int argc, char* argv[]) {
  if (!narcissus::qt::PrepareGuiTest(argc, argv)) return 64;
  QGuiApplication application(argc, argv);
  if (QFile::exists(":/fonts/NotoSerif.ttf")) return 1;
  if (narcissus::app::BrandTypography::LoadFont() >= 0) return 1;
  narcissus::app::BrandTypography typography;
  return typography.ready() ? 1 : 0;
}
