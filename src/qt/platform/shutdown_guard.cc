// SPDX-License-Identifier: GPL-3.0-only
#include "qt/platform/shutdown_guard.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QThread>
#include <algorithm>
#include <cstdlib>
#include <mutex>
#include <vector>
#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif
namespace narcissus::qt {
namespace {
struct Registry {
  std::mutex mutex;
  bool stopping = false;
  std::vector<std::shared_ptr<WorkerLifetime>> workers;
};
Registry& Workers() {
  // Process lifetime: never destroy shared state while a worker is still live.
  static auto* registry = new Registry;
  return *registry;
}
[[noreturn]] void TerminateOwnProcess() {
#ifdef Q_OS_WIN
  TerminateProcess(GetCurrentProcess(), ProcessShutdownGuard::kTimeoutExitCode);
  ExitProcess(ProcessShutdownGuard::kTimeoutExitCode);
#else
  std::_Exit(ProcessShutdownGuard::kTimeoutExitCode);
#endif
}
}  // namespace
WorkerLifetime::WorkerLifetime(std::function<void()> cancel)
    : cancel_(std::move(cancel)) {}
void WorkerLifetime::Cancel() { cancel_(); }
void WorkerLifetime::Finish() {
  if (finished_.exchange(true)) return;
  auto& registry = Workers();
  std::lock_guard lock(registry.mutex);
  std::erase_if(registry.workers,
                [this](const auto& worker) { return worker.get() == this; });
}
std::shared_ptr<WorkerLifetime> TrackProcessWorker(
    std::function<void()> cancel) {
  auto& registry = Workers();
  std::lock_guard lock(registry.mutex);
  if (registry.stopping) return {};
  auto worker = std::make_shared<WorkerLifetime>(std::move(cancel));
  registry.workers.push_back(worker);
  return worker;
}
ProcessShutdownGuard::~ProcessShutdownGuard() { DrainOrTerminate(); }
bool ProcessShutdownGuard::IsStopping() {
  auto& registry = Workers();
  std::lock_guard lock(registry.mutex);
  return registry.stopping;
}
int ProcessShutdownGuard::OutstandingWorkers() {
  auto& registry = Workers();
  std::lock_guard lock(registry.mutex);
  return static_cast<int>(registry.workers.size());
}
void ProcessShutdownGuard::DrainOrTerminate(
    int grace_ms, std::function<bool()> acknowledgments_drained) {
  std::vector<std::shared_ptr<WorkerLifetime>> workers;
  {
    auto& registry = Workers();
    std::lock_guard lock(registry.mutex);
    registry.stopping = true;
    workers = registry.workers;
  }
  for (const auto& worker : workers) worker->Cancel();
  workers.clear();
  QElapsedTimer deadline;
  deadline.start();
  grace_ms = std::clamp(grace_ms, 0, 5000);
  for (;;) {
    if (OutstandingWorkers() == 0 &&
        (!acknowledgments_drained || acknowledgments_drained()))
      return;
    if (deadline.elapsed() >= grace_ms) TerminateOwnProcess();
    QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
    QThread::msleep(1);
  }
}
}  // namespace narcissus::qt
