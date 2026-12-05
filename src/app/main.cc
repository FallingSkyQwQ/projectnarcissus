// SPDX-License-Identifier: GPL-3.0-only
#include <QCommandLineParser>
#include <QDir>
#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTimer>

#include "app/translation_manager.h"
#include "qt/application_facade.h"

int main(int argc, char* argv[]) {
  QGuiApplication application(argc, argv);
  QCoreApplication::setOrganizationName("narcissus");
  QCoreApplication::setApplicationName("narcissus");
  QCoreApplication::setApplicationVersion("0.1.0");
  QQuickStyle::setStyle("Basic");

  QCommandLineParser parser;
  parser.setApplicationDescription("narcissus");
  parser.addHelpOption();
  parser.addVersionOption();
  const QCommandLineOption smoke_option("smoke-test",
                                        "Check QML startup and exit.");
  parser.addOption(smoke_option);
  parser.process(application);
  const bool smoke_test = parser.isSet(smoke_option);

  // Smoke runs never read or mutate the user's profile.
  QTemporaryDir smoke_directory;
  if (smoke_test && !smoke_directory.isValid()) return 1;
  const QString data_directory =
      smoke_test ? smoke_directory.path()
                 : QStandardPaths::writableLocation(
                       QStandardPaths::AppLocalDataLocation);
  if (data_directory.isEmpty()) return 1;
  const QDir directory(data_directory);
  narcissus::qt::ApplicationFacade facade(directory.filePath("settings.json"),
                                          directory.filePath("games"));
  QQmlApplicationEngine engine;
  narcissus::app::TranslationManager translations(&engine, facade.settings());
  engine.setInitialProperties({{"app", QVariant::fromValue(&facade)}});
  QObject::connect(
      &engine, &QQmlApplicationEngine::objectCreationFailed, &application,
      [] { QCoreApplication::exit(1); }, Qt::QueuedConnection);
  if (smoke_test) {
    QTimer::singleShot(1200, &application, [&engine] {
      const bool has_window =
          !engine.rootObjects().isEmpty() &&
          qobject_cast<QQuickWindow*>(engine.rootObjects().front()) != nullptr;
      QCoreApplication::exit(has_window ? 0 : 1);
    });
  }
  engine.loadFromModule("Narcissus", "Main");
  if (engine.rootObjects().isEmpty()) return 1;
  return application.exec();
}
