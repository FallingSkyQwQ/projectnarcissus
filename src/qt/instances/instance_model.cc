// SPDX-License-Identifier: GPL-3.0-only
#include "qt/instances/instance_model.h"

#include <QSet>
#include <QThread>
#include <limits>
#include <utility>

#include "qt/diagnostics/error.h"
namespace narcissus::qt {

InstanceModel::InstanceModel(QObject* parent) : QAbstractListModel(parent) {}
int InstanceModel::count() const { return static_cast<int>(entries_.size()); }
int InstanceModel::rowCount(const QModelIndex& parent) const {
  return parent.isValid() ? 0 : count();
}
QVariant InstanceModel::data(const QModelIndex& index, int role) const {
  if (!index.isValid() || index.model() != this || index.column() != 0 ||
      index.row() < 0 || index.row() >= count())
    return {};
  const auto& entry = entries_[index.row()];
  switch (role) {
    case kIdRole:
      return QString::fromStdString(entry.id);
    case Qt::DisplayRole:
    case kNameRole:
      return QString::fromStdString(entry.name);
    case kVersionRole:
      return QString::fromStdString(entry.version);
    case kDirectoryRole:
      return QString::fromStdString(entry.directory);
    case kLaunchableRole:
      return launchable_.contains(QString::fromStdString(entry.id));
    case kCreatedAtRole:
      return QVariant::fromValue(static_cast<qint64>(entry.created_at));
    default:
      return {};
  }
}
QHash<int, QByteArray> InstanceModel::roleNames() const {
  return {{kIdRole, "instanceId"},       {kNameRole, "name"},
          {kVersionRole, "version"},     {kDirectoryRole, "directory"},
          {kCreatedAtRole, "createdAt"}, {kLaunchableRole, "launchable"}};
}
bool InstanceModel::Valid(const domain::InstanceSummary& entry) const {
  if (entry.id.empty() || entry.id.size() > 128 ||
      entry.id.find('\0') != std::string::npos)
    return false;
  return true;
}
bool InstanceModel::ReplaceEntries(
    std::vector<domain::InstanceSummary> entries) {
  if (QThread::currentThread() != thread() ||
      entries.size() > static_cast<size_t>(std::numeric_limits<int>::max()))
    return false;
  QHash<QString, int> rows;
  for (auto& entry : entries) {
    const QString id = QString::fromStdString(entry.id);
    if (!Valid(entry) || rows.contains(id)) return false;

    rows.insert(id, static_cast<int>(rows.size()));
  }
  const bool changed_count = entries.size() != entries_.size();
  beginResetModel();
  launchable_.clear();
  entries_ = std::move(entries);
  rows_ = std::move(rows);
  endResetModel();
  if (changed_count) emit countChanged();
  return true;
}
bool InstanceModel::Upsert(domain::InstanceSummary entry) {
  if (QThread::currentThread() != thread() || !Valid(entry)) return false;
  const QString id = QString::fromStdString(entry.id);
  if (rows_.contains(id)) return Update(std::move(entry));
  if (count() == std::numeric_limits<int>::max()) return false;
  const int row = count();
  beginInsertRows({}, row, row);
  entries_.push_back(std::move(entry));
  rows_.insert(id, row);
  endInsertRows();
  emit countChanged();
  return true;
}
bool InstanceModel::Update(domain::InstanceSummary entry) {
  if (QThread::currentThread() != thread() || !Valid(entry)) return false;
  const auto it = rows_.constFind(QString::fromStdString(entry.id));
  if (it == rows_.cend()) return false;
  const int row = it.value();
  if (entries_[row] == entry) return true;
  QList<int> changed;
  const auto& old = entries_[row];
  if (old.id != entry.id) changed.append(kIdRole);
  if (old.name != entry.name) changed.append(kNameRole);
  if (old.version != entry.version) changed.append(kVersionRole);
  if (old.directory != entry.directory) changed.append(kDirectoryRole);
  if (old.created_at != entry.created_at) changed.append(kCreatedAtRole);
  entries_[row] = std::move(entry);
  if (changed.contains(kNameRole)) changed.append(Qt::DisplayRole);
  if (!changed.isEmpty()) emit dataChanged(index(row), index(row), changed);
  return true;
}
bool InstanceModel::Remove(const QString& id) {
  if (QThread::currentThread() != thread()) return false;
  const auto it = rows_.constFind(id);
  if (it == rows_.cend()) return false;
  const int row = it.value();
  beginRemoveRows({}, row, row);
  entries_.erase(entries_.begin() + row);
  rows_.remove(id);
  for (int i = row; i < count(); ++i)
    rows_[QString::fromStdString(entries_[i].id)] = i;
  endRemoveRows();
  emit countChanged();
  return true;
}
std::optional<domain::InstanceSummary> InstanceModel::Find(
    const QString& id) const {
  if (QThread::currentThread() != thread()) return std::nullopt;
  const auto it = rows_.constFind(id);
  return it == rows_.cend() ? std::nullopt
                            : std::optional(entries_[it.value()]);
}
void InstanceModel::SetLaunchable(const QString& id, bool ready) {
  Q_ASSERT(QThread::currentThread() == thread());
  if (!rows_.contains(id) || launchable_.contains(id) == ready) return;
  if (ready)
    launchable_.insert(id);
  else
    launchable_.remove(id);
  const auto row = index(rows_.value(id));
  emit dataChanged(row, row, {kLaunchableRole});
}
bool InstanceModel::IsLaunchable(const QString& id) const {
  return rows_.contains(id) && launchable_.contains(id);
}
}  // namespace narcissus::qt
