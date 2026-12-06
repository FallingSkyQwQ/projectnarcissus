// SPDX-License-Identifier: GPL-3.0-only
#ifndef NARCISSUS_QT_INSTANCES_INSTANCE_MODEL_H_
#define NARCISSUS_QT_INSTANCES_INSTANCE_MODEL_H_
#include <QAbstractListModel>
#include <QHash>
#include <QSet>
#include <optional>
#include <vector>

#include "domain/instance.h"
namespace narcissus::qt {
class InstanceModel : public QAbstractListModel {
  Q_OBJECT
  Q_PROPERTY(int count READ count NOTIFY countChanged)
 public:
  enum Role {
    kIdRole = Qt::UserRole + 1,
    kNameRole,
    kVersionRole,
    kDirectoryRole,
    kCreatedAtRole,
    kLaunchableRole
  };
  explicit InstanceModel(QObject* parent = nullptr);
  int count() const;
  int rowCount(const QModelIndex& parent = {}) const override;
  QVariant data(const QModelIndex& index, int role) const override;
  QHash<int, QByteArray> roleNames() const override;
  bool ReplaceEntries(std::vector<domain::InstanceSummary> entries);
  // Owning-thread only. Insert/remove signal row changes; existing rows emit
  // only changed roles, never a model reset. Worker callers must post first.
  bool Upsert(domain::InstanceSummary entry);
  bool Update(domain::InstanceSummary entry);
  bool Remove(const QString& id);
  void SetLaunchable(const QString& id, bool ready);
  bool IsLaunchable(const QString& id) const;
  std::optional<domain::InstanceSummary> Find(const QString& id) const;
 signals:
  void countChanged();

 private:
  bool Valid(const domain::InstanceSummary& entry) const;
  std::vector<domain::InstanceSummary> entries_;
  QHash<QString, int> rows_;
  QSet<QString> launchable_;
};
}  // namespace narcissus::qt
#endif  // NARCISSUS_QT_INSTANCES_INSTANCE_MODEL_H_
