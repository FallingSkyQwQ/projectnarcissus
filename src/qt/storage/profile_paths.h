// SPDX-License-Identifier: GPL-3.0-only
#ifndef NARCISSUS_QT_STORAGE_PROFILE_PATHS_H_
#define NARCISSUS_QT_STORAGE_PROFILE_PATHS_H_

#include <QString>

#include "domain/error.h"

namespace narcissus::qt {
struct ProfilePaths {
  QString root;
  QString settings;
  QString database;
  QString games;
  QString logs;
  // Never relocated into a portable profile; future DPAPI credentials remain
  // machine/user bound, with reauthentication required after moving a profile.
  QString account_tokens;
  bool portable = false;
};
struct ProfileResult {
  ProfilePaths paths;
  domain::Error error;
};
bool IsSafeAbsolutePath(const QString& path);
bool IsSafeStoragePath(const QString& path);
// Resolution does not create directories or alter existing data.
ProfileResult ResolveProfilePaths(const QString& explicit_directory = {},
                                  bool portable = false,
                                  const QString& application_directory = {});
}  // namespace narcissus::qt
#endif  // NARCISSUS_QT_STORAGE_PROFILE_PATHS_H_
