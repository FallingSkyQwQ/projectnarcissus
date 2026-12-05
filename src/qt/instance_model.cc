// SPDX-License-Identifier: GPL-3.0-only
#include "qt/instance_model.h"

#include <QSet>
#include <QString>
#include <limits>
#include <utility>

namespace narcissus::qt {

InstanceModel::InstanceModel(QObject* parent) : QAbstractListModel(parent) {}
int InstanceModel::count() const { return static_cast<int>(entries_.size()); }
int InstanceModel::rowCount(const QModelIndex& parent) const {
  return parent.isValid() ? 0 : count();
}
QVariant InstanceModel::data(const QModelIndex& index, int role) const {
  if (!index.isValid() || index.column() != 0 || index.row() < 0 ||
      index.row() >= count()) {
    return {};
  }
  const auto& entry = entries_[index.row()];
  switch (role) {
    case Qt::DisplayRole:
    case kNameRole:
      return QString::fromStdString(entry.name);
    case kIdRole:
      return QString::fromStdString(entry.id);
    case kVersionRole:
      return QString::fromStdString(entry.version);
    default:
      return {};
  }
}
QHash<int, QByteArray> InstanceModel::roleNames() const {
  return {
      {kIdRole, "instanceId"}, {kNameRole, "name"}, {kVersionRole, "version"}};
}
bool InstanceModel::ReplaceEntries(
    std::vector<domain::InstanceSummary> entries) {
  if (entries.size() > static_cast<size_t>(std::numeric_limits<int>::max())) {
    return false;
  }
  QSet<QString> ids;
  for (const auto& entry : entries) {
    const auto id = QString::fromStdString(entry.id);
    if (id.isEmpty() || ids.contains(id)) return false;
    ids.insert(id);
  }
  beginResetModel();
  entries_ = std::move(entries);
  endResetModel();
  emit countChanged();
  return true;
}

}  // namespace narcissus::qt
