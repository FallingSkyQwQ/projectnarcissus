// SPDX-License-Identifier: GPL-3.0-only
#include "qt/tasks/task_coordinator.h"

#include <QDateTime>
#include <QFutureWatcher>
#include <QtConcurrentRun>
#include <chrono>
#include <utility>

#include "qt/platform/shutdown_guard.h"

namespace narcissus::qt {
struct TaskControl {
  std::shared_ptr<void> owner_lease;
  std::atomic<bool> canceled{false};
  std::atomic<bool> paused{false};
  std::atomic<bool> installation_committed{false};
  std::mutex mutex;
  std::chrono::steady_clock::time_point deadline;
  qint64 completed = 0;
  qint64 total = -1;
};
namespace {
void RequestShutdownCancellation(const std::shared_ptr<TaskControl>& control) {
  std::lock_guard lock(control->mutex);
  if (!control->installation_committed.load(std::memory_order_acquire))
    control->canceled.store(true, std::memory_order_release);
}
}  // namespace
CancellationToken::CancellationToken(std::shared_ptr<TaskControl> control)
    : control_(std::move(control)) {}
bool CancellationToken::IsCancellationRequested() const {
  return !control_->installation_committed.load(std::memory_order_acquire) &&
         (control_->canceled.load(std::memory_order_acquire) ||
          std::chrono::steady_clock::now() >= control_->deadline);
}
TaskContext::TaskContext(std::shared_ptr<TaskControl> control)
    : control_(std::move(control)) {}
CancellationToken TaskContext::cancellation() const {
  return CancellationToken(control_);
}
bool TaskContext::DeadlineExceeded() const {
  return !control_->installation_committed.load(std::memory_order_acquire) &&
         std::chrono::steady_clock::now() >= control_->deadline;
}
domain::Error TaskContext::Checkpoint() const {
  if (control_->installation_committed.load(std::memory_order_acquire))
    return {};
  if (control_->canceled.load(std::memory_order_acquire))
    return MakeError("task.canceled", "The task was canceled.");
  if (control_->paused.load(std::memory_order_acquire))
    return MakeError("task.paused", "The task is paused. Resume to continue.");
  if (DeadlineExceeded())
    return MakeError("task.deadline", "The task exceeded its deadline.");
  return {};
}
domain::Error TaskContext::CommitInstallation() {
  std::lock_guard lock(control_->mutex);
  if (auto error = Checkpoint()) return error;
  control_->installation_committed.store(true, std::memory_order_release);
  return {};
}
bool TaskContext::ReportProgress(qint64 completed, qint64 total) {
  if (cancellation().IsCancellationRequested()) return false;
  std::lock_guard lock(control_->mutex);
  if (completed < control_->completed || total < -1 ||
      (total >= 0 && completed > total))
    return false;
  control_->completed = completed;
  control_->total = total;
  return true;
}
TaskCoordinator::TaskCoordinator(AsyncRepository* repository, QObject* parent)
    : QObject(parent), repository_(repository) {
  qRegisterMetaType<domain::TaskSummary>();
  connect(repository_, &AsyncRepository::finished, this,
          &TaskCoordinator::Acknowledge);
  progress_timer_.setInterval(100);
  connect(&progress_timer_, &QTimer::timeout, this,
          &TaskCoordinator::SampleProgress);
}
TaskCoordinator::~TaskCoordinator() { BeginShutdown(); }
void TaskCoordinator::BeginShutdown() {
  Q_ASSERT(QThread::currentThread() == thread());
  closing_ = true;
  ready_ = false;
  for (auto& active : active_)
    if (!active.awaiting_finalization)
      RequestShutdownCancellation(active.control);
}
bool TaskCoordinator::shutdownReady() const {
  if (!closing_ || !pending_.isEmpty()) return false;
  for (const auto& active : active_)
    if (!active.terminal) return false;
  return true;
}
void TaskCoordinator::SetReady(bool ready) {
  Q_ASSERT(QThread::currentThread() == thread());
  ready_ = ready && !closing_;
}
QString TaskCoordinator::Submit(QString title, Job job, TaskOptions options) {
  Q_ASSERT(QThread::currentThread() == thread());
  title = RedactText(std::move(title));
  if (closing_ || ProcessShutdownGuard::IsStopping() || !ready_ || !job ||
      options.max_runtime_ms <= 0 ||
      options.max_runtime_ms > 24 * 60 * 60 * 1000 ||
      title.trimmed().isEmpty() || title.size() > 256 ||
      title.contains(QChar::Null) || active_.size() >= 64) {
    emit errorOccurred(
        MakeError("task.unavailable", "The task cannot be started."));
    return {};
  }
  const QString id = NewId();
  Active active;
  active.task.id = id.toStdString();
  active.task.title = title.toStdString();
  active.task.created_at = QDateTime::currentMSecsSinceEpoch();
  active.task.updated_at = active.task.created_at;
  active.control = std::make_shared<TaskControl>();
  active.control->owner_lease = repository_->taskOwnerLease();
  active.control->deadline = std::chrono::steady_clock::now() +
                             std::chrono::milliseconds(options.max_runtime_ms);
  active.job = std::move(job);
  active.finalize_on_owner = options.finalize_on_owner;
  const QString request = repository_->SaveTask(active.task, true);
  active_.insert(id, std::move(active));
  pending_.insert(request, {id, Phase::kCreate});
  return id;
}
bool TaskCoordinator::Cancel(const QString& task_id) {
  Q_ASSERT(QThread::currentThread() == thread());
  const auto it = active_.find(task_id);
  if (it == active_.end() || it->terminal || it->awaiting_finalization)
    return false;
  std::lock_guard lock(it->control->mutex);
  if (it->control->installation_committed.load(std::memory_order_acquire))
    return false;
  // Ordinary jobs preserve cancellation-before-Complete semantics. Only an
  // explicitly fenced Minecraft installation rejects a late interruption.
  it->control->canceled.store(true, std::memory_order_release);
  return true;
}
bool TaskCoordinator::Pause(const QString& id) {
  Q_ASSERT(QThread::currentThread() == thread());
  auto it = active_.find(id);
  if (it == active_.end() || it->terminal || it->awaiting_finalization)
    return false;
  std::lock_guard lock(it->control->mutex);
  if (it->control->installation_committed.load(std::memory_order_acquire))
    return false;
  it->control->paused.store(true, std::memory_order_release);
  return true;
}
void TaskCoordinator::Acknowledge(const QString& request_id,
                                  const domain::Error& error) {
  const auto found = pending_.find(request_id);
  if (found == pending_.end()) return;
  const Pending pending = found.value();
  pending_.erase(found);
  auto it = active_.find(pending.task_id);
  if (it == active_.end()) return;
  if (pending.phase == Phase::kTerminal) {
    it->persistence_in_flight = false;
    domain::TaskSummary task;
    if (error) {
      task = *it->terminal;
      task.state = domain::TaskState::kFailed;
      task.error = MakeError("task.persistence",
                             "Could not save the task result. Retry.");
      task.error.context = {{"cause", error.code}, {"taskId", task.id}};
      task.error = SafeError(std::move(task.error));
      task.history_persisted = false;
      task.finalizing = false;
      task.can_retry_persistence = true;
      it->task = task;
      emit errorOccurred(task.error);
    } else {
      task = *it->terminal;
      task.history_persisted = true;
      task.finalizing = false;
      task.can_retry_persistence = false;
      active_.erase(it);
    }
    if (active_.isEmpty()) progress_timer_.stop();
    emit taskChanged(task);
    emit taskFinished(task);
    return;
  }
  if (error) {
    if (pending.phase == Phase::kCreate) {
      active_.erase(it);
      emit taskRejected(pending.task_id, error);
    } else {
      Complete(pending.task_id, error);
    }
    emit errorOccurred(error);
    return;
  }
  it->task.history_persisted = true;
  const auto snapshot = it->task;
  emit taskChanged(snapshot);
  // Direct signal receivers may submit/cancel tasks and rehash active_.
  it = active_.find(pending.task_id);
  if (it == active_.end()) return;
  if (it->control->canceled.load(std::memory_order_acquire)) {
    Complete(pending.task_id, {});
    return;
  }
  if (pending.phase == Phase::kCreate) {
    it->task.state = domain::TaskState::kRunning;
    it->task.updated_at =
        qMax(it->task.created_at, QDateTime::currentMSecsSinceEpoch());
    it->task.history_persisted = false;
    pending_.insert(repository_->SaveTask(it->task),
                    {pending.task_id, Phase::kRunning});
  } else {
    Run(pending.task_id);
  }
}
void TaskCoordinator::Run(const QString& id) {
  auto it = active_.find(id);
  if (it == active_.end()) return;
  if (closing_ || ProcessShutdownGuard::IsStopping()) {
    it->control->canceled.store(true);
    Complete(id, {});
    return;
  }
  progress_timer_.start();
  auto* watcher = new QFutureWatcher<domain::Error>(this);
  connect(watcher, &QFutureWatcher<domain::Error>::finished, this,
          [this, watcher, id] {
            auto result = watcher->result();
            watcher->deleteLater();
            Complete(id, std::move(result));
          });
  auto control = it->control;
  auto job = std::move(it->job);
  auto lifetime =
      TrackProcessWorker([control] { RequestShutdownCancellation(control); });
  if (!lifetime) {
    watcher->deleteLater();
    control->canceled.store(true);
    Complete(id, {});
    return;
  }
  watcher->setFuture(
      QtConcurrent::run([control, lifetime, job = std::move(job)]() mutable {
        struct FinishWorker {
          std::shared_ptr<WorkerLifetime> lifetime;
          ~FinishWorker() { lifetime->Finish(); }
        } finish{lifetime};
        TaskContext context(control);
        if (const auto error = context.Checkpoint()) return error;
        try {
          return SafeError(job(context));
        } catch (...) {
          return MakeError("task.exception", "The task ended unexpectedly.");
        }
      }));
}
void TaskCoordinator::SampleProgress() {
  std::vector<domain::TaskSummary> updates;
  for (auto it = active_.begin(); it != active_.end(); ++it) {
    if (it->terminal || it->task.state != domain::TaskState::kRunning) continue;
    qint64 completed, total;
    {
      std::lock_guard lock(it->control->mutex);
      completed = it->control->completed;
      total = it->control->total;
    }
    if (it->task.completed == completed && it->task.total == total) continue;
    it->task.completed = completed;
    it->task.total = total;
    it->task.updated_at =
        qMax(it->task.updated_at, QDateTime::currentMSecsSinceEpoch());
    it->task.history_persisted = false;
    updates.push_back(it->task);
  }
  // No disk writes; emit outside the iteration to tolerate reentrant slots.
  for (const auto& task : updates) emit taskChanged(task);
}
bool TaskCoordinator::Finalize(const QString& id, domain::Error error) {
  Q_ASSERT(QThread::currentThread() == thread());
  auto it = active_.find(id);
  if (it == active_.end() || !it->awaiting_finalization) return false;
  it->awaiting_finalization = false;
  it->finalize_on_owner = false;
  Complete(id, std::move(error));
  return true;
}
void TaskCoordinator::Complete(const QString& id, domain::Error error) {
  auto it = active_.find(id);
  if (it == active_.end() || it->terminal) return;
  {
    std::lock_guard lock(it->control->mutex);
    it->task.completed = it->control->completed;
    it->task.total = it->control->total;
  }
  const bool installation_committed =
      it->control->installation_committed.load(std::memory_order_acquire);
  if (installation_committed) it->finalization_committed = true;
  if (!error && !installation_committed && it->control->paused.load())
    error = MakeError("task.paused", "The task is paused. Resume to continue.");
  if (!error && it->finalize_on_owner &&
      (installation_committed ||
       (!it->control->canceled.load() && !closing_ &&
        std::chrono::steady_clock::now() < it->control->deadline))) {
    it->awaiting_finalization = true;
    it->finalization_committed = true;
    it->task.finalizing = true;
    const auto snapshot = it->task;
    emit taskChanged(snapshot);
    emit jobReady(id);
    return;
  }
  auto terminal = it->task;
  if (!installation_committed &&
      it->control->canceled.load(std::memory_order_acquire)) {
    terminal.state = domain::TaskState::kCanceled;
    terminal.error = {};
  } else {
    if (!it->finalization_committed &&
        std::chrono::steady_clock::now() >= it->control->deadline)
      error = MakeError("task.deadline", "The task exceeded its deadline.");
    terminal.state =
        error ? domain::TaskState::kFailed : domain::TaskState::kSucceeded;
    terminal.error = SafeError(std::move(error));
  }
  terminal.finished_at =
      qMax(terminal.updated_at, QDateTime::currentMSecsSinceEpoch());
  terminal.updated_at = terminal.finished_at;
  terminal.history_persisted = false;
  terminal.finalizing = false;
  terminal.can_retry_persistence = false;
  it->terminal = terminal;
  it->task.finalizing = true;
  it->task.history_persisted = false;
  it->task.can_retry_persistence = false;
  const auto snapshot = it->task;
  PersistTerminal(id);
  emit taskChanged(snapshot);
}
bool TaskCoordinator::RetryPersistence(const QString& id) {
  Q_ASSERT(QThread::currentThread() == thread());
  const auto it = active_.find(id);
  if (closing_ || !ready_ || it == active_.end() || !it->terminal ||
      it->persistence_in_flight || !it->task.can_retry_persistence)
    return false;
  it->task.finalizing = true;
  it->task.can_retry_persistence = false;
  const auto snapshot = it->task;
  PersistTerminal(id);
  emit taskChanged(snapshot);
  return true;
}
void TaskCoordinator::PersistTerminal(const QString& id) {
  auto it = active_.find(id);
  if (it == active_.end() || !it->terminal || it->persistence_in_flight) return;
  it->persistence_in_flight = true;
  pending_.insert(repository_->SaveTask(*it->terminal), {id, Phase::kTerminal});
}
}  // namespace narcissus::qt
