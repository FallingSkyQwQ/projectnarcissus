// SPDX-License-Identifier: GPL-3.0-only
#include "qt/storage/atomic_publish.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>

#include "qt/storage/profile_paths.h"
#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(Q_OS_LINUX)
#include <fcntl.h>
#include <sys/syscall.h>
#include <unistd.h>
#elif defined(Q_OS_MACOS)
#include <stdio.h>
#endif
namespace narcissus::qt {
bool AtomicPublish(const QString& source, const QString& destination) {
  if (!IsSafeStoragePath(source) || !IsSafeStoragePath(destination) ||
      !QFileInfo::exists(source) || QFileInfo::exists(destination) ||
      QFileInfo(source).absolutePath() != QFileInfo(destination).absolutePath())
    return false;
#ifdef Q_OS_WIN
  const QString from = "\\\\?\\" + QDir::toNativeSeparators(source);
  const QString to = "\\\\?\\" + QDir::toNativeSeparators(destination);
  return MoveFileExW(reinterpret_cast<const wchar_t*>(from.utf16()),
                     reinterpret_cast<const wchar_t*>(to.utf16()),
                     MOVEFILE_WRITE_THROUGH) != 0;
#elif defined(Q_OS_LINUX)
  return ::syscall(SYS_renameat2, AT_FDCWD,
                   QFile::encodeName(source).constData(), AT_FDCWD,
                   QFile::encodeName(destination).constData(), 1) == 0;
#elif defined(Q_OS_MACOS)
  return ::renamex_np(QFile::encodeName(source).constData(),
                      QFile::encodeName(destination).constData(),
                      RENAME_EXCL) == 0;
#else
  return false;  // No silent non-atomic fallback on unsupported platforms.
#endif
}
}  // namespace narcissus::qt
