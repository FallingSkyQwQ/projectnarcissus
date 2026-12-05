// SPDX-License-Identifier: GPL-3.0-only
#ifndef NARCISSUS_QT_TASK_MODEL_H_
#define NARCISSUS_QT_TASK_MODEL_H_

#include <QAbstractListModel>
#include <vector>

#include "domain/task.h"

namespace narcissus::qt {

class TaskModel : public QAbstractListModel {
  Q_OBJECT
  Q_PROPERTY(int count READ count NOTIFY countChanged)

 public:
  enum Role { kIdRole = Qt::UserRole + 1, kTitleRole, kStateRole };
  explicit TaskModel(QObject* parent = nullptr);
  int count() const;
  int rowCount(const QModelIndex& parent = {}) const override;
  QVariant data(const QModelIndex& index, int role) const override;
  QHash<int, QByteArray> roleNames() const override;
  bool ReplaceEntries(std::vector<domain::TaskSummary> entries);

 signals:
  void countChanged();

 private:
  std::vector<domain::TaskSummary> entries_;
};

}  // namespace narcissus::qt

#endif  // NARCISSUS_QT_TASK_MODEL_H_
