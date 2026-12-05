// SPDX-License-Identifier: GPL-3.0-only
#ifndef NARCISSUS_QT_TASKS_TASK_MODEL_H_
#define NARCISSUS_QT_TASKS_TASK_MODEL_H_
#include <QAbstractListModel>
#include <QHash>
#include <optional>
#include <vector>

#include "domain/task.h"
namespace narcissus::qt {
class TaskModel : public QAbstractListModel {
  Q_OBJECT
  Q_PROPERTY(int count READ count NOTIFY countChanged)
 public:
  enum Role {
    kIdRole = Qt::UserRole + 1,
    kTitleRole,
    kStateRole,
    kCompletedRole,
    kTotalRole,
    kProgressKnownRole,
    kErrorCodeRole,
    kErrorMessageRole,
    kCreatedAtRole,
    kFinishedAtRole,
    kHistoryPersistedRole,
    kFinalizingRole,
    kCanRetryPersistenceRole
  };
  explicit TaskModel(QObject* parent = nullptr);
  int count() const;
  int rowCount(const QModelIndex& parent = {}) const override;
  QVariant data(const QModelIndex& index, int role) const override;
  QHash<int, QByteArray> roleNames() const override;
  void RetranslateErrors();
  bool ReplaceEntries(std::vector<domain::TaskSummary> entries);
  // Owning-thread only. Insert/remove signal row changes; existing rows emit
  // only changed roles, never a model reset. Worker callers must post first.
  bool Upsert(domain::TaskSummary entry);
  bool Update(domain::TaskSummary entry);
  bool Remove(const QString& id);
  std::optional<domain::TaskSummary> Find(const QString& id) const;
 signals:
  void countChanged();

 private:
  bool Valid(const domain::TaskSummary& entry) const;
  std::vector<domain::TaskSummary> entries_;
  QHash<QString, int> rows_;
};
}  // namespace narcissus::qt
#endif  // NARCISSUS_QT_TASKS_TASK_MODEL_H_
