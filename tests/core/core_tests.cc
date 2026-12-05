// SPDX-License-Identifier: GPL-3.0-only
#include <QAbstractItemModelTester>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QTranslator>

#include "domain/settings.h"
#include "qt/application/application_facade.h"
#include "qt/settings/settings_store.h"

namespace narcissus::qt {
namespace {
void ExpectHeadlessGuiProbe() {
  // Qt 6.12.1's model tester probes QPixmap once in a Core-only process.
  // Only this upstream probe warning is expected; all model checks still run.
  static bool probe_expected = false;
  if (!probe_expected && !QMetaType::isRegistered(QMetaType::QPixmap)) {
    QTest::ignoreMessage(
        QtWarningMsg,
        "Trying to construct an instance of an invalid type, type id: 4097");
    probe_expected = true;
  }
}
}  // namespace

class CoreTests : public QObject {
  Q_OBJECT

 private slots:
  void initTestCase();
  void DomainKeysRoundTrip();
  void MissingProfileUsesDefaults();
  void PreferencesPersistAndNotify();
  void InvalidInputsDoNotChangePreferences();
  void FirstRunRequiresSoundChoice();
  void FailedWriteDoesNotCommitMemory();
  void InvalidProfileIsNotOverwritten();
  void FutureSchemaIsRejected();
  void OversizedProfileIsRejected();
  void ControllersMergeIndependentFields();
  void StaleCachedSetterPreservesIntent();
  void RuntimeInvalidProfileIsProtected_data();
  void RuntimeInvalidProfileIsProtected();
  void RuntimeUnreadableProfileIsProtected();
  void BusyWriterDoesNotWriteAndCanRetry();
  void ResetRespectsWriterLock();
  void FirstRunUsesLatestSoundChoice();
  void InstanceModelHasRealEmptyStateAndRoles();
  void TaskModelHasRealEmptyStateAndRoles();
  void FacadeCreatesNoInstancesOrTasks();
#ifdef NARCISSUS_TEST_CATALOGS
  void TranslationCatalogsSwitch();
#endif
};

void CoreTests::initTestCase() { QTest::failOnWarning(); }

void CoreTests::DomainKeysRoundTrip() {
  for (auto value :
       {domain::Theme::kSystem, domain::Theme::kLight, domain::Theme::kDark}) {
    QCOMPARE(domain::ParseTheme(domain::ThemeKey(value)).value(), value);
  }
  for (auto value : {domain::Language::kSystem, domain::Language::kEnglish,
                     domain::Language::kChinese}) {
    QCOMPARE(domain::ParseLanguage(domain::LanguageKey(value)).value(), value);
  }
  QVERIFY(!domain::ParseTheme("invalid"));
  QVERIFY(!domain::ParseLanguage("invalid"));
}

void CoreTests::MissingProfileUsesDefaults() {
  QTemporaryDir directory;
  QVERIFY(directory.isValid());
  const QString path = directory.filePath("settings.json");
  SettingsController settings(path, directory.filePath("games"));
  QCOMPARE(settings.theme(), "system");
  QCOMPARE(settings.language(), "system");
  QVERIFY(settings.firstRun());
  QVERIFY(!settings.soundEnabled());
  QVERIFY(!settings.soundChoiceMade());
  QVERIFY(settings.error().isEmpty());
  QVERIFY(!QFile::exists(path));
}

void CoreTests::PreferencesPersistAndNotify() {
  QTemporaryDir directory;
  QVERIFY(directory.isValid());
  const QString path = directory.filePath("profile/settings.json");
  const QString game_path = directory.filePath(QString::fromUtf8("游戏"));
  SettingsController settings(path, directory.filePath("games"));
  QSignalSpy changed(&settings, &SettingsController::changed);
  QVERIFY(settings.setTheme("dark"));
  QVERIFY(settings.setLanguage("zh_CN"));
  QVERIFY(settings.setGameDirectory(QUrl::fromLocalFile(game_path)));
  QVERIFY(settings.setSoundEnabled(false));
  QVERIFY(settings.completeFirstRun());
  QCOMPARE(changed.count(), 5);
  QVERIFY(settings.setTheme("dark"));
  QCOMPARE(changed.count(), 5);
  SettingsController loaded(path, directory.filePath("unused"));
  QCOMPARE(loaded.theme(), "dark");
  QCOMPARE(loaded.language(), "zh_CN");
  QCOMPARE(loaded.gameDirectory(), game_path);
  QVERIFY(!loaded.firstRun());
  QVERIFY(!loaded.soundEnabled());
  QVERIFY(loaded.soundChoiceMade());
}

void CoreTests::InvalidInputsDoNotChangePreferences() {
  QTemporaryDir directory;
  SettingsController settings(directory.filePath("settings.json"),
                              directory.filePath("games"));
  QSignalSpy changed(&settings, &SettingsController::changed);
  QVERIFY(!settings.setTheme("night"));
  QVERIFY(!settings.setLanguage("fr"));
  QVERIFY(!settings.setGameDirectory(QUrl("https://example.invalid")));
  QVERIFY(!settings.setGameDirectory(QUrl::fromLocalFile("relative")));
  QCOMPARE(changed.count(), 0);
  QCOMPARE(settings.theme(), "system");
}

void CoreTests::FirstRunRequiresSoundChoice() {
  QTemporaryDir directory;
  SettingsController settings(directory.filePath("settings.json"),
                              directory.filePath("games"));
  QVERIFY(!settings.completeFirstRun());
  QVERIFY(settings.firstRun());
  QVERIFY(settings.setSoundEnabled(true));
  QVERIFY(settings.soundEnabled());
  QVERIFY(settings.soundChoiceMade());
  QVERIFY(settings.completeFirstRun());
  QVERIFY(!settings.firstRun());
}

void CoreTests::FailedWriteDoesNotCommitMemory() {
  QTemporaryDir directory;
  QFile blocker(directory.filePath("blocked"));
  QVERIFY(blocker.open(QIODevice::WriteOnly));
  blocker.write("not a directory");
  blocker.close();
  SettingsController settings(directory.filePath("blocked/settings.json"),
                              directory.filePath("games"));
  QSignalSpy changed(&settings, &SettingsController::changed);
  QSignalSpy errors(&settings, &SettingsController::errorChanged);
  QVERIFY(!settings.setTheme("dark"));
  QCOMPARE(settings.theme(), "system");
  QCOMPARE(changed.count(), 0);
  QCOMPARE(errors.count(), 1);
  QVERIFY(!settings.error().isEmpty());
}

void CoreTests::InvalidProfileIsNotOverwritten() {
  QTemporaryDir directory;
  const QString path = directory.filePath("settings.json");
  QFile file(path);
  QVERIFY(file.open(QIODevice::WriteOnly));
  file.write("not JSON");
  file.close();
  SettingsController settings(path, directory.filePath("games"));
  QVERIFY(settings.storageBlocked());
  QVERIFY(!settings.setTheme("dark"));
  QVERIFY(file.open(QIODevice::ReadOnly));
  QCOMPARE(file.readAll(), "not JSON");
  file.close();
  QVERIFY(settings.resetPreferences());
  QVERIFY(!settings.storageBlocked());
  QVERIFY(settings.error().isEmpty());
  QVERIFY(settings.firstRun());
  QVERIFY(!settings.soundEnabled());
  QVERIFY(!settings.soundChoiceMade());
}

void CoreTests::FutureSchemaIsRejected() {
  QTemporaryDir directory;
  const QString path = directory.filePath("settings.json");
  domain::Settings defaults;
  defaults.game_directory = directory.filePath("games").toStdString();
  SettingsStore store(path);
  QVERIFY(store.Reset(defaults).applied);
  QFile file(path);
  QVERIFY(file.open(QIODevice::ReadOnly));
  auto object = QJsonDocument::fromJson(file.readAll()).object();
  file.close();
  object["schemaVersion"] = 999;
  QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
  file.write(QJsonDocument(object).toJson());
  file.close();
  QCOMPARE(store.Load(defaults).error, SettingsError::kInvalid);
}

void CoreTests::OversizedProfileIsRejected() {
  QTemporaryDir directory;
  const QString path = directory.filePath("settings.json");
  QFile file(path);
  QVERIFY(file.open(QIODevice::WriteOnly));
  file.write(QByteArray(65537, ' '));
  file.close();
  domain::Settings defaults;
  defaults.game_directory = directory.filePath("games").toStdString();
  QCOMPARE(SettingsStore(path).Load(defaults).error, SettingsError::kInvalid);
}

void CoreTests::ControllersMergeIndependentFields() {
  QTemporaryDir directory;
  QVERIFY(directory.isValid());
  const QString path = directory.filePath("settings.json");
  const QString games = directory.filePath("games");
  SettingsController first(path, games);
  SettingsController second(path, games);
  QVERIFY(first.setTheme("dark"));
  QVERIFY(second.setLanguage("en"));
  SettingsController loaded(path, games);
  QCOMPARE(loaded.theme(), "dark");
  QCOMPARE(loaded.language(), "en");
  QCOMPARE(second.theme(), "dark");
  QVERIFY(first.setSoundEnabled(false));
  SettingsController reloaded(path, games);
  QCOMPARE(reloaded.language(), "en");
  QCOMPARE(reloaded.theme(), "dark");
}

void CoreTests::StaleCachedSetterPreservesIntent() {
  QTemporaryDir directory;
  const QString path = directory.filePath("settings.json");
  const QString games = directory.filePath("games");
  SettingsController first(path, games);
  SettingsController second(path, games);
  QVERIFY(first.setTheme("dark"));
  QCOMPARE(second.theme(), "system");
  QVERIFY(second.setTheme("system"));
  SettingsController loaded(path, games);
  QCOMPARE(loaded.theme(), "system");
}

void CoreTests::RuntimeInvalidProfileIsProtected_data() {
  QTest::addColumn<bool>("future_schema");
  QTest::addColumn<QString>("requested_theme");
  QTest::newRow("schema999-edit") << true << QString("light");
  QTest::newRow("schema999-cached-noop") << true << QString("dark");
  QTest::newRow("invalid-json-edit") << false << QString("light");
  QTest::newRow("invalid-json-cached-noop") << false << QString("dark");
}

void CoreTests::RuntimeInvalidProfileIsProtected() {
  QFETCH(bool, future_schema);
  QFETCH(QString, requested_theme);
  QTemporaryDir directory;
  const QString path = directory.filePath("settings.json");
  SettingsController settings(path, directory.filePath("games"));
  QVERIFY(settings.setTheme("dark"));
  QFile file(path);
  QVERIFY(file.open(QIODevice::ReadOnly));
  auto object = QJsonDocument::fromJson(file.readAll()).object();
  file.close();
  object["schemaVersion"] = 999;
  const QByteArray external = future_schema ? QJsonDocument(object).toJson()
                                            : QByteArray("invalid JSON");
  QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
  QCOMPARE(file.write(external), external.size());
  file.close();
  QSignalSpy changed(&settings, &SettingsController::changed);
  QSignalSpy errors(&settings, &SettingsController::errorChanged);
  QVERIFY(!settings.setTheme(requested_theme));
  QVERIFY(settings.storageBlocked());
  QVERIFY(!settings.error().isEmpty());
  QCOMPARE(errors.count(), 1);
  QCOMPARE(changed.count(), 0);
  QCOMPARE(settings.theme(), "dark");
  QVERIFY(file.open(QIODevice::ReadOnly));
  QCOMPARE(file.readAll(), external);
}

void CoreTests::RuntimeUnreadableProfileIsProtected() {
  QTemporaryDir directory;
  const QString path = directory.filePath("settings.json");
  SettingsController settings(path, directory.filePath("games"));
  QVERIFY(settings.setTheme("dark"));
  QVERIFY(QFile::remove(path));
  QVERIFY(QDir().mkdir(path));
  QVERIFY(!settings.setTheme("dark"));
  QVERIFY(settings.storageBlocked());
  QVERIFY(QFileInfo(path).isDir());
}

void CoreTests::BusyWriterDoesNotWriteAndCanRetry() {
  QTemporaryDir directory;
  const QString path = directory.filePath("settings.json");
  SettingsController settings(path, directory.filePath("games"));
  QVERIFY(settings.setTheme("dark"));
  QLockFile writer(path + ".lock");
  QVERIFY(writer.tryLock(0));
  QSignalSpy changed(&settings, &SettingsController::changed);
  QVERIFY(!settings.setLanguage("en"));
  QVERIFY(!settings.storageBlocked());
  QCOMPARE(settings.error(), QString("Settings are busy. Try again."));
  QCOMPARE(settings.language(), "system");
  QCOMPARE(changed.count(), 0);
  SettingsController while_locked(path, directory.filePath("games"));
  QCOMPARE(while_locked.language(), "system");
  writer.unlock();
  QVERIFY(settings.setLanguage("en"));
  QVERIFY(settings.error().isEmpty());
  SettingsController loaded(path, directory.filePath("games"));
  QCOMPARE(loaded.theme(), "dark");
  QCOMPARE(loaded.language(), "en");
}

void CoreTests::ResetRespectsWriterLock() {
  QTemporaryDir directory;
  const QString path = directory.filePath("settings.json");
  QFile file(path);
  const QByteArray external("{\"schemaVersion\":999}");
  QVERIFY(file.open(QIODevice::WriteOnly));
  QCOMPARE(file.write(external), external.size());
  file.close();
  SettingsController settings(path, directory.filePath("games"));
  QVERIFY(settings.storageBlocked());
  QLockFile writer(path + ".lock");
  QVERIFY(writer.tryLock(0));
  QVERIFY(!settings.resetPreferences());
  QVERIFY(settings.storageBlocked());
  QVERIFY(file.open(QIODevice::ReadOnly));
  QCOMPARE(file.readAll(), external);
  file.close();
  writer.unlock();
  QVERIFY(settings.resetPreferences());
  QVERIFY(!settings.storageBlocked());
  QVERIFY(settings.firstRun());
  SettingsController loaded(path, directory.filePath("games"));
  QVERIFY(loaded.error().isEmpty());
  QVERIFY(!loaded.soundChoiceMade());
}

void CoreTests::FirstRunUsesLatestSoundChoice() {
  QTemporaryDir directory;
  const QString path = directory.filePath("settings.json");
  const QString games = directory.filePath("games");
  SettingsController first(path, games);
  SettingsController second(path, games);
  QVERIFY(first.setSoundEnabled(false));
  QVERIFY(!second.soundChoiceMade());
  QVERIFY(second.completeFirstRun());
  QVERIFY(!second.firstRun());
  QVERIFY(first.resetPreferences());
  QVERIFY(!second.completeFirstRun());
  QVERIFY(second.firstRun());
  QVERIFY(!second.soundChoiceMade());
}

void CoreTests::InstanceModelHasRealEmptyStateAndRoles() {
  ExpectHeadlessGuiProbe();
  InstanceModel model;
  QAbstractItemModelTester tester(
      &model, QAbstractItemModelTester::FailureReportingMode::QtTest);
  QCOMPARE(model.count(), 0);
  QCOMPARE(model.rowCount(), 0);
  QVERIFY(!model.data({}, InstanceModel::kNameRole).isValid());
  QSignalSpy changed(&model, &InstanceModel::countChanged);
  QVERIFY(model.ReplaceEntries({{"test-id", "Test instance", "1.21"}}));
  QCOMPARE(changed.count(), 1);
  QCOMPARE(model.count(), 1);
  QCOMPARE(model.data(model.index(0), InstanceModel::kIdRole).toString(),
           "test-id");
  QCOMPARE(model.data(model.index(0), InstanceModel::kNameRole).toString(),
           "Test instance");
  QCOMPARE(model.data(model.index(0), InstanceModel::kVersionRole).toString(),
           "1.21");
  QCOMPARE(model.rowCount(model.index(0)), 0);
  QVERIFY(!model.data(model.index(0), -99).isValid());
  QVERIFY(
      !model.ReplaceEntries({{"duplicate", "a", ""}, {"duplicate", "b", ""}}));
  QVERIFY(!model.ReplaceEntries({{"", "a", ""}}));
  QCOMPARE(model.count(), 1);
  QVERIFY(model.ReplaceEntries({}));
  QCOMPARE(model.count(), 0);
}

void CoreTests::TaskModelHasRealEmptyStateAndRoles() {
  ExpectHeadlessGuiProbe();
  TaskModel model;
  QAbstractItemModelTester tester(
      &model, QAbstractItemModelTester::FailureReportingMode::QtTest);
  QCOMPARE(model.count(), 0);
  QSignalSpy changed(&model, &TaskModel::countChanged);
  QVERIFY(model.ReplaceEntries(
      {{"test-task", "Test task", domain::TaskState::kRunning}}));
  QCOMPARE(model.count(), 1);
  QCOMPARE(changed.count(), 1);
  QCOMPARE(model.data(model.index(0), TaskModel::kStateRole).toString(),
           "running");
  QCOMPARE(model.roleNames().value(TaskModel::kTitleRole), "title");
  QVERIFY(!model.data({}, TaskModel::kTitleRole).isValid());
  QVERIFY(
      !model.ReplaceEntries({{"", "Test task", domain::TaskState::kFailed}}));
  QVERIFY(!model.ReplaceEntries({{"a", "a"}, {"a", "b"}}));
  QCOMPARE(model.count(), 1);
  QVERIFY(model.ReplaceEntries({}));
  QCOMPARE(model.count(), 0);
}

void CoreTests::FacadeCreatesNoInstancesOrTasks() {
  QTemporaryDir directory;
  ApplicationFacade facade(directory.filePath("settings.json"),
                           directory.filePath("games"));
  QCOMPARE(facade.instances()->count(), 0);
  QCOMPARE(facade.tasks()->count(), 0);
  QVERIFY(!QFile::exists(directory.filePath("settings.json")));
}

#ifdef NARCISSUS_TEST_CATALOGS
void CoreTests::TranslationCatalogsSwitch() {
  QTranslator translator;
  QVERIFY(translator.load(":/i18n/narcissus_zh_CN.qm"));
  QVERIFY(QCoreApplication::installTranslator(&translator));
  QCOMPARE(QCoreApplication::translate("Main", "Home"),
           QString::fromUtf8("首页"));
  QCOMPARE(QCoreApplication::translate("narcissus::qt::SettingsController",
                                       "Settings are busy. Try again."),
           QString::fromUtf8("设置正在使用中，请重试。"));
  QVERIFY(QCoreApplication::removeTranslator(&translator));
  QVERIFY(translator.load(":/i18n/narcissus_en.qm"));
  QVERIFY(QCoreApplication::installTranslator(&translator));
  QCOMPARE(QCoreApplication::translate("Main", "Home"), "Home");
  QVERIFY(QCoreApplication::removeTranslator(&translator));
}
#endif

}  // namespace narcissus::qt

QTEST_GUILESS_MAIN(narcissus::qt::CoreTests)
#include "core_tests.moc"
