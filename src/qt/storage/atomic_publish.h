// SPDX-License-Identifier: GPL-3.0-only
#ifndef NARCISSUS_QT_STORAGE_ATOMIC_PUBLISH_H_
#define NARCISSUS_QT_STORAGE_ATOMIC_PUBLISH_H_
#include <QString>
namespace narcissus::qt {
// Native, same-parent rename with no-replace semantics. Unlike QFile::rename,
// this never falls back to copy/delete and cannot expose a partial target.
bool AtomicPublish(const QString& source, const QString& destination);
}  // namespace narcissus::qt
#endif  // NARCISSUS_QT_STORAGE_ATOMIC_PUBLISH_H_
