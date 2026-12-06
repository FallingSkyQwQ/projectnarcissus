// SPDX-License-Identifier: GPL-3.0-only
#include <QCommandLineParser>
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QIcon>
#include <QQmlApplicationEngine>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QSqlDatabase>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>
#include <memory>

#include "app/translation_manager.h"
#include "app/typography/brand_typography.h"
#include "qt/application/application_facade.h"
#include "qt/platform/desktop_test_policy.h"
#include "qt/platform/shutdown_guard.h"
int main(int argc, char* argv[]) {
  if (narcissus::qt::HasTestArgument(argc, argv, "--smoke-test") &&
      !narcissus::qt::PrepareGuiTest(argc, argv))
    return 64;
  QGuiApplication application(argc, argv);
  narcissus::qt::ProcessShutdownGuard shutdown_guard;
  QCoreApplication::setOrganizationName("narcissus");
  QCoreApplication::setApplicationName("narcissus");
  QCoreApplication::setApplicationVersion("0.1.0");
  QQuickStyle::setStyle("Basic");
  QGuiApplication::setWindowIcon(QIcon{});
  if (narcissus::app::BrandTypography::LoadFont() < 0) {
    qCritical("Unable to load the embedded Noto Serif wordmark font.");
    return 1;
  }
  QCommandLineParser parser;
  parser.setApplicationDescription("narcissus");
  parser.addHelpOption();
  parser.addVersionOption();
  const QCommandLineOption smoke_option(
      "smoke-test", "Check isolated QML and storage startup and exit.");
  const QCommandLineOption data_option(
      "data-dir", "Use an explicit absolute profile directory.", "directory");
  const QCommandLineOption portable_option(
      "portable", "Store preferences and instances alongside the app.");
  parser.addOptions({smoke_option, data_option, portable_option});
  parser.process(application);
  const bool smoke_test = parser.isSet(smoke_option);
  // Smoke always overrides profile arguments and never reads user data.
  std::unique_ptr<QTemporaryDir> smoke_directory;
  if (smoke_test) {
    smoke_directory = std::make_unique<QTemporaryDir>();
    if (!smoke_directory->isValid()) return 1;
  }
  if (!smoke_test && parser.isSet(data_option) &&
      parser.value(data_option).isEmpty())
    return 1;
  const auto profile = narcissus::qt::ResolveProfilePaths(
      smoke_test ? smoke_directory->path() : parser.value(data_option),
      !smoke_test && parser.isSet(portable_option));
  if (profile.error) {
    qCritical("Invalid profile options or path.");
    return 1;
  }
  const auto run = [&]() -> int {
    narcissus::qt::ApplicationFacade facade(profile.paths);
    QObject::connect(
        &application, &QCoreApplication::aboutToQuit, &facade, [&] {
          facade.BeginShutdown();
          narcissus::qt::ProcessShutdownGuard::DrainOrTerminate(
              narcissus::qt::ProcessShutdownGuard::kGraceMs,
              [&] { return facade.coordinator()->shutdownReady(); });
        });
    QQmlApplicationEngine engine;
    narcissus::app::TranslationManager translations(&engine, facade.settings());
    engine.setInitialProperties({{"app", QVariant::fromValue(&facade)}});
    QObject::connect(
        &engine, &QQmlApplicationEngine::objectCreationFailed, &application,
        [] { QCoreApplication::exit(1); }, Qt::QueuedConnection);
    if (smoke_test) {
      QTimer::singleShot(1200, &application, [&engine, &facade] {
        const bool has_window = !engine.rootObjects().isEmpty() &&
                                qobject_cast<QQuickWindow*>(
                                    engine.rootObjects().front()) != nullptr;
        QCoreApplication::exit(
            has_window && facade.ready() && facade.error().isEmpty() ? 0 : 1);
      });
    }
    engine.loadFromModule("Narcissus", "Main");
    if (engine.rootObjects().isEmpty()) return 1;
    return application.exec();
  };
  const int result = run();
  // Windows cannot remove an isolated profile while SQLite still holds it.
  // The window/services are already gone; drain deferred cleanup at process
  // exit, never during a live UI operation or service destructor.
  QElapsedTimer shutdown;
  shutdown.start();
  while (!QSqlDatabase::connectionNames().isEmpty() &&
         shutdown.elapsed() < 5000) {
    QCoreApplication::processEvents();
    QThread::msleep(1);
  }
  return result;
}
