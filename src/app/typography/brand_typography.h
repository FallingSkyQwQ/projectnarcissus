// SPDX-License-Identifier: GPL-3.0-only
#ifndef NARCISSUS_APP_TYPOGRAPHY_BRAND_TYPOGRAPHY_H_
#define NARCISSUS_APP_TYPOGRAPHY_BRAND_TYPOGRAPHY_H_

#include <QFont>
#include <QObject>

namespace narcissus::app {

// Local wordmark typography only. Never changes the application's UI font.
class BrandTypography : public QObject {
  Q_OBJECT
  Q_PROPERTY(bool ready READ ready CONSTANT)
  Q_PROPERTY(QFont captionFont READ captionFont CONSTANT)

 public:
  explicit BrandTypography(QObject* parent = nullptr);
  bool ready() const { return ready_; }
  QFont captionFont() const;

  // Registers the byte-verified embedded font once per GUI process. Failure is
  // explicit: startup must not render the wordmark with an arbitrary fallback.
  static int LoadFont();

 private:
  const bool ready_;
};

}  // namespace narcissus::app

#endif  // NARCISSUS_APP_TYPOGRAPHY_BRAND_TYPOGRAPHY_H_
