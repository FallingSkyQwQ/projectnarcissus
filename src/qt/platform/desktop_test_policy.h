// SPDX-License-Identifier: GPL-3.0-only
#ifndef NARCISSUS_QT_PLATFORM_DESKTOP_TEST_POLICY_H_
#define NARCISSUS_QT_PLATFORM_DESKTOP_TEST_POLICY_H_

#include <QByteArray>
#include <cstdio>
#include <cstring>

namespace narcissus::qt {
// This preflight is used only by tests and the application's --smoke-test mode.
// It must run BEFORE QGuiApplication (including Qt's command-line QPA parsing).
// Raw test markers remain fail-closed even after --. Qt's GUI argument
// parser still consumes platform switches there before application parsing.
inline bool HasTestArgument(int argc, char* argv[], const char* argument) {
  for (int i = 1; i < argc; ++i) {
    if (std::strcmp(argv[i], argument) == 0) return true;
  }
  return false;
}

inline bool GuiTestBackendAllowed(const QByteArray& platform, bool permission) {
  return permission || platform.isEmpty() || platform == "offscreen";
}

inline bool PrepareGuiTest(int argc, char* argv[]) {
  const bool permission = qgetenv("NARCISSUS_ALLOW_DESKTOP_TESTS") == "1";
  bool allowed = GuiTestBackendAllowed(qgetenv("QT_QPA_PLATFORM"), permission);
  // Do not stop at --: scan every argument Qt can consume for QPA selection.
  for (int i = 1; i < argc; ++i) {
    const QByteArray argument(argv[i]);
    if (argument == "-platform" || argument == "--platform") {
      if (++i == argc) return false;
      allowed &= GuiTestBackendAllowed(argv[i], permission);
    } else if (argument.startsWith("-platform=") ||
               argument.startsWith("--platform=")) {
      allowed &= GuiTestBackendAllowed(argument.mid(argument.indexOf('=') + 1),
                                       permission);
    }
  }
  if (!allowed) {
    std::fputs(
        "Desktop test refused before application creation: explicitly "
        "authorize NARCISSUS_ALLOW_DESKTOP_TESTS=1.\n",
        stderr);
    return false;
  }
  if (qgetenv("QT_QPA_PLATFORM").isEmpty())
    qputenv("QT_QPA_PLATFORM", "offscreen");
  qputenv("QT_QUICK_BACKEND", "software");
  qputenv("QSG_RHI_BACKEND", "software");
  qputenv("QT_OPENGL", "software");
  return true;
}

inline bool LiveMinecraftTestAllowed(bool live_enabled) {
  return live_enabled &&
         qgetenv("NARCISSUS_ALLOW_LIVE_MINECRAFT_DESKTOP") == "1";
}
}  // namespace narcissus::qt
#endif  // NARCISSUS_QT_PLATFORM_DESKTOP_TEST_POLICY_H_
