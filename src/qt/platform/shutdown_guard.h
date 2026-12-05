// SPDX-License-Identifier: GPL-3.0-only
#ifndef NARCISSUS_QT_PLATFORM_SHUTDOWN_GUARD_H_
#define NARCISSUS_QT_PLATFORM_SHUTDOWN_GUARD_H_
#include <atomic>
#include <functional>
#include <memory>
namespace narcissus::qt {
// The registry owns only independently safe controls/leases, never QObjects.
class WorkerLifetime {
 public:
  explicit WorkerLifetime(std::function<void()> cancel);
  void Finish();
  void Cancel();

 private:
  std::function<void()> cancel_;
  std::atomic<bool> finished_{false};
};
std::shared_ptr<WorkerLifetime> TrackProcessWorker(
    std::function<void()> cancel);
class ProcessShutdownGuard {
 public:
  static constexpr int kGraceMs = 1500;
  static constexpr int kTimeoutExitCode = 70;
  ~ProcessShutdownGuard();
  static bool IsStopping();
  static int OutstandingWorkers();
  // Stop admission, request cooperative cancellation and pump acknowledgments
  // while application objects still live. On deadline, terminate ONLY this
  // process before Qt global-pool/application destructors can wait forever.
  static void DrainOrTerminate(
      int grace_ms = kGraceMs,
      std::function<bool()> acknowledgments_drained = {});
};
}  // namespace narcissus::qt
#endif  // NARCISSUS_QT_PLATFORM_SHUTDOWN_GUARD_H_
