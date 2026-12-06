// SPDX-License-Identifier: GPL-3.0-only
#ifndef NARCISSUS_QT_PLATFORM_HELPER_CONSOLE_H_
#define NARCISSUS_QT_PLATFORM_HELPER_CONSOLE_H_

#include <QProcess>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace narcissus::qt {
// Console-only helpers must neither inherit/create a console nor briefly show
// their startup window. Keep pipe handles and unrelated creation flags intact.
inline void ConfigureConsoleOnlyHelper(QProcess& process) {
#ifdef Q_OS_WIN
  process.setCreateProcessArgumentsModifier(
      [](QProcess::CreateProcessArguments* args) {
        args->flags &= ~DWORD(CREATE_NEW_CONSOLE | DETACHED_PROCESS);
        args->flags |= CREATE_NO_WINDOW;
        args->startupInfo->dwFlags |= STARTF_USESHOWWINDOW;
        args->startupInfo->wShowWindow = SW_HIDE;
      });
#else
  Q_UNUSED(process);
#endif
}

// A Java console is not its game window. CREATE_NO_WINDOW affects console
// allocation only; deliberately do NOT set STARTF_USESHOWWINDOW/SW_HIDE here.
inline void ConfigureGameConsole(QProcess& process) {
#ifdef Q_OS_WIN
  process.setCreateProcessArgumentsModifier(
      [](QProcess::CreateProcessArguments* args) {
        args->flags &= ~DWORD(CREATE_NEW_CONSOLE | DETACHED_PROCESS);
        args->flags |= CREATE_NO_WINDOW;
      });
#else
  Q_UNUSED(process);
#endif
}
}  // namespace narcissus::qt
#endif  // NARCISSUS_QT_PLATFORM_HELPER_CONSOLE_H_
