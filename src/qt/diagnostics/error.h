// SPDX-License-Identifier: GPL-3.0-only
#ifndef NARCISSUS_QT_DIAGNOSTICS_ERROR_H_
#define NARCISSUS_QT_DIAGNOSTICS_ERROR_H_

#include <QJsonValue>
#include <QMetaType>
#include <QString>
#include <QUrl>

#include "domain/error.h"

namespace narcissus::qt {
// One normalized policy for structured/text redaction and public requests.
QString NormalizeCredentialKey(QString key);
bool CredentialKey(QString key);
QString SanitizedUrl(const QUrl& url);
QString PresentError(const domain::Error& error);
QString RedactText(QString text);
// Generic credential policy and output limits only. Use after a caller has
// canonicalized and replaced its known identities, without decoding again.
QString RedactCanonicalText(QString text);
QJsonValue RedactJson(const QJsonValue& value);
domain::Error SafeError(domain::Error error);
domain::Error MakeError(const char* code, const char* message);
}  // namespace narcissus::qt
Q_DECLARE_METATYPE(narcissus::domain::Error)
#endif  // NARCISSUS_QT_DIAGNOSTICS_ERROR_H_
