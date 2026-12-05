// SPDX-License-Identifier: GPL-3.0-only
#ifndef NARCISSUS_QT_ARCHIVE_SAFE_ARCHIVE_H_
#define NARCISSUS_QT_ARCHIVE_SAFE_ARCHIVE_H_
#include "qt/tasks/task_coordinator.h"
namespace narcissus::qt {
struct ArchiveBudget {
  qint64 max_archive_bytes = 512LL * 1024 * 1024;
  // Complete decoded tar stream, including headers, metadata and padding;
  // for ZIP, the aggregate extracted payload.
  qint64 max_total_bytes = 2LL * 1024 * 1024 * 1024;
  qint64 max_file_bytes = 512LL * 1024 * 1024;
  int max_entries = 20000;
  int max_depth = 24;
  int max_expansion_ratio = 200;
};
struct ArchiveResult {
  QString staging;
  domain::Error error;
};
class SafeArchive {
 public:
  // Returns a new, owned directory only after full validation. On any error
  // nothing is published. The caller probes/validates content before Publish.
  static ArchiveResult Extract(const QString& archive, const QString& parent,
                               TaskContext& context, ArchiveBudget budget = {});
  static domain::Error Publish(const QString& staging,
                               const QString& destination,
                               TaskContext& context);
  static bool Discard(const QString& staging);
  static bool SafeEntryName(const QString& name);
};
}  // namespace narcissus::qt
#endif  // NARCISSUS_QT_ARCHIVE_SAFE_ARCHIVE_H_
