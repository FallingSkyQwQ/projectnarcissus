// SPDX-License-Identifier: GPL-3.0-only
#ifndef NARCISSUS_QT_ACCOUNTS_PROTOCOL_VALIDATION_H_
#define NARCISSUS_QT_ACCOUNTS_PROTOCOL_VALIDATION_H_
#include <QJsonObject>
#include <QMap>
#include <QUrl>

#include "qt/accounts/account_types.h"
namespace narcissus::qt::accounts {
class AccountTransport;
struct TransportRequest;
}  // namespace narcissus::qt::accounts
namespace narcissus::qt::accounts::internal {
Result<QJsonObject> Exchange(AccountTransport& transport,
                             const TransportRequest& request,
                             const Cancellation& cancellation,
                             const Limits& limits = {});
bool ValidLimits(const Limits& limits);
bool Text(const QString& text, int maximum, bool allow_empty = false);
bool Token(const QString& text, const Limits& limits);
bool Token(const Secret& secret, const Limits& limits);
bool SecretText(const Secret& secret, int maximum);
bool Digits(const QString& text, int maximum = 20);
bool Https(const QUrl& url);
bool ProfileId(const QString& text, QString* canonical);
Result<Profile> ReadProfile(const QJsonObject& object, Stage stage);
Result<QJsonObject> ReadJson(QByteArrayView bytes, Stage stage,
                             const Limits& limits);
Result<QMap<QString, QString>> ReadForm(QByteArrayView bytes,
                                        const Limits& limits);
Secret JsonBody(const QJsonObject& object);
Secret FormBody(const QMap<QString, QString>& fields);
QString TransportText(const Secret& secret);
Result<Expiry> RelativeExpiry(const QJsonValue& value, const QDateTime& now,
                              Stage stage, const Limits& limits);
Result<Expiry> AbsoluteExpiry(const QJsonObject& object, const QDateTime& now,
                              Stage stage, const Limits& limits);
ProviderError MapProviderError(const QString& code);
AccountError ProviderFailure(const QJsonObject& object, Stage stage,
                             int status);
}  // namespace narcissus::qt::accounts::internal
#endif  // NARCISSUS_QT_ACCOUNTS_PROTOCOL_VALIDATION_H_
