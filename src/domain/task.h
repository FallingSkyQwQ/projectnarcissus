// SPDX-License-Identifier: GPL-3.0-only
#ifndef NARCISSUS_DOMAIN_TASK_H_
#define NARCISSUS_DOMAIN_TASK_H_

#include <cstdint>
#include <string>

#include "domain/error.h"

namespace narcissus::domain {
enum class TaskState {
  kQueued,
  kRunning,
  kSucceeded,
  kFailed,
  kCanceled,
  kInterrupted
};
inline bool IsTerminal(TaskState state) {
  return state == TaskState::kSucceeded || state == TaskState::kFailed ||
         state == TaskState::kCanceled || state == TaskState::kInterrupted;
}
struct TaskSummary {
  std::string id;
  std::string title;
  TaskState state = TaskState::kQueued;
  std::int64_t completed = 0;
  std::int64_t total = -1;  // Unknown, not a fabricated percentage.
  std::int64_t created_at = 0;
  std::int64_t updated_at = 0;
  std::int64_t finished_at = 0;
  Error error = {};
  bool history_persisted = false;
  bool finalizing = false;
  bool can_retry_persistence = false;
  bool operator==(const TaskSummary&) const = default;
};
}  // namespace narcissus::domain
#endif  // NARCISSUS_DOMAIN_TASK_H_
