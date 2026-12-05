// SPDX-License-Identifier: GPL-3.0-only
#ifndef NARCISSUS_QT_JAVA_JAVA_RUNTIME_H_
#define NARCISSUS_QT_JAVA_JAVA_RUNTIME_H_
#include <QAbstractListModel>
#include <QJsonObject>
#include <QTimer>

#include "qt/archive/safe_archive.h"
#include "qt/network/download_service.h"
namespace narcissus::qt {
struct JavaRuntime {
  QString executable, version, architecture, vendor;
  int major = 0;
  bool managed = false;
};
struct JavaProbeResult {
  JavaRuntime runtime;
  domain::Error error;
};
struct JavaAsset {
  QUrl url;
  QByteArray sha256;
  qint64 size = 0;
  int major = 0;
  QString architecture, name;
};
struct JavaAssetResult {
  JavaAsset asset;
  domain::Error error;
};
struct JavaInstallResult {
  JavaRuntime runtime;
  QUrl actual_source;
  QStringList fallback_errors;
  domain::Error error;
};
struct JavaRequirementsResult {
  QMap<QString, int> versions;
  domain::Error error;
};
class JavaRuntimeManager {
 public:
  static JavaProbeResult Probe(const QString& executable, TaskContext& context,
                               int timeout_ms = 4000);
  static QList<JavaRuntime> Discover(const QString& runtimes,
                                     const QString& user_path,
                                     TaskContext& context,
                                     QStringList* errors = nullptr);
  static JavaAssetResult ParseAsset(const QByteArray& json, int major,
                                    const QString& architecture);
  static JavaAssetResult QueryAsset(int major, const QString& architecture,
                                    TaskContext& context,
                                    NetworkCounter& counter,
                                    HttpPolicy policy = {});
  static JavaInstallResult Install(int major, const QString& architecture,
                                   const QString& runtimes,
                                   const QString& cache, TaskContext& context,
                                   NetworkCounter& counter,
                                   HttpPolicy policy = {},
                                   std::shared_ptr<DownloadStatus> status = {});
  static JavaRequirementsResult CurrentRequirements(TaskContext& context,
                                                    NetworkCounter& counter);
};
class JavaModel : public QAbstractListModel {
  Q_OBJECT
 public:
  enum Role {
    ExecutableRole = Qt::UserRole + 1,
    VersionRole,
    MajorRole,
    ArchitectureRole,
    VendorRole,
    ManagedRole
  };
  explicit JavaModel(QObject* parent = nullptr);
  int rowCount(const QModelIndex& parent = {}) const override;
  QVariant data(const QModelIndex& index, int role) const override;
  QHash<int, QByteArray> roleNames() const override;
  void Replace(QList<JavaRuntime> entries);
  QList<JavaRuntime> entries() const;

 private:
  QList<JavaRuntime> entries_;
};
class JavaService : public QObject {
  Q_OBJECT
  Q_PROPERTY(narcissus::qt::JavaModel* model READ model CONSTANT)
  Q_PROPERTY(bool busy READ busy NOTIFY changed)
  Q_PROPERTY(QString selectedPath READ selectedPath NOTIFY changed)
  Q_PROPERTY(QString actualSource READ actualSource NOTIFY changed)
  Q_PROPERTY(QStringList fallbackErrors READ fallbackErrors NOTIFY changed)
  Q_PROPERTY(QString error READ error NOTIFY changed)
  Q_PROPERTY(QString taskId READ taskId NOTIFY changed)
 public:
  JavaService(TaskCoordinator* coordinator, QString profile,
              QObject* parent = nullptr);
  JavaModel* model();
  bool busy() const;
  QString selectedPath() const;
  QString actualSource() const;
  QStringList fallbackErrors() const;
  QString error() const;
  QString taskId() const;
  Q_INVOKABLE QString scan(const QUrl& user_path = {});
  Q_INVOKABLE QString install(int major, const QString& architecture = "x64");
  Q_INVOKABLE QString select(const QString& executable);
 signals:
  void changed();

 private:
  struct Result {
    QList<JavaRuntime> entries;
    QString selected;
    QUrl source;
    QStringList errors;
    std::shared_ptr<DownloadStatus> status = std::make_shared<DownloadStatus>();
  };
  QString Submit(QString title,
                 std::function<domain::Error(TaskContext&, Result&)> job);
  TaskCoordinator* coordinator_;
  QString profile_;
  JavaModel model_;
  QTimer status_timer_;
  QString selected_, source_, task_id_;
  QStringList errors_;
  domain::Error error_;
  std::shared_ptr<Result> pending_;
};
}  // namespace narcissus::qt
#endif  // NARCISSUS_QT_JAVA_JAVA_RUNTIME_H_
