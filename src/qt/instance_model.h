// SPDX-License-Identifier: GPL-3.0-only
#ifndef NARCISSUS_QT_INSTANCE_MODEL_H_
#define NARCISSUS_QT_INSTANCE_MODEL_H_

#include <QAbstractListModel>
#include <vector>

#include "domain/instance.h"

namespace narcissus::qt {

class InstanceModel : public QAbstractListModel {
  Q_OBJECT
  Q_PROPERTY(int count READ count NOTIFY countChanged)

 public:
  enum Role { kIdRole = Qt::UserRole + 1, kNameRole, kVersionRole };
  explicit InstanceModel(QObject* parent = nullptr);
  int count() const;
  int rowCount(const QModelIndex& parent = {}) const override;
  QVariant data(const QModelIndex& index, int role) const override;
  QHash<int, QByteArray> roleNames() const override;
  bool ReplaceEntries(std::vector<domain::InstanceSummary> entries);

 signals:
  void countChanged();

 private:
  std::vector<domain::InstanceSummary> entries_;
};

}  // namespace narcissus::qt

#endif  // NARCISSUS_QT_INSTANCE_MODEL_H_
