// SPDX-License-Identifier: GPL-3.0-only
#ifndef NARCISSUS_DOMAIN_TASK_H_
#define NARCISSUS_DOMAIN_TASK_H_

#include <string>

namespace narcissus::domain {

enum class TaskState { kQueued, kRunning, kSucceeded, kFailed, kCanceled };

// No synthetic progress. Future workers own the actual task measurements.
struct TaskSummary {
  std::string id;
  std::string title;
  TaskState state = TaskState::kQueued;
};

}  // namespace narcissus::domain

#endif  // NARCISSUS_DOMAIN_TASK_H_
