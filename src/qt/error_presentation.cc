// SPDX-License-Identifier: GPL-3.0-only
#include <QCoreApplication>

#include "qt/error.h"
namespace narcissus::qt {
QString PresentError(const domain::Error& input) {
  const auto error = SafeError(input);
  if (!error) return {};
  struct Message {
    const char* code;
    const char* source;
  };
  // Only explicitly registered stable codes are translated. Sanitized unknown
  // messages remain unchanged, never treated as dynamic translation keys.
  static constexpr Message messages[] = {
      {"operation.failed",
       QT_TRANSLATE_NOOP("ErrorMessages", "The operation failed.")},
      {"storage.sql",
       QT_TRANSLATE_NOOP("ErrorMessages",
                         "Could not complete the database operation.")},
      {"storage.newer_schema",
       QT_TRANSLATE_NOOP("ErrorMessages",
                         "This profile requires a newer launcher.")},
      {"storage.schema",
       QT_TRANSLATE_NOOP("ErrorMessages",
                         "The database schema is unsupported.")},
      {"storage.invalid",
       QT_TRANSLATE_NOOP("ErrorMessages",
                         "The profile contains invalid records.")},
      {"storage.started",
       QT_TRANSLATE_NOOP("ErrorMessages", "The database is already open.")},
      {"storage.path",
       QT_TRANSLATE_NOOP("ErrorMessages", "The database path is unsafe.")},
      {"storage.busy",
       QT_TRANSLATE_NOOP("ErrorMessages", "The profile database is in use.")},
      {"storage.unavailable",
       QT_TRANSLATE_NOOP("ErrorMessages",
                         "The profile database is unavailable.")},
      {"profile.options",
       QT_TRANSLATE_NOOP("ErrorMessages", "Choose one profile mode.")},
      {"profile.path",
       QT_TRANSLATE_NOOP(
           "ErrorMessages",
           "The profile path must be an absolute local directory.")},
      {"profile.link",
       QT_TRANSLATE_NOOP("ErrorMessages",
                         "Profile entries cannot be links or junctions.")},
      {"profile.unsupported",
       QT_TRANSLATE_NOOP("ErrorMessages",
                         "The existing preferences cannot be read safely.")},
      {"instance.invalid",
       QT_TRANSLATE_NOOP("ErrorMessages", "Invalid instance metadata.")},
      {"instance.conflict",
       QT_TRANSLATE_NOOP(
           "ErrorMessages",
           "Instance metadata conflicts with the stored record.")},
      {"task.invalid",
       QT_TRANSLATE_NOOP("ErrorMessages", "Invalid task history record.")},
      {"task.missing",
       QT_TRANSLATE_NOOP("ErrorMessages", "Task history was not found.")},
      {"task.transition",
       QT_TRANSLATE_NOOP("ErrorMessages", "Invalid task state transition.")},
      {"task.conflict",
       QT_TRANSLATE_NOOP("ErrorMessages",
                         "Task history conflicts with the stored record.")},
      {"task.unavailable",
       QT_TRANSLATE_NOOP("ErrorMessages", "The task cannot be started.")},
      {"task.exception",
       QT_TRANSLATE_NOOP("ErrorMessages", "The task ended unexpectedly.")},
      {"task.interrupted",
       QT_TRANSLATE_NOOP("ErrorMessages",
                         "The previous session ended before completion.")},
      {"task.persistence",
       QT_TRANSLATE_NOOP("ErrorMessages",
                         "Could not save the task result. Retry.")},
      {"task.deadline",
       QT_TRANSLATE_NOOP("ErrorMessages", "The task exceeded its deadline.")},
      {"task.canceled",
       QT_TRANSLATE_NOOP("ErrorMessages", "The task was canceled.")},
      {"log.write",
       QT_TRANSLATE_NOOP("ErrorMessages", "Local logging is unavailable.")}};
  for (const auto& message : messages) {
    if (error.code == message.code)
      return QCoreApplication::translate("ErrorMessages", message.source);
  }
  return QString::fromStdString(error.message);
}
}  // namespace narcissus::qt
