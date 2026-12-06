// SPDX-License-Identifier: GPL-3.0-only
#include "qt/java/java_runtime.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLockFile>
#include <QProcess>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QStandardPaths>
#include <QThread>
#include <QTimer>

#include "qt/diagnostics/error.h"
#include "qt/platform/helper_console.h"
#include "qt/storage/profile_paths.h"
namespace narcissus::qt {
namespace {
bool WorkerThread() {
  return QThread::currentThread() != QCoreApplication::instance()->thread();
}
QFileInfoList BoundedDirectories(const QString& path, int limit) {
  QFileInfoList result;
  if (!IsSafeStoragePath(path)) return result;
  QDirIterator iterator(path,
                        QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks);
  while (iterator.hasNext() && result.size() < limit) {
    iterator.next();
    if (IsSafeStoragePath(iterator.filePath()))
      result.append(iterator.fileInfo());
  }
  return result;
}
QString ExecutablePath(QString path) {
  if (QFileInfo(path).isDir()) {
#ifdef Q_OS_WIN
    path = QDir(path).filePath("bin/java.exe");
#else
    path = QDir(path).filePath("bin/java");
#endif
  }
  return QDir::cleanPath(path);
}
QString Property(const QString& output, const QString& key) {
  const auto m =
      QRegularExpression("(?:^|\\n)\\s*" + QRegularExpression::escape(key) +
                         "\\s*=\\s*([^\\r\\n]+)")
          .match(output);
  return m.captured(1).trimmed();
}
domain::Error PersistSelection(const QString& profile, QString* selected,
                               const QString& write = {}) {
  const QString file_path = QDir(profile).filePath("java-selection.json"),
                lock_path = file_path + ".lock";
  if (!IsSafeStoragePath(file_path) || !IsSafeStoragePath(lock_path))
    return MakeError("java.path", "Unsafe Java selection path.");
  QLockFile lock(lock_path);
  lock.setStaleLockTime(0);
  if (!lock.tryLock(0))
    return MakeError("java.busy", "Java preferences are in use.");
  if (QFileInfo::exists(file_path)) {
    QFile previous(file_path);
    if (!previous.open(QIODevice::ReadOnly) || previous.size() > 32768 ||
        QJsonDocument::fromJson(previous.readAll())
                .object()
                .value("schema")
                .toInt() != 1)
      return MakeError("java.selection", "Invalid Java selection.");
  }
  if (!write.isEmpty()) {
    QSaveFile file(file_path);
    auto bytes =
        QJsonDocument(QJsonObject{{"schema", 1}, {"executable", write}})
            .toJson(QJsonDocument::Compact);
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() ||
        !file.commit())
      return MakeError("java.io", "Cannot save Java selection.");
    *selected = write;
    return {};
  }
  if (!QFileInfo::exists(file_path)) return {};
  QFile file(file_path);
  if (!file.open(QIODevice::ReadOnly) || file.size() > 32768)
    return MakeError("java.io", "Cannot read Java selection.");
  const auto object = QJsonDocument::fromJson(file.readAll()).object();
  if (object.value("schema").toInt() != 1 ||
      !IsSafeStoragePath(object.value("executable").toString()))
    return MakeError("java.selection", "Invalid Java selection.");
  *selected = object.value("executable").toString();
  return {};
}
}  // namespace
JavaProbeResult JavaRuntimeManager::Probe(const QString& input,
                                          TaskContext& context,
                                          int timeout_ms) {
  JavaProbeResult result;
  auto fail = [&](domain::Error error) {
    result.error = error;
    return result;
  };
  const QString executable = ExecutablePath(input);
  if (!WorkerThread() || timeout_ms <= 0 || timeout_ms > 10000 ||
      !IsSafeStoragePath(executable) || !QFileInfo(executable).isFile())
    return fail(
        MakeError("java.path", "Java executable is unavailable or unsafe."));
  if (auto error = context.Checkpoint()) return fail(error);
  QProcess process;
  narcissus::qt::ConfigureConsoleOnlyHelper(process);
  auto environment = QProcessEnvironment::systemEnvironment();
  for (const auto& name :
       {"JAVA_TOOL_OPTIONS", "_JAVA_OPTIONS", "JDK_JAVA_OPTIONS", "CLASSPATH"})
    environment.remove(name);
  process.setProcessEnvironment(environment);
  process.setProcessChannelMode(QProcess::MergedChannels);
  process.setWorkingDirectory(QFileInfo(executable).absolutePath());
  process.start(executable, {"-XshowSettings:properties", "-version"});
  QElapsedTimer timer;
  timer.start();
  QByteArray output;
  QObject::connect(&process, &QIODevice::readyRead, &process, [&] {
    output += process.read(qMax<qint64>(0, 64 * 1024 + 1 - output.size()));
    if (output.size() > 64 * 1024) {
      result.error =
          MakeError("java.output", "Java probe output exceeds its limit.");
      process.kill();
    }
  });
  while (process.state() != QProcess::NotRunning) {
    process.waitForFinished(20);
    output += process.read(qMax<qint64>(0, 64 * 1024 + 1 - output.size()));
    if (auto error = context.Checkpoint())
      result.error = error;
    else if (output.size() > 64 * 1024)
      result.error =
          MakeError("java.output", "Java probe output exceeds its limit.");
    else if (timer.elapsed() >= timeout_ms)
      result.error = MakeError("java.timeout", "Java probe timed out.");
    if (result.error) {
      process.kill();
      process.waitForFinished(200);
      return result;
    }
  }
  output += process.read(qMax<qint64>(0, 64 * 1024 + 1 - output.size()));
  if (output.size() > 64 * 1024 ||
      process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0 ||
      process.error() == QProcess::FailedToStart)
    return fail(MakeError("java.probe", "Java could not be verified."));
  const QString text = QString::fromUtf8(output);
  const QString version = Property(text, "java.version"),
                architecture = Property(text, "os.arch");
  const auto match =
      QRegularExpression("^(?:1\\.)?([0-9]+)(?:[.\\-+]|$)").match(version);
  const int major = match.captured(1).toInt();
  QString arch;
  if (architecture == "amd64" || architecture == "x86_64") arch = "x64";
  if (architecture == "aarch64" || architecture == "arm64") arch = "aarch64";
  if (architecture == "x86" || architecture == "i386") arch = "x86";
  if (major < 6 || major > 99 || arch.isEmpty())
    return fail(
        MakeError("java.probe", "Java version or architecture is invalid."));
  result.runtime = {executable, version, arch, Property(text, "java.vendor"),
                    major,      false};
  return result;
}
QList<JavaRuntime> JavaRuntimeManager::Discover(const QString& runtimes,
                                                const QString& user_path,
                                                TaskContext& context,
                                                QStringList* errors) {
  QList<JavaRuntime> results;
  if (!WorkerThread()) return results;
  QStringList candidates;
  QSet<QString> seen;
  auto add = [&](QString path) {
    if (candidates.size() >= 128 || path.isEmpty()) return;
    path = ExecutablePath(path);
    const auto key = path.toCaseFolded();
    if (!seen.contains(key) && IsSafeStoragePath(path) &&
        QFileInfo(path).isFile()) {
      seen.insert(key);
      candidates.append(path);
    }
  };
  add(user_path);
  QString selected;
  if (auto error =
          PersistSelection(QFileInfo(runtimes).absolutePath(), &selected)) {
    if (errors) errors->append(QString::fromStdString(error.code));
  }
  add(selected);
  add(qEnvironmentVariable("JAVA_HOME"));
  add(qEnvironmentVariable("JDK_HOME"));
#ifdef Q_OS_WIN
  const QString java_name = "java.exe";
#else
  const QString java_name = "java";
#endif
  const auto paths = qEnvironmentVariable("PATH").split(QDir::listSeparator());
  for (const auto& path : paths.mid(0, 128))
    add(QDir(path).filePath(java_name));
  QStringList roots{runtimes};
#ifdef Q_OS_WIN
  for (const auto& base : {qEnvironmentVariable("ProgramFiles"),
                           qEnvironmentVariable("ProgramFiles(x86)")}) {
    if (base.isEmpty()) continue;
    for (const auto& vendor : {"Java", "Eclipse Adoptium", "Zulu", "Microsoft",
                               "BellSoft", "Amazon Corretto"})
      roots.append(QDir(base).filePath(vendor));
  }
#endif
  int visited = 0;
  for (const auto& directory : roots) {
    if (context.Checkpoint() || visited >= 256) break;
    if (!IsSafeStoragePath(directory)) continue;
    const auto children = BoundedDirectories(directory, 64);
    for (const auto& child : children.mid(0, 64)) {
      if (context.Checkpoint() || ++visited > 256) break;
      add(child.absoluteFilePath());
      // Managed zip has one top-level JRE directory. Scan only one extra level.
      if (directory == runtimes &&
          IsSafeStoragePath(child.absoluteFilePath())) {
        for (const auto& nested :
             BoundedDirectories(child.absoluteFilePath(), 8))
          add(nested.absoluteFilePath());
      }
    }
  }
  for (const auto& candidate : candidates) {
    if (context.Checkpoint()) break;
    auto probe = Probe(candidate, context);
    if (probe.error) {
      if (errors)
        errors->append(candidate + ": " +
                       QString::fromStdString(probe.error.code));
      continue;
    }
    probe.runtime.managed =
        candidate.startsWith(runtimes + '/', Qt::CaseInsensitive);
    results.append(probe.runtime);
  }
  return results;
}
JavaAssetResult JavaRuntimeManager::ParseAsset(const QByteArray& json,
                                               int major,
                                               const QString& architecture) {
  JavaAssetResult result;
  const auto document = QJsonDocument::fromJson(json);
  if (!document.isArray() || document.array().size() > 64) {
    result.error = MakeError("java.metadata", "Invalid runtime metadata.");
    return result;
  }
  for (const auto& item : document.array()) {
    const auto object = item.toObject(),
               binary = object.value("binary").toObject(),
               package = binary.value("package").toObject();
    if (object.value("version").toObject().value("major").toInt() != major ||
        binary.value("architecture").toString() != architecture ||
        binary.value("image_type").toString() != "jre" ||
        binary.value("os").toString() != "windows" ||
        binary.value("jvm_impl").toString() != "hotspot")
      continue;
    JavaAsset asset{QUrl(package.value("link").toString()),
                    package.value("checksum").toString().toLatin1(),
                    package.value("size").toInteger(),
                    major,
                    architecture,
                    package.value("name").toString()};
    if (asset.url.scheme() != "https" || asset.url.host() != "github.com" ||
        !asset.url.path().startsWith("/adoptium/") ||
        !asset.url.userInfo().isEmpty() || !asset.url.query().isEmpty() ||
        !QRegularExpression("^[a-fA-F0-9]{64}$")
             .match(QString::fromLatin1(asset.sha256))
             .hasMatch() ||
        asset.size <= 0 || asset.size > 512LL * 1024 * 1024 ||
        !QRegularExpression("^[A-Za-z0-9_.+-]+\\.zip$")
             .match(asset.name)
             .hasMatch())
      continue;
    result.asset = asset;
    return result;
  }
  result.error = MakeError("java.metadata",
                           "No compatible verified JRE asset is available.");
  return result;
}
JavaAssetResult JavaRuntimeManager::QueryAsset(int major,
                                               const QString& architecture,
                                               TaskContext& context,
                                               NetworkCounter& counter,
                                               HttpPolicy policy) {
  if (major < 8 || major > 99 ||
      (architecture != "x64" && architecture != "aarch64" &&
       architecture != "x86"))
    return {{}, MakeError("java.request", "Invalid runtime request.")};
  const QUrl url(
      QString(
          "https://api.adoptium.net/v3/assets/latest/%1/"
          "hotspot?architecture=%2&image_type=jre&os=windows&vendor=eclipse")
          .arg(major)
          .arg(architecture));
  const auto response = HttpClient(policy).Get(url, context, counter);
  if (response.error) return {{}, response.error};
  return ParseAsset(response.body, major, architecture);
}
JavaInstallResult JavaRuntimeManager::Install(
    int major, const QString& architecture, const QString& runtimes,
    const QString& cache, TaskContext& context, NetworkCounter& counter,
    HttpPolicy policy, std::shared_ptr<DownloadStatus> status) {
  JavaInstallResult result;
  auto fail = [&](domain::Error error) {
    result.error = error;
    return result;
  };
  if (!IsSafeStoragePath(runtimes) || !IsSafeStoragePath(cache) ||
      !QDir().mkpath(runtimes) || !QDir().mkpath(cache))
    return fail(MakeError("java.path", "Unsafe runtime storage path."));
  auto metadata = QueryAsset(major, architecture, context, counter, policy);
  if (metadata.error) return fail(metadata.error);
  const auto asset = metadata.asset;
  const QString destination = QDir(runtimes).filePath(
      QString("temurin-%1-%2-%3")
          .arg(major)
          .arg(architecture, QString::fromLatin1(asset.sha256.left(16))));
  const QString lock_path = destination + ".lock";
  if (!IsSafeStoragePath(destination) || !IsSafeStoragePath(lock_path))
    return fail(MakeError("java.path", "Unsafe runtime storage path."));
  QLockFile lock(lock_path);
  lock.setStaleLockTime(0);
  if (!lock.tryLock(0))
    return fail(
        MakeError("java.busy", "This runtime is already being installed."));
  if (QFileInfo::exists(destination)) {
    const auto candidates = BoundedDirectories(destination, 8);
    for (const auto& candidate : candidates) {
      auto probe = Probe(candidate.absoluteFilePath(), context);
      if (!probe.error && probe.runtime.major == major &&
          probe.runtime.architecture == architecture) {
        result.runtime = probe.runtime;
        result.runtime.managed = true;
        return result;
      }
    }
    return fail(
        MakeError("java.exists", "An existing runtime will not be replaced."));
  }
  DownloadSpec spec{
      asset.url,
      QDir(cache).filePath(QString::fromLatin1(asset.sha256) + ".zip"),
      {asset.size, {}, asset.sha256, {}}};
  spec.status = std::move(status);
  auto download = SourceSelector::Download(spec, SourceLock::kOfficial, context,
                                           counter, policy);
  result.actual_source = download.actual_source;
  result.fallback_errors = download.fallback_errors;
  if (download.error) return fail(download.error);
  auto extracted = SafeArchive::Extract(download.path, runtimes, context);
  if (extracted.error) return fail(extracted.error);
  const auto candidates =
      QDir(extracted.staging)
          .entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks);
  JavaProbeResult probe;
  probe.error = MakeError("java.layout", "Unexpected JRE archive layout.");
  if (candidates.size() == 1)
    probe = Probe(candidates[0].absoluteFilePath(), context);
  if (probe.error || probe.runtime.major != major ||
      probe.runtime.architecture != architecture) {
    SafeArchive::Discard(extracted.staging);
    return fail(probe.error
                    ? probe.error
                    : MakeError("java.mismatch",
                                "Downloaded Java does not match the request."));
  }
  const QString relative =
      QDir(extracted.staging).relativeFilePath(probe.runtime.executable);
  if (auto error =
          SafeArchive::Publish(extracted.staging, destination, context)) {
    SafeArchive::Discard(extracted.staging);
    return fail(error);
  }
  result.runtime = probe.runtime;
  result.runtime.executable = QDir(destination).filePath(relative);
  result.runtime.managed = true;
  return result;
}
JavaRequirementsResult JavaRuntimeManager::CurrentRequirements(
    TaskContext& context, NetworkCounter& counter) {
  JavaRequirementsResult result;
  const auto manifest = HttpClient().Get(
      QUrl("https://piston-meta.mojang.com/mc/game/version_manifest_v2.json"),
      context, counter);
  if (manifest.error) {
    result.error = manifest.error;
    return result;
  }
  const auto object = QJsonDocument::fromJson(manifest.body).object(),
             latest = object.value("latest").toObject();
  for (const auto& kind : {"release", "snapshot"}) {
    const QString id = latest.value(kind).toString();
    bool found = false;
    for (const auto& value : object.value("versions").toArray()) {
      const auto entry = value.toObject();
      if (entry.value("id").toString() != id || id.isEmpty()) continue;
      const QUrl url(entry.value("url").toString());
      const auto sha1 = entry.value("sha1").toString().toLatin1();
      if (url.scheme() != "https" || url.host() != "piston-meta.mojang.com" ||
          sha1.size() != 40)
        continue;
      const auto response = HttpClient().Get(url, context, counter);
      if (response.error) {
        result.error = response.error;
        return result;
      }
      if (QCryptographicHash::hash(response.body, QCryptographicHash::Sha1)
              .toHex() != sha1) {
        result.error =
            MakeError("java.metadata", "Version metadata checksum mismatch.");
        return result;
      }
      const int major = QJsonDocument::fromJson(response.body)
                            .object()
                            .value("javaVersion")
                            .toObject()
                            .value("majorVersion")
                            .toInt();
      if (major < 8 || major > 99) continue;
      result.versions.insert(id, major);
      found = true;
      break;
    }
    if (!found) {
      result.error = MakeError("java.metadata",
                               "Latest version Java requirement is missing.");
      return result;
    }
  }
  return result;
}
JavaModel::JavaModel(QObject* parent) : QAbstractListModel(parent) {}
int JavaModel::rowCount(const QModelIndex& parent) const {
  return parent.isValid() ? 0 : entries_.size();
}
QVariant JavaModel::data(const QModelIndex& index, int role) const {
  if (!index.isValid() || index.row() < 0 || index.row() >= entries_.size())
    return {};
  const auto& entry = entries_[index.row()];
  switch (role) {
    case ExecutableRole:
      return entry.executable;
    case VersionRole:
      return entry.version;
    case MajorRole:
      return entry.major;
    case ArchitectureRole:
      return entry.architecture;
    case VendorRole:
      return entry.vendor;
    case ManagedRole:
      return entry.managed;
    default:
      return {};
  }
}
QHash<int, QByteArray> JavaModel::roleNames() const {
  return {{ExecutableRole, "executable"}, {VersionRole, "version"},
          {MajorRole, "major"},           {ArchitectureRole, "architecture"},
          {VendorRole, "vendor"},         {ManagedRole, "managed"}};
}
void JavaModel::Replace(QList<JavaRuntime> entries) {
  beginResetModel();
  entries_ = std::move(entries);
  endResetModel();
}
QList<JavaRuntime> JavaModel::entries() const { return entries_; }
JavaService::JavaService(TaskCoordinator* coordinator, QString profile,
                         QObject* parent)
    : QObject(parent),
      coordinator_(coordinator),
      profile_(std::move(profile)),
      model_(this),
      status_timer_(this) {
  status_timer_.setInterval(100);
  connect(&status_timer_, &QTimer::timeout, this, [this] {
    if (!pending_) return;
    QString source;
    QStringList errors;
    {
      std::lock_guard guard(pending_->status->mutex);
      source = pending_->status->actual_source.toString(QUrl::RemoveQuery |
                                                        QUrl::RemoveUserInfo);
      errors = pending_->status->fallback_errors;
    }
    if (source != source_ || errors != errors_) {
      source_ = source;
      errors_ = errors;
      emit changed();
    }
  });
  connect(coordinator_, &TaskCoordinator::taskRejected, this,
          [this](const QString& id, const domain::Error& error) {
            if (id != task_id_) return;
            error_ = error;
            pending_.reset();
            status_timer_.stop();
            task_id_.clear();
            emit changed();
          });
  connect(coordinator_, &TaskCoordinator::taskFinished, this,
          [this](const domain::TaskSummary& task) {
            if (QString::fromStdString(task.id) != task_id_ || !pending_)
              return;
            error_ = task.error;
            if (!task.history_persisted) {
              emit changed();
              return;
            }
            source_ = pending_->source.toString(QUrl::RemoveQuery |
                                                QUrl::RemoveUserInfo);
            errors_ = pending_->errors;
            if (task.state == domain::TaskState::kSucceeded) {
              model_.Replace(pending_->entries);
              selected_ = pending_->selected;
            }
            pending_.reset();
            status_timer_.stop();
            task_id_.clear();
            emit changed();
          });
}
QString JavaService::Submit(
    QString title, std::function<domain::Error(TaskContext&, Result&)> job) {
  if (pending_) return {};
  auto result = std::make_shared<Result>();
  const QString id = coordinator_->Submit(
      std::move(title),
      [result, job = std::move(job)](TaskContext& context) {
        return job(context, *result);
      },
      {15 * 60 * 1000});
  if (!id.isEmpty()) {
    pending_ = result;
    task_id_ = id;
    error_ = {};
    source_.clear();
    errors_.clear();
    status_timer_.start();
    emit changed();
  }
  return id;
}
QString JavaService::scan(const QUrl& user_path) {
  if (!user_path.isEmpty() && !user_path.isLocalFile()) return {};
  const QString profile = profile_, user = user_path.toLocalFile();
  return Submit(
      tr("Scan Java"), [profile, user](TaskContext& context, Result& result) {
        if (auto error = PersistSelection(profile, &result.selected))
          return error;
        result.entries = JavaRuntimeManager::Discover(
            QDir(profile).filePath("runtimes"), user, context, &result.errors);
        return context.Checkpoint();
      });
}
QString JavaService::install(int major, const QString& architecture) {
  const QString profile = profile_;
  const auto entries = model_.entries();
  const auto selected = selected_;
  return Submit(tr("Install Java %1").arg(major),
                [profile, entries, selected, major, architecture](
                    TaskContext& context, Result& result) {
                  NetworkCounter counter;
                  auto installed = JavaRuntimeManager::Install(
                      major, architecture, QDir(profile).filePath("runtimes"),
                      QDir(profile).filePath("cache/runtimes"), context,
                      counter, {}, result.status);
                  result.source = installed.actual_source;
                  result.errors = installed.fallback_errors;
                  if (installed.error) return installed.error;
                  result.entries = entries;
                  result.selected = selected;
                  bool present = false;
                  for (auto& entry : result.entries)
                    if (entry.executable == installed.runtime.executable) {
                      entry = installed.runtime;
                      present = true;
                    }
                  if (!present) result.entries.append(installed.runtime);
                  return domain::Error{};
                });
}
QString JavaService::select(const QString& executable) {
  const QString profile = profile_;
  const auto entries = model_.entries();
  bool exists = false;
  for (const auto& entry : entries) exists |= entry.executable == executable;
  if (!exists) return {};
  return Submit(tr("Select Java"), [profile, entries, executable](
                                       TaskContext& context, Result& result) {
    auto probe = JavaRuntimeManager::Probe(executable, context);
    if (probe.error) return probe.error;
    if (auto error = context.Checkpoint()) return error;
    result.entries = entries;
    return PersistSelection(profile, &result.selected, executable);
  });
}
JavaModel* JavaService::model() { return &model_; }
bool JavaService::busy() const { return bool(pending_); }
QString JavaService::selectedPath() const { return selected_; }
QString JavaService::actualSource() const { return source_; }
QStringList JavaService::fallbackErrors() const { return errors_; }
QString JavaService::error() const { return PresentError(error_); }
QString JavaService::taskId() const { return task_id_; }
}  // namespace narcissus::qt
