// SPDX-License-Identifier: GPL-3.0-only
#include "qt/storage/profile_paths.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QRegularExpression>
#include <QStandardPaths>

#include "qt/diagnostics/error.h"

namespace narcissus::qt {
bool IsSafeAbsolutePath(const QString& path) {
  if (path.isEmpty() || path.contains(QChar::Null) ||
      !QDir::isAbsolutePath(path))
    return false;
  QString normalized = path;
  normalized.replace('\\', '/');
#ifdef Q_OS_WIN
  // No device namespace, ADS or drive-relative path interpretation.
  if (normalized.startsWith("//") || normalized.mid(2).contains(':') ||
      normalized.mid(2).contains(
          QRegularExpression(R"re([<>"|?*\x00-\x1f])re")))
    return false;
#endif
  const auto parts = normalized.split('/');
  for (const auto& part : parts) {
    if (part == ".." || part == ".") return false;
#ifdef Q_OS_WIN
    static const QRegularExpression reserved(
        "^(CON|CONIN[$]|CONOUT[$]|CLOCK[$]|PRN|AUX|NUL|COM[1-9¹²³]|LPT[1-9¹²³])"
        "(?:"
        "\\.|$)",
        QRegularExpression::CaseInsensitiveOption);
    if (part.endsWith(' ') || part.endsWith('.') ||
        reserved.match(part).hasMatch())
      return false;
#endif
  }
  return true;
}
bool IsSafeStoragePath(const QString& path) {
  if (!IsSafeAbsolutePath(path)) return false;
  QString current = path;
  for (;;) {
    const QFileInfo entry(current);
    if (entry.isSymLink() || entry.isJunction()) return false;
    const QString parent = QFileInfo(current).absolutePath();
    if (parent == current) break;
    current = parent;
  }
  return true;
}
ProfileResult ResolveProfilePaths(const QString& explicit_directory,
                                  bool portable,
                                  const QString& application_directory) {
  ProfileResult result;
  if (portable && !explicit_directory.isEmpty()) {
    result.error = MakeError("profile.options", "Choose one profile mode.");
    return result;
  }
  const QString app_dir = application_directory.isEmpty()
                              ? QCoreApplication::applicationDirPath()
                              : application_directory;
  QString root =
      portable ? QDir(app_dir).filePath("user-data") : explicit_directory;
  if (root.isEmpty())
    root =
        QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
  if (!IsSafeStoragePath(root)) {
    result.error = MakeError("profile.path",
                             "The profile path must be absolute and safe.");
    return result;
  }
  root = QDir::cleanPath(root);
  if (QFileInfo::exists(root) && !QFileInfo(root).isDir()) {
    result.error =
        MakeError("profile.path", "The profile path is not a directory.");
    return result;
  }
  const QDir directory(root);
  result.paths = {root,
                  directory.filePath("settings.json"),
                  directory.filePath("narcissus.sqlite"),
                  directory.filePath("games"),
                  directory.filePath("logs"),
                  QDir(QStandardPaths::writableLocation(
                           QStandardPaths::AppLocalDataLocation))
                      .filePath("accounts"),
                  portable};
  for (const auto& path : {result.paths.settings, result.paths.database,
                           result.paths.games, result.paths.logs}) {
    if (!IsSafeStoragePath(path)) {
      result.error = MakeError("profile.link",
                               "Profile entries cannot be links or junctions.");
      return result;
    }
  }
  return result;
}
}  // namespace narcissus::qt
