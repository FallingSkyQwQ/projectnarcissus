// SPDX-License-Identifier: GPL-3.0-only
#ifndef NARCISSUS_QT_TASKS_TASK_COORDINATOR_H_
#define NARCISSUS_QT_TASKS_TASK_COORDINATOR_H_

#include <QHash>
#include <QObject>
#include <QTimer>
#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>

#include "qt/storage/repository.h"

namespace narcissus::qt {
struct TaskControl;
class CancellationToken {
 public:
  bool IsCancellationRequested() const;

 private:
  friend class TaskContext;
  explicit CancellationToken(std::shared_ptr<TaskControl> control);
  std::shared_ptr<TaskControl> control_;
};
class TaskContext {
 public:
  explicit TaskContext(std::shared_ptr<TaskControl> control);
  CancellationToken cancellation() const;
  bool DeadlineExceeded() const;
  domain::Error Checkpoint() const;
  // Cumulative measured counters. Returns false for invalid/regressive values
  // or cancellation. No signal, model access or disk write from this method.
  bool ReportProgress(qint64 completed, qint64 total = -1);
  // Minecraft's irreversible publication boundary, not a general late-cancel
  // override. Linearizes against Cancel/Pause/shutdown before AtomicPublish.
  // After success interruption is rejected; owner-finalized installation jobs
  // must still reach jobReady and the SQL/terminal acknowledgment gate.
  domain::Error CommitInstallation();

 private:
  std::shared_ptr<TaskControl> control_;
};
struct TaskOptions {
  int max_runtime_ms = 5 * 60 * 1000;
  // Owner-thread post-job SQL acknowledgment before terminal success.
  bool finalize_on_owner = false;
};
class TaskCoordinator : public QObject {
  Q_OBJECT
 public:
  // Jobs must capture immutable inputs or independently owned shared data, not
  // UI QObjects/repositories. Poll Checkpoint() (cancellation and deadline)
  // before side effects and between bounded work units. Shutdown forcibly exits
  // this process only if an uncooperative job outlives the grace period.
  using Job = std::function<domain::Error(TaskContext&)>;
  explicit TaskCoordinator(AsyncRepository* repository,
                           QObject* parent = nullptr);
  ~TaskCoordinator() override;
  void SetReady(bool ready);
  // Owning-thread API, empty ID and errorOccurred on rejection. Jobs start
  // only after durable queued/running records are acknowledged.
  QString Submit(QString title, Job job, TaskOptions options = {});
  bool Cancel(const QString& task_id);
  // Ends the current bounded attempt at its next checkpoint. Resuming submits
  // a new attempt using the retained owned download checkpoints.
  bool Pause(const QString& task_id);
  bool Finalize(const QString& task_id, domain::Error error = {});
  bool RetryPersistence(const QString& task_id);
  void BeginShutdown();
  bool shutdownReady() const;
 signals:
  void jobReady(QString task_id);
  void taskChanged(narcissus::domain::TaskSummary task);
  // Acknowledged terminal result, or explicit persistence failure. A failed
  // write retains its candidate; a successful retry emits the confirmed result.
  void taskFinished(narcissus::domain::TaskSummary task);
  void taskRejected(QString task_id, narcissus::domain::Error error);
  void errorOccurred(narcissus::domain::Error error);

 private:
  struct Active {
    domain::TaskSummary task;
    std::shared_ptr<TaskControl> control;
    Job job;
    std::optional<domain::TaskSummary> terminal;
    bool persistence_in_flight = false;
    bool finalize_on_owner = false;
    bool awaiting_finalization = false;
    bool finalization_committed = false;
  };
  enum class Phase { kCreate, kRunning, kTerminal };
  struct Pending {
    QString task_id;
    Phase phase;
  };
  void Acknowledge(const QString& request_id, const domain::Error& error);
  void Run(const QString& id);
  void Complete(const QString& id, domain::Error error);
  void SampleProgress();
  void PersistTerminal(const QString& id);
  AsyncRepository* repository_;
  QHash<QString, Active> active_;
  QHash<QString, Pending> pending_;
  QTimer progress_timer_;
  bool ready_ = false;
  bool closing_ = false;
};
}  // namespace narcissus::qt
#endif  // NARCISSUS_QT_TASKS_TASK_COORDINATOR_H_
