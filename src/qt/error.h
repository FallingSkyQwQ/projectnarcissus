// SPDX-License-Identifier: GPL-3.0-only
#ifndef NARCISSUS_QT_ERROR_H_
#define NARCISSUS_QT_ERROR_H_

#include <QJsonValue>
#include <QMetaType>
#include <QString>

#include "domain/error.h"

namespace narcissus::qt {
QString PresentError(const domain::Error& error);
QString RedactText(QString text);
QJsonValue RedactJson(const QJsonValue& value);
domain::Error SafeError(domain::Error error);
domain::Error MakeError(const char* code, const char* message);
}  // namespace narcissus::qt
Q_DECLARE_METATYPE(narcissus::domain::Error)
#endif  // NARCISSUS_QT_ERROR_H_
