// SPDX-License-Identifier: GPL-3.0-only
#ifndef NARCISSUS_QT_STORAGE_REPOSITORY_H_
#define NARCISSUS_QT_STORAGE_REPOSITORY_H_

#include <QObject>
#include <QThread>
#include <memory>
#include <vector>

#include "domain/instance.h"
#include "domain/task.h"
#include "qt/diagnostics/error.h"

namespace narcissus::qt {
struct RepositorySnapshot {
  std::vector<domain::InstanceSummary> instances;
  std::vector<domain::TaskSummary> tasks;
  domain::Error error;
};
QString NewId();
bool ValidInstance(const domain::InstanceSummary& instance);
bool ValidTask(const domain::TaskSummary& task);

class RepositoryWorker;
// All public commands run on the owning (application) thread; SQL exists only
// in the dedicated worker. IDs correlate asynchronous acknowledgments.
class AsyncRepository : public QObject {
  Q_OBJECT
 public:
  static constexpr int kSchemaVersion = 2;
  static constexpr int kApplicationId = 0x4e415243;
  explicit AsyncRepository(QString database_path, QObject* parent = nullptr);
  ~AsyncRepository() override;
  void Start();
  // Retain the profile owner lock through cancellation until each worker exits.
  // Contains no QObject or database connection. Owning-thread access only.
  std::shared_ptr<void> taskOwnerLease() const;
  QString InsertInstances(std::vector<domain::InstanceSummary> instances);
  QString UpdateInstance(domain::InstanceSummary instance);
  QString SaveTask(domain::TaskSummary task, bool insert = false);

 signals:
  void loaded(narcissus::qt::RepositorySnapshot snapshot);
  void finished(QString request_id, narcissus::domain::Error error);
  void instancesSaved(
      std::vector<narcissus::domain::InstanceSummary> instances);

 private:
  QThread* worker_thread_;
  RepositoryWorker* worker_;
  bool started_ = false;
  std::shared_ptr<void> owner_lease_;
};
}  // namespace narcissus::qt
Q_DECLARE_METATYPE(narcissus::qt::RepositorySnapshot)
Q_DECLARE_METATYPE(narcissus::domain::TaskSummary)
Q_DECLARE_METATYPE(std::vector<narcissus::domain::InstanceSummary>)
#endif  // NARCISSUS_QT_STORAGE_REPOSITORY_H_
