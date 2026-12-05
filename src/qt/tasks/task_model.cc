// SPDX-License-Identifier: GPL-3.0-only
#include "qt/tasks/task_model.h"

#include <QSet>
#include <QThread>
#include <limits>
#include <utility>

#include "qt/diagnostics/error.h"
namespace narcissus::qt {
namespace {
QString StateKey(domain::TaskState state) {
  switch (state) {
    case domain::TaskState::kQueued:
      return "queued";
    case domain::TaskState::kRunning:
      return "running";
    case domain::TaskState::kSucceeded:
      return "succeeded";
    case domain::TaskState::kFailed:
      return "failed";
    case domain::TaskState::kCanceled:
      return "canceled";
    case domain::TaskState::kInterrupted:
      return "interrupted";
  }
  return {};
}
}  // namespace

TaskModel::TaskModel(QObject* parent) : QAbstractListModel(parent) {}
int TaskModel::count() const { return static_cast<int>(entries_.size()); }
int TaskModel::rowCount(const QModelIndex& parent) const {
  return parent.isValid() ? 0 : count();
}
QVariant TaskModel::data(const QModelIndex& index, int role) const {
  if (!index.isValid() || index.model() != this || index.column() != 0 ||
      index.row() < 0 || index.row() >= count())
    return {};
  const auto& entry = entries_[index.row()];
  switch (role) {
    case kIdRole:
      return QString::fromStdString(entry.id);
    case Qt::DisplayRole:
    case kTitleRole:
      return QString::fromStdString(entry.title);
    case kStateRole:
      return StateKey(entry.state);
    case kCompletedRole:
      return QVariant::fromValue(static_cast<qint64>(entry.completed));
    case kTotalRole:
      return QVariant::fromValue(static_cast<qint64>(entry.total));
    case kProgressKnownRole:
      return entry.total >= 0;
    case kErrorCodeRole:
      return QString::fromStdString(entry.error.code);
    case kErrorMessageRole:
      return PresentError(entry.error);
    case kCreatedAtRole:
      return QVariant::fromValue(static_cast<qint64>(entry.created_at));
    case kFinishedAtRole:
      return QVariant::fromValue(static_cast<qint64>(entry.finished_at));
    case kFinalizingRole:
      return entry.finalizing;
    case kCanRetryPersistenceRole:
      return entry.can_retry_persistence;
    case kHistoryPersistedRole:
      return entry.history_persisted;
    default:
      return {};
  }
}
QHash<int, QByteArray> TaskModel::roleNames() const {
  return {{kIdRole, "taskId"},
          {kTitleRole, "title"},
          {kStateRole, "taskState"},
          {kCompletedRole, "completed"},
          {kTotalRole, "total"},
          {kProgressKnownRole, "progressKnown"},
          {kErrorCodeRole, "errorCode"},
          {kErrorMessageRole, "errorMessage"},
          {kCreatedAtRole, "createdAt"},
          {kFinishedAtRole, "finishedAt"},
          {kHistoryPersistedRole, "historyPersisted"},
          {kFinalizingRole, "finalizing"},
          {kCanRetryPersistenceRole, "canRetryPersistence"}};
}
bool TaskModel::Valid(const domain::TaskSummary& entry) const {
  if (entry.id.empty() || entry.id.size() > 128 ||
      entry.id.find('\0') != std::string::npos)
    return false;
  if (entry.completed < 0 || entry.total < -1 ||
      (entry.total >= 0 && entry.completed > entry.total) ||
      static_cast<int>(entry.state) < 0 || static_cast<int>(entry.state) > 5)
    return false;
  return true;
}
bool TaskModel::ReplaceEntries(std::vector<domain::TaskSummary> entries) {
  if (QThread::currentThread() != thread() ||
      entries.size() > static_cast<size_t>(std::numeric_limits<int>::max()))
    return false;
  QHash<QString, int> rows;
  for (auto& entry : entries) {
    const QString id = QString::fromStdString(entry.id);
    if (!Valid(entry) || rows.contains(id)) return false;
    entry.error = SafeError(std::move(entry.error));
    rows.insert(id, static_cast<int>(rows.size()));
  }
  const bool changed_count = entries.size() != entries_.size();
  beginResetModel();
  entries_ = std::move(entries);
  rows_ = std::move(rows);
  endResetModel();
  if (changed_count) emit countChanged();
  return true;
}
bool TaskModel::Upsert(domain::TaskSummary entry) {
  if (QThread::currentThread() != thread() || !Valid(entry)) return false;
  entry.error = SafeError(std::move(entry.error));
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
bool TaskModel::Update(domain::TaskSummary entry) {
  if (QThread::currentThread() != thread() || !Valid(entry)) return false;
  entry.error = SafeError(std::move(entry.error));
  const auto it = rows_.constFind(QString::fromStdString(entry.id));
  if (it == rows_.cend()) return false;
  const int row = it.value();
  if (entries_[row] == entry) return true;
  QList<int> changed;
  const auto& old = entries_[row];
  if (old.id != entry.id) changed.append(kIdRole);
  if (old.title != entry.title) changed.append(kTitleRole);
  if (old.state != entry.state) changed.append(kStateRole);
  if (old.completed != entry.completed) changed.append(kCompletedRole);
  if (old.total != entry.total) changed.append(kTotalRole);
  if (old.error.code != entry.error.code) changed.append(kErrorCodeRole);
  if (old.error.code != entry.error.code ||
      old.error.message != entry.error.message)
    changed.append(kErrorMessageRole);
  if (old.created_at != entry.created_at) changed.append(kCreatedAtRole);
  if (old.finished_at != entry.finished_at) changed.append(kFinishedAtRole);
  if (old.finalizing != entry.finalizing) changed.append(kFinalizingRole);
  if (old.can_retry_persistence != entry.can_retry_persistence)
    changed.append(kCanRetryPersistenceRole);
  if (old.history_persisted != entry.history_persisted)
    changed.append(kHistoryPersistedRole);
  if ((old.total >= 0) != (entry.total >= 0))
    changed.append(kProgressKnownRole);
  entries_[row] = std::move(entry);
  if (changed.contains(kTitleRole)) changed.append(Qt::DisplayRole);
  if (!changed.isEmpty()) emit dataChanged(index(row), index(row), changed);
  return true;
}
void TaskModel::RetranslateErrors() {
  if (QThread::currentThread() != thread()) return;
  if (count() > 0)
    emit dataChanged(index(0), index(count() - 1), {kErrorMessageRole});
}
bool TaskModel::Remove(const QString& id) {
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
std::optional<domain::TaskSummary> TaskModel::Find(const QString& id) const {
  if (QThread::currentThread() != thread()) return std::nullopt;
  const auto it = rows_.constFind(id);
  return it == rows_.cend() ? std::nullopt
                            : std::optional(entries_[it.value()]);
}
}  // namespace narcissus::qt
