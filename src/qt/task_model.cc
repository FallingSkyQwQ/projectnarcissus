// SPDX-License-Identifier: GPL-3.0-only
#include "qt/task_model.h"

#include <QSet>
#include <QString>
#include <limits>
#include <utility>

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
  if (!index.isValid() || index.column() != 0 || index.row() < 0 ||
      index.row() >= count()) {
    return {};
  }
  const auto& entry = entries_[index.row()];
  switch (role) {
    case Qt::DisplayRole:
    case kTitleRole:
      return QString::fromStdString(entry.title);
    case kIdRole:
      return QString::fromStdString(entry.id);
    case kStateRole:
      return StateKey(entry.state);
    default:
      return {};
  }
}
QHash<int, QByteArray> TaskModel::roleNames() const {
  return {
      {kIdRole, "taskId"}, {kTitleRole, "title"}, {kStateRole, "taskState"}};
}
bool TaskModel::ReplaceEntries(std::vector<domain::TaskSummary> entries) {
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
