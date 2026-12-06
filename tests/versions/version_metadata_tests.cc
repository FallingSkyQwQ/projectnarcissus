// SPDX-License-Identifier: GPL-3.0-only
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTest>
#include <QUuid>
#include <QtConcurrentRun>

#include "qt/versions/artifact_planner.h"
#include "qt/versions/launch_arguments.h"
#include "qt/versions/metadata_parser.h"
#include "qt/versions/metadata_rules.h"
#include "qt/versions/metadata_validation.h"

namespace narcissus::qt {
namespace {
QByteArray Bytes(const QString& path) {
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) return {};
  return file.readAll();
}
QByteArray Hash(const QByteArray& bytes) {
  return QCryptographicHash::hash(bytes, QCryptographicHash::Sha1).toHex();
}
QByteArray Json(const QJsonObject& object) {
  return QJsonDocument(object).toJson(QJsonDocument::Compact);
}
QJsonObject Object(const QByteArray& bytes) {
  return QJsonDocument::fromJson(bytes).object();
}
QJsonObject JsonDownload(const QString& path = {}) {
  QJsonObject object{{"url", "https://libraries.minecraft.net/test.jar"},
                     {"sha1", QString(40, 'a')},
                     {"size", 10}};
  if (!path.isEmpty()) object.insert("path", path);
  return object;
}
QJsonObject Minimal() {
  return {{"id", "test"},
          {"type", "release"},
          {"mainClass", "net.minecraft.client.main.Main"},
          {"downloads", QJsonObject{{"client", JsonDownload()}}},
          {"assetIndex",
           QJsonObject{{"id", "test-assets"},
                       {"url", "https://piston-meta.mojang.com/test.json"},
                       {"sha1", QString(40, 'b')},
                       {"size", 100}}},
          {"libraries", QJsonArray{}},
          {"minecraftArguments",
           "--username ${auth_player_name} --gameDir ${game_directory}"}};
}
VersionResult<VerifiedVersionJson> Verify(const QJsonObject& object,
                                          MetadataLimits limits = {}) {
  const auto bytes = Json(object);
  return MetadataParser::ParseVerifiedVersion(
      bytes, object.value("id").toString(), Hash(bytes), limits);
}
VersionResult<VersionMetadata> Metadata(const QJsonObject& object,
                                        MetadataLimits limits = {}) {
  auto verified = Verify(object, limits);
  if (!verified) return {{}, verified.error};
  return MetadataParser::Resolve(
      object.value("id").toString(),
      {{object.value("id").toString(), verified.value}}, limits);
}
QJsonObject Modern(QJsonArray game,
                   QJsonArray jvm = {"-Djava.library.path=${natives_directory}",
                                     "-cp", "${classpath}"}) {
  auto object = Minimal();
  object.remove("minecraftArguments");
  object.insert("arguments", QJsonObject{{"game", game}, {"jvm", jvm}});
  return object;
}
LaunchEnvironment Environment() {
  LaunchEnvironment environment;
  environment.java_executable = "C:/Program Files/Java 测试/bin/java.exe";
  environment.logging_config_path = "C:/共享资源/assets/log_configs/test.xml";
  environment.game_directory = "C:/游戏目录/with spaces";
  environment.assets_root = "C:/共享资源/assets";
  environment.game_assets = "C:/共享资源/assets/virtual/test-assets";
  environment.natives_directory = "C:/游戏目录/with spaces/natives";
  environment.library_directory = "C:/共享资源/libraries";
  environment.classpath = {"C:/Program Files/测试/a.jar",
                           "C:/游戏目录/client.jar"};
  return environment;
}
QJsonObject Rule(const QString& action, QJsonObject os = {},
                 QJsonObject features = {}) {
  QJsonObject rule{{"action", action}};
  if (!os.isEmpty()) rule.insert("os", os);
  if (!features.isEmpty()) rule.insert("features", features);
  return rule;
}
QStringList Paths(const ArtifactPlan& plan) {
  QStringList paths;
  for (const auto& artifact : plan.artifacts)
    paths.append(artifact.relative_path);
  return paths;
}
QJsonObject Catalogue() {
  QJsonArray entries;
  for (const auto& pair :
       {qMakePair(QString("test"), QString("release")),
        qMakePair(QString("preview"), QString("snapshot"))}) {
    entries.append(
        QJsonObject{{"id", pair.first},
                    {"type", pair.second},
                    {"url", "https://piston-meta.mojang.com/test.json"},
                    {"sha1", QString(40, 'a')},
                    {"time", "2026-12-03T12:29:10+00:00"},
                    {"releaseTime", "2026-12-03T12:29:10Z"}});
  }
  return {{"latest", QJsonObject{{"release", "test"}, {"snapshot", "preview"}}},
          {"versions", entries}};
}
// Independent, insert-based reference for Qt 6.12.1's Windows serializer.
// Tests materialize only this small string, never execute a command or Java.
qsizetype ExpectedWindowsUnits(QString program, const QStringList& arguments) {
  if (program.contains(' ')) program = '"' + program + '"';
  program.replace('/', '\\');
  QString line = program + ' ';
  for (QString argument : arguments) {
    qsizetype quote = argument.indexOf('"');
    while (quote >= 0) {
      argument.insert(quote++, '\\');
      for (qsizetype i = quote - 2; i >= 0 && argument[i] == '\\'; --i) {
        argument.insert(i, '\\');
        ++quote;
      }
      quote = argument.indexOf('"', quote + 1);
    }
    if (argument.isEmpty() || argument.contains(' ') ||
        argument.contains('\t')) {
      qsizetype end = argument.size();
      while (end > 0 && argument[end - 1] == '\\') --end;
      argument.insert(end, '"');
      argument.prepend('"');
    }
    line += ' ' + argument;
  }
  return line.size() + 1;
}
}  // namespace
class VersionMetadataTests : public QObject {
  Q_OBJECT
 private slots:
  void representativeVersions_data();
  void representativeVersions();
  void catalogueValidation();
  void jsonBudgetsAndDuplicates();
  void metadataValidation();
  void inheritanceMerge();
  void inheritanceRejection();
  void rulesAndVersionRanges();
  void malformedRules_data();
  void malformedRules();
  void safePaths_data();
  void safePaths();
  void mavenAndNativePlans();
  void planCollisionsAndBounds();
  void assetPlans();
  void assetRejection();
  void modernArgumentsAndFeatures();
  void legacyArgumentsAndQuotes();
  void placeholdersAndRedaction();
  void offlineIdentity();
  void javaMajors_data();
  void javaMajors();
  void duplicateLibrarySharing();
  void ruleBudgets();
  void argumentEdgeCases();
  void loggingValidationAndMerge();
  void jvmSelectorRejection_data();
  void jvmSelectorRejection();
  void trustedClasspathNormalization();
  void strictIdentityRegression();
  void windowsCommandLineBudget();
  void mismatchedOsVersionRanges();
  void pureConcurrentFunctions();
};
void VersionMetadataTests::representativeVersions_data() {
  QTest::addColumn<QByteArray>("bytes");
  QTest::addColumn<QByteArray>("sha1");
  QTest::addColumn<QString>("id");
  QTest::addColumn<int>("major");
  const auto provenance = Object(
      Bytes(QString(NARCISSUS_VERSION_FIXTURE_ROOT) + "/provenance.json"));
  QCOMPARE(provenance.size(), 10);
  for (auto it = provenance.begin(); it != provenance.end(); ++it) {
    const auto info = it.value().toObject();
    const auto reduced = Bytes(QString(NARCISSUS_VERSION_FIXTURE_ROOT) + '/' +
                               it.key() + ".json");
    QTest::newRow(qPrintable(it.key() + "-reduced"))
        << reduced << info.value("fixture_sha1").toString().toLatin1()
        << it.key() << info.value("java_major").toInt();
    const auto official = Bytes(QString(NARCISSUS_VERSION_OFFICIAL_ROOT) + '/' +
                                it.key() + ".json");
    // Optional local replay of full SHA1-verified official JSON. Checked-in
    // reduced fixtures keep this test entirely offline/portable when absent.
    if (!official.isEmpty())
      QTest::newRow(qPrintable(it.key() + "-official"))
          << official << info.value("source_sha1").toString().toLatin1()
          << it.key() << info.value("java_major").toInt();
  }
}
void VersionMetadataTests::representativeVersions() {
  QFETCH(QByteArray, bytes);
  QFETCH(QByteArray, sha1);
  QFETCH(QString, id);
  QFETCH(int, major);
  QCOMPARE(Hash(bytes), sha1);
  auto verified = MetadataParser::ParseVerifiedVersion(bytes, id, sha1);
  QVERIFY2(bool(verified), verified.error.code.c_str());
  auto resolved = MetadataParser::Resolve(id, {{id, verified.value}});
  QVERIFY2(bool(resolved), resolved.error.code.c_str());
  QCOMPARE(resolved.value.data().java_major, major);
  auto plan = ArtifactPlanner::Build(resolved.value, {});
  QVERIFY2(bool(plan), plan.error.code.c_str());
  QVERIFY(plan.value.artifacts.size() >= 2);
  for (const auto& artifact : plan.value.artifacts) {
    QVERIFY(SafeMetadataPath(artifact.relative_path));
    QVERIFY(!artifact.requires_integrity_resolution);
    QCOMPARE(artifact.sha1.size(), 40);
    QVERIFY(artifact.size >= 0);
    if (artifact.native_handling == NativeHandling::kExtractLegacy)
      QVERIFY(!plan.value.classpath.contains(artifact.relative_path));
    if (artifact.native_handling == NativeHandling::kOnClasspath)
      QVERIFY(plan.value.classpath.contains(artifact.relative_path));
  }
  auto environment = Environment();
  environment.classpath.clear();
  for (const auto& path : plan.value.classpath)
    environment.classpath.append("C:/版本 目录/" + path);
  const auto raw_logging =
      Object(bytes).value("logging").toObject().value("client");
  QCOMPARE(resolved.value.data().logging_client.has_value(),
           raw_logging.isObject());
  if (resolved.value.data().logging_client) {
    const auto& logging = *resolved.value.data().logging_client;
    const auto original = raw_logging.toObject();
    QCOMPARE(logging.type, original.value("type").toString());
    QCOMPARE(logging.argument, original.value("argument").toString());
    QCOMPARE(logging.file_id,
             original.value("file").toObject().value("id").toString());
    const QString path = "assets/log_configs/" + logging.file_id;
    QCOMPARE(logging.file.path, path);
    int count = 0;
    for (const auto& artifact : plan.value.artifacts) {
      if (artifact.kind != ArtifactKind::kLoggingConfig) continue;
      ++count;
      QCOMPARE(artifact.relative_path, path);
      QCOMPARE(artifact.sha1, original.value("file")
                                  .toObject()
                                  .value("sha1")
                                  .toString()
                                  .toLatin1());
      QCOMPARE(artifact.size,
               original.value("file").toObject().value("size").toInteger());
      QVERIFY(!plan.value.classpath.contains(path));
    }
    QCOMPARE(count, 1);
    environment.logging_config_path = "C:/共享资源/" + path;
    const auto xml_path =
        QDir(QString(NARCISSUS_VERSION_OFFICIAL_ROOT))
            .filePath("../logging-fixtures/" + logging.file_id);
    if (QFile::exists(xml_path)) {
      const auto xml = Bytes(xml_path);
      QCOMPARE(qint64(xml.size()), logging.file.size);
      QCOMPARE(Hash(xml), logging.file.sha1);
    }
  }
  auto identity = MinecraftOfflineIdentity("Test_Player");
  auto arguments =
      LaunchArgumentBuilder::Build(resolved.value, environment, identity.value);
  QVERIFY2(bool(arguments), arguments.error.code.c_str());
  QCOMPARE(arguments.value.required_java_major, major);
  QCOMPARE(arguments.value.java_executable, environment.java_executable);
  QVERIFY(arguments.value.windows_command_line_utf16_units <= 32767);
  if (resolved.value.data().logging_client)
    QCOMPARE(arguments.value.jvm.count("-Dlog4j.configurationFile=" +
                                       environment.logging_config_path),
             1);
  QVERIFY(arguments.value.process_arguments.contains(
      resolved.value.data().main_class));
  QVERIFY(arguments.value.jvm.contains(environment.classpath.join(';')));
  QVERIFY(arguments.value.game.contains(environment.game_directory) ||
          id == "rd-132211");
  if (major == 25) {
    QVERIFY(arguments.value.jvm.contains("-XX:+UseZGC"));
    QVERIFY(!arguments.value.jvm.contains("-XX:+UseG1GC"));
    environment.rules.os_version = "10.0.17133";
    auto older = LaunchArgumentBuilder::Build(resolved.value, environment,
                                              identity.value);
    QVERIFY(bool(older));
    QVERIFY(older.value.jvm.contains("-XX:+UseG1GC"));
    QVERIFY(!older.value.jvm.contains("-XX:+UseZGC"));
  }
  auto again = ArtifactPlanner::Build(resolved.value, {});
  QCOMPARE(Paths(again.value), Paths(plan.value));
}
void VersionMetadataTests::catalogueValidation() {
  const auto catalogue = Catalogue();
  auto parsed = MetadataParser::ParseCatalogue(Json(catalogue));
  QVERIFY(bool(parsed));
  QCOMPARE(parsed.value.entries.size(), 2);
  QCOMPARE(parsed.value.latest_release, "test");
  QCOMPARE(parsed.value.entries[0].release_time.date(), QDate(2026, 12, 3));
  for (const auto& key : {"id", "type", "url", "sha1", "time", "releaseTime"}) {
    auto bad = catalogue;
    auto entries = bad.value("versions").toArray();
    auto entry = entries[0].toObject();
    entry.insert(key, "invalid");
    entries[0] = entry;
    bad.insert("versions", entries);
    QVERIFY(!MetadataParser::ParseCatalogue(Json(bad)));
  }
  for (const auto& url :
       {"http://host/a", "file:///C:/a", "/relative", "https:///a",
        "https://user:password@host/a", "https://host/a?access_token=secret",
        "https://host/a#part", "https://host/a\\b"}) {
    auto bad = catalogue;
    auto entries = bad.value("versions").toArray();
    auto entry = entries[0].toObject();
    entry.insert("url", url);
    entries[0] = entry;
    bad.insert("versions", entries);
    QVERIFY(!MetadataParser::ParseCatalogue(Json(bad)));
  }
  for (const auto& duplicate : {"test", "TEST"}) {
    auto bad = catalogue;
    auto entries = bad.value("versions").toArray();
    auto entry = entries[0].toObject();
    entry.insert("id", duplicate);
    entries.append(entry);
    bad.insert("versions", entries);
    QVERIFY(!MetadataParser::ParseCatalogue(Json(bad)));
  }
  auto bad = catalogue;
  bad.insert("latest",
             QJsonObject{{"release", "missing"}, {"snapshot", "preview"}});
  QVERIFY(!MetadataParser::ParseCatalogue(Json(bad)));
  MetadataLimits limits;
  limits.max_catalogue_entries = 1;
  QVERIFY(!MetadataParser::ParseCatalogue(Json(catalogue), limits));
}
void VersionMetadataTests::jsonBudgetsAndDuplicates() {
  const auto bytes = Json(Minimal());
  for (const auto& json :
       {QByteArray(R"({"id":"test","id":"test"})"),
        QByteArray(R"({"id":"test","\u0069d":"test"})"),
        QByteArray(R"({"id":"test","nested":{"x":1,"x":2}})"),
        QByteArray(R"({"id":"test","nested":[{"x":1,"x":2}]})"),
        QByteArray(R"({"id":"test",})"), QByteArray("[]"),
        QByteArray("{\"id\":\"\xff\"}")})
    QVERIFY(!MetadataParser::ParseVerifiedVersion(json, "test", Hash(json)));
  MetadataLimits limits;
  limits.max_json_bytes = bytes.size() - 1;
  QVERIFY(!MetadataParser::ParseVerifiedVersion(bytes, "test", Hash(bytes),
                                                limits));
  limits = {};
  limits.max_json_depth = 1;
  QVERIFY(!MetadataParser::ParseVerifiedVersion(bytes, "test", Hash(bytes),
                                                limits));
  limits = {};
  limits.max_json_nodes = 2;
  QVERIFY(!MetadataParser::ParseVerifiedVersion(bytes, "test", Hash(bytes),
                                                limits));
  limits = {};
  limits.max_json_depth = 9999;
  QVERIFY(!MetadataParser::ParseVerifiedVersion(bytes, "test", Hash(bytes),
                                                limits));
  QByteArray deep = "{\"id\":\"test\",\"nested\":";
  deep += QByteArray(60, '[') + "0" + QByteArray(60, ']') + '}';
  QVERIFY(!MetadataParser::ParseVerifiedVersion(deep, "test", Hash(deep)));
}
void VersionMetadataTests::metadataValidation() {
  auto valid = Minimal();
  QVERIFY(bool(Metadata(valid)));
  const auto bytes = Json(valid);
  QVERIFY(
      !MetadataParser::ParseVerifiedVersion(bytes, "different", Hash(bytes)));
  QVERIFY(!MetadataParser::ParseVerifiedVersion(bytes, "test",
                                                QByteArray(40, '0')));
  QVERIFY(!MetadataParser::ParseVerifiedVersion(bytes, "test", {}));
  for (const auto& main :
       {"", "net..Main", "net.Main --token secret", "net/Main", "--Main"}) {
    auto bad = valid;
    bad.insert("mainClass", main);
    QVERIFY(!Verify(bad));
  }
  for (const auto& major : {QJsonValue(0), QJsonValue(-1), QJsonValue(17.5),
                            QJsonValue("21"), QJsonValue(256)}) {
    auto bad = valid;
    bad.insert("javaVersion", QJsonObject{{"majorVersion", major}});
    QVERIFY(!Verify(bad));
  }
  for (const auto& field :
       {"mainClass", "downloads", "assetIndex", "minecraftArguments", "type"}) {
    auto bad = valid;
    bad.remove(field);
    QVERIFY(!Verify(bad));
  }
  auto bad = valid;
  bad.insert("downloads",
             QJsonObject{{"client", QJsonObject{{"url", "https://host/client"},
                                                {"sha1", QString(40, 'a')},
                                                {"size", -1}}}});
  QVERIFY(!Verify(bad));
  bad = valid;
  bad.insert("arguments",
             QJsonObject{{"game", QJsonArray{QJsonObject{
                                      {"rules", QJsonArray{Rule("bad")}},
                                      {"value", "unused"}}}}});
  QVERIFY(!Verify(bad));
}
void VersionMetadataTests::inheritanceMerge() {
  auto base = Modern({"--base", "${auth_player_name}"});
  base.insert("id", "base");
  base.insert("javaVersion",
              QJsonObject{{"majorVersion", 17}, {"component", "gamma"}});
  base.insert("libraries", QJsonArray{QJsonObject{{"name", "g:a:1"}},
                                      QJsonObject{{"name", "g:keep:1"}}});
  auto args = base.value("arguments").toObject();
  args.insert("default-user-jvm", QJsonArray{"-Xmx2G"});
  base.insert("arguments", args);
  QJsonObject patch{
      {"id", "child"},
      {"inheritsFrom", "base"},
      {"mainClass", "example.Child"},
      {"javaVersion", QJsonObject{{"majorVersion", 21}}},
      {"libraries",
       QJsonArray{QJsonObject{{"name", "g:a:2"}},
                  QJsonObject{{"name", "g:new:1:classifier@zip"}}}},
      {"arguments", QJsonObject{{"jvm", QJsonArray{"-Dpatch=true"}},
                                {"game", QJsonArray{"--child"}},
                                {"default-user-jvm", QJsonArray{"-Xmx3G"}}}}};
  auto verified_base = Verify(base);
  auto verified_patch = Verify(patch);
  QVERIFY(bool(verified_base));
  QVERIFY(bool(verified_patch));
  auto resolved = MetadataParser::Resolve(
      "child",
      {{"base", verified_base.value}, {"child", verified_patch.value}});
  QVERIFY2(bool(resolved), resolved.error.code.c_str());
  const auto& data = resolved.value.data();
  QCOMPARE(data.id, "child");
  QCOMPARE(data.client_id, "base");
  QCOMPARE(data.client.path, "versions/base/base.jar");
  QCOMPARE(data.main_class, "example.Child");
  QCOMPARE(data.java_major, 21);
  QCOMPARE(data.java_component, "gamma");
  QCOMPARE(data.libraries.size(), 3);
  QCOMPARE(data.libraries[0].coordinate.version, "2");
  QCOMPARE(data.libraries[1].coordinate.artifact, "keep");
  QCOMPARE(data.libraries[2].coordinate.extension, "zip");
  auto built = LaunchArgumentBuilder::Build(
      resolved.value, Environment(), MinecraftOfflineIdentity("Player").value);
  QVERIFY(bool(built));
  QCOMPARE(built.value.game, QStringList({"--base", "Player", "--child"}));
  QVERIFY(built.value.jvm.contains("-Dpatch=true"));
  QVERIFY(built.value.jvm.contains("-Xmx3G"));
  QVERIFY(!built.value.jvm.contains("-Xmx2G"));
  auto plan = ArtifactPlanner::Build(resolved.value, {});
  QVERIFY(bool(plan));
  QVERIFY(plan.value.classpath.contains("versions/base/base.jar"));
  // New client explicitly changes only the client owner, not inherited rules.
  patch.insert("downloads", QJsonObject{{"client", JsonDownload()}});
  verified_patch = Verify(patch);
  resolved = MetadataParser::Resolve(
      "child",
      {{"base", verified_base.value}, {"child", verified_patch.value}});
  QVERIFY(bool(resolved));
  QCOMPARE(resolved.value.data().client.path, "versions/child/child.jar");
  auto legacy = Minimal();
  legacy.insert("id", "base");
  QJsonObject legacy_patch{
      {"id", "child"},
      {"inheritsFrom", "base"},
      {"minecraftArguments", "--child \"${game_directory}\""}};
  auto legacy_base = Verify(legacy);
  auto legacy_child = Verify(legacy_patch);
  resolved = MetadataParser::Resolve(
      "child", {{"base", legacy_base.value}, {"child", legacy_child.value}});
  QVERIFY(bool(resolved));
  built = LaunchArgumentBuilder::Build(
      resolved.value, Environment(), MinecraftOfflineIdentity("Player").value);
  QCOMPARE(built.value.game,
           QStringList({"--child", Environment().game_directory}));
}
void VersionMetadataTests::inheritanceRejection() {
  auto a = Verify(QJsonObject{{"id", "a"}, {"inheritsFrom", "b"}});
  auto b = Verify(QJsonObject{{"id", "b"}, {"inheritsFrom", "a"}});
  QVERIFY(bool(a));
  QVERIFY(bool(b));
  auto result = MetadataParser::Resolve("a", {{"a", a.value}, {"b", b.value}});
  QCOMPARE(result.error.code, std::string("versions.inheritance.cycle"));
  auto self = Verify(QJsonObject{{"id", "self"}, {"inheritsFrom", "self"}});
  QVERIFY(!MetadataParser::Resolve("self", {{"self", self.value}}));
  result = MetadataParser::Resolve("a", {{"a", a.value}});
  QCOMPARE(result.error.code, std::string("versions.inheritance.missing"));
  QVERIFY(!MetadataParser::Resolve("a", {{"a", VerifiedVersionJson{}}}));
  QVERIFY(!MetadataParser::Resolve("a", {{"a", b.value}}));
  auto base = Minimal();
  base.insert("id", "base");
  auto verified_base = Verify(base);
  auto patch = Verify(QJsonObject{{"id", "child"}, {"inheritsFrom", "base"}});
  MetadataLimits limits;
  limits.max_inheritance_depth = 1;
  result = MetadataParser::Resolve(
      "child", {{"base", verified_base.value}, {"child", patch.value}}, limits);
  QCOMPARE(result.error.code, std::string("versions.inheritance.depth"));
  // A malformed patch is never accepted merely because another patch would
  // replace its unsafe URL/rule or correct its identity/Java requirement.
  QVERIFY(
      !Verify(QJsonObject{{"id", "a"},
                          {"inheritsFrom", "b"},
                          {"javaVersion", QJsonObject{{"majorVersion", 0}}}}));
  QVERIFY(!Verify(QJsonObject{
      {"id", "a"}, {"inheritsFrom", "b"}, {"mainClass", "bad class"}}));
  auto wide = Modern({"one", "two"});
  wide.insert("id", "base");
  verified_base = Verify(wide);
  patch = Verify(QJsonObject{
      {"id", "child"},
      {"inheritsFrom", "base"},
      {"arguments", QJsonObject{{"game", QJsonArray{"three", "four"}}}}});
  limits = {};
  limits.max_arguments = 3;
  QVERIFY(!MetadataParser::Resolve(
      "child", {{"base", verified_base.value}, {"child", patch.value}},
      limits));
}
void VersionMetadataTests::rulesAndVersionRanges() {
  RuleEnvironment environment;
  auto absent = ParseMetadataRules(QJsonValue(QJsonValue::Undefined));
  auto empty = ParseMetadataRules(QJsonArray{});
  QVERIFY(RulesAllow(absent.value, environment).value);
  QVERIFY(!RulesAllow(empty.value, environment).value);
  auto rules = ParseMetadataRules(
      QJsonArray{Rule("allow"), Rule("disallow", {{"name", "windows"}}),
                 Rule("allow", {{"name", "windows"}, {"version", "^10\\."}},
                      {{"flag", true}})});
  QVERIFY(bool(rules));
  QVERIFY(!RulesAllow(rules.value, environment).value);
  environment.features.insert("flag", true);
  QVERIFY(RulesAllow(rules.value, environment).value);
  environment.os = LaunchOs::kLinux;
  QVERIFY(RulesAllow(rules.value, environment).value);
  rules =
      ParseMetadataRules(QJsonArray{Rule("allow", {}, {{"unknown", false}})});
  QVERIFY(RulesAllow(rules.value, environment).value);
  environment.os = LaunchOs::kWindows;
  for (const auto& range : {QJsonObject{{"min", "10.0.17134"}},
                            QJsonObject{{"max", "10.0.17134"}}}) {
    rules = ParseMetadataRules(QJsonArray{
        Rule("allow", {{"name", "windows"}, {"versionRange", range}})});
    QVERIFY(bool(rules));
    environment.os_version = "10.0.17134";
    QCOMPARE(RulesAllow(rules.value, environment).value, range.contains("min"));
    environment.os_version = "10.0.17133";
    QCOMPARE(RulesAllow(rules.value, environment).value, range.contains("max"));
    environment.os_version = "10.0.17134.1";
    QCOMPARE(RulesAllow(rules.value, environment).value, range.contains("min"));
  }
  rules = ParseMetadataRules(QJsonArray{Rule("allow", {{"arch", "^amd64$"}})});
  QVERIFY(RulesAllow(rules.value, environment).value);
  environment.os_arch = "x86";
  QVERIFY(!RulesAllow(rules.value, environment).value);
  // Multiple overlapping repetitions are evaluated by bounded DP, not PCRE
  // backtracking. Official regex semantics remain substring unless anchored.
  environment.os_version = "10.0.19045";
  for (const auto& regex :
       {"^10\\..*$", "10[.]0[.][0-9]+", "^1?0?0?$", "[0-9]{2}[.]0"}) {
    rules = ParseMetadataRules(QJsonArray{Rule("allow", {{"version", regex}})});
    QVERIFY(bool(rules));
    QCOMPARE(RulesAllow(rules.value, environment).value,
             QString(regex) != "^1?0?0?$");
  }
  auto malformed = environment;
  malformed.os_version = QString(129, 'x');
  QVERIFY(!RulesAllow(rules.value, malformed));
}
void VersionMetadataTests::malformedRules_data() {
  QTest::addColumn<QJsonValue>("json");
  const QList<QJsonValue> invalid{
      QJsonValue::Null,
      QJsonObject{},
      QJsonArray{3},
      QJsonArray{QJsonObject{}},
      QJsonArray{Rule("maybe")},
      QJsonArray{QJsonObject{{"action", "allow"}, {"unknown", true}}},
      QJsonArray{Rule("allow", {{"name", "win32"}})},
      QJsonArray{Rule("allow", {{"arch", 64}})},
      QJsonArray{Rule("allow", {{"version", "["}})},
      QJsonArray{Rule("allow", {{"version", "(a+)+$"}})},
      QJsonArray{Rule("allow", {{"version", "\\1"}})},
      QJsonArray{Rule("allow", {{"name", "linux"}}, {{"feature", "true"}})},
      QJsonArray{
          Rule("allow", {{"versionRange", QJsonObject{{"min", "10.x"}}}})},
      QJsonArray{Rule("allow", {{"versionRange",
                                 QJsonObject{{"min", "10"}, {"max", "9"}}}})},
      QJsonArray{Rule("allow", {{"versionRange", QJsonObject{}}})},
      QJsonArray{Rule("allow", {{"versionRange", QJsonObject{{"min", 10}}}})},
      QJsonArray{Rule("allow", {{"versionRange",
                                 QJsonObject{{"min", "10"}, {"max", "10"}}}})},
      QJsonArray{QJsonObject{{"action", "allow"}, {"os", "windows"}}},
      QJsonArray{QJsonObject{{"action", "allow"}, {"features", QJsonArray{}}}}};
  for (qsizetype i = 0; i < invalid.size(); ++i)
    QTest::newRow(qPrintable(QString::number(i))) << invalid[i];
}
void VersionMetadataTests::malformedRules() {
  QFETCH(QJsonValue, json);
  auto parsed = ParseMetadataRules(json);
  QVERIFY(!parsed);
  QVERIFY(bool(parsed.error));
  auto bad =
      Modern({QJsonObject{{"rules", json}, {"value", "${auth_access_token}"}}});
  QVERIFY(!Verify(bad));
}
void VersionMetadataTests::safePaths_data() {
  QTest::addColumn<QString>("path");
  QTest::addColumn<bool>("safe");
  const QStringList unsafe{
      "",           ".",           "..",         "../x",         "a/../b",
      "/x",         "C:/x",        "C:x",        "\\\\?\\C:\\x", "a\\b",
      "NUL",        "foo/NUL.txt", "COM1.zip",   "COM¹",         "LPT²",
      "CONIN$.txt", "CONOUT$",     "CLOCK$",     "a//b",         "a/",
      "a.",         "a ",          "A/x:stream", "x|y",          "a\nb",
      "a/./b",      "a?b",         "a<b"};
  for (qsizetype i = 0; i < unsafe.size(); ++i)
    QTest::newRow(qPrintable("unsafe-" + QString::number(i)))
        << unsafe[i] << false;
  QTest::newRow("nul") << QString("a") + QChar::Null + "b" << false;
  QTest::newRow("long-part") << QString(256, 'a') << false;
  QTest::newRow("long-path") << QString("a/").repeated(600) + 'b' << false;
  for (const auto& path :
       {"org/lwjgl/lwjgl/3.3.1/lwjgl.jar", "assets/objects/ab/abcdef",
        "音效/路径 space.ogg", "conifer.txt", "COM10.jar"})
    QTest::newRow(path) << QString(path) << true;
}
void VersionMetadataTests::safePaths() {
  QFETCH(QString, path);
  QFETCH(bool, safe);
  QCOMPARE(SafeMetadataPath(path), safe);
  auto object = Minimal();
  object.insert(
      "libraries",
      QJsonArray{QJsonObject{
          {"name", "g:a:1"},
          {"downloads", QJsonObject{{"artifact", JsonDownload(path)}}}}});
  // Empty download.path is deliberately supplied, not interpreted as missing.
  if (path.isEmpty()) {
    auto lib = object.value("libraries").toArray()[0].toObject();
    auto downloads = lib.value("downloads").toObject();
    auto artifact = downloads.value("artifact").toObject();
    artifact.insert("path", "");
    downloads.insert("artifact", artifact);
    lib.insert("downloads", downloads);
    object.insert("libraries", QJsonArray{lib});
  }
  QCOMPARE(bool(Verify(object)), safe);
}
void VersionMetadataTests::mavenAndNativePlans() {
  auto coordinate =
      ParseMavenCoordinate("com.example:artifact:1.2.3:classifier@zip");
  QVERIFY(bool(coordinate));
  QCOMPARE(coordinate.value.RelativePath(),
           "com/example/artifact/1.2.3/artifact-1.2.3-classifier.zip");
  QCOMPARE(coordinate.value.MergeKey(), "com.example:artifact:classifier@zip");
  for (const auto& name :
       {"a:b", "a:b:c:d:e", "a:b:../x", "a..b:c:d", "a:b:c@../jar",
        "a:b:c@jar@zip", "a:b:c:", "CON:a:1"})
    QVERIFY(!ParseMavenCoordinate(name));
  auto object = Minimal();
  object.insert(
      "libraries",
      QJsonArray{
          QJsonObject{{"name", "com.example:plain:1"},
                      {"url", "https://repo.example/maven/"}},
          QJsonObject{
              {"name", "com.example:platform:1"},
              {"natives", QJsonObject{{"windows", "natives-windows-${arch}"}}},
              {"extract", QJsonObject{{"exclude", QJsonArray{"META-INF/"}}}}},
          QJsonObject{
              {"name", "com.example:modern:1:natives-windows"},
              {"downloads",
               QJsonObject{{"artifact", JsonDownload("modern/native.jar")}}},
              {"rules", QJsonArray{Rule("allow", {{"name", "windows"}})}}}});
  auto metadata = Metadata(object);
  QVERIFY2(bool(metadata), metadata.error.code.c_str());
  RuleEnvironment environment;
  auto plan = ArtifactPlanner::Build(metadata.value, environment);
  QVERIFY(bool(plan));
  QVERIFY(Paths(plan.value)
              .contains("libraries/com/example/platform/1/"
                        "platform-1-natives-windows-64.jar"));
  QVERIFY(!Paths(plan.value)
               .contains("libraries/com/example/platform/1/"
                         "platform-1-natives-windows-32.jar"));
  QVERIFY(plan.value.classpath.contains("libraries/modern/native.jar"));
  QCOMPARE(plan.value.artifacts[0].url.toString(),
           "https://repo.example/maven/com/example/plain/1/plain-1.jar");
  QVERIFY(plan.value.artifacts[0].requires_integrity_resolution);
  QCOMPARE(plan.value.artifacts[0].size, qint64(-1));
  QCOMPARE(plan.value.artifacts[1].native_handling,
           NativeHandling::kExtractLegacy);
  QCOMPARE(plan.value.artifacts[1].extract_excludes, QStringList{"META-INF/"});
  QCOMPARE(plan.value.artifacts[2].native_handling,
           NativeHandling::kOnClasspath);
  environment.architecture = LaunchArchitecture::kX86;
  environment.os_arch = "x86";
  plan = ArtifactPlanner::Build(metadata.value, environment);
  QVERIFY(Paths(plan.value)
              .contains("libraries/com/example/platform/1/"
                        "platform-1-natives-windows-32.jar"));
  environment.os = LaunchOs::kLinux;
  plan = ArtifactPlanner::Build(metadata.value, environment);
  QVERIFY(bool(plan));
  QVERIFY(!plan.value.classpath.contains("libraries/modern/native.jar"));
  QCOMPARE(NativeArchBits(LaunchArchitecture::kX64), "64");
  QCOMPARE(NativeArchBits(LaunchArchitecture::kX86), "32");
  // A mapping is not silently ignored when a selected classifier is absent.
  object.insert(
      "libraries",
      QJsonArray{QJsonObject{
          {"name", "g:platform:1"},
          {"natives", QJsonObject{{"windows", "natives-windows-${arch}"}}},
          {"downloads",
           QJsonObject{{"classifiers",
                        QJsonObject{{"natives-windows-32",
                                     JsonDownload("native-32.jar")}}}}}}});
  metadata = Metadata(object);
  QVERIFY(bool(metadata));
  QVERIFY(!ArtifactPlanner::Build(metadata.value, {}));
}
void VersionMetadataTests::planCollisionsAndBounds() {
  for (const auto& paths :
       {QStringList{"A/x.jar", "a/y.jar"}, QStringList{"a.jar", "A.jar"},
        QStringList{"a", "a/x.jar"}, QStringList{"x.jar", "x.jar"},
        QStringList{"音/é.jar", "音/é.jar"}}) {
    auto object = Minimal();
    QJsonArray libraries;
    for (qsizetype i = 0; i < paths.size(); ++i)
      libraries.append(QJsonObject{
          {"name", "g:lib" + QString::number(i) + ":1"},
          {"downloads", QJsonObject{{"artifact", JsonDownload(paths[i])}}}});
    object.insert("libraries", libraries);
    QVERIFY(!Verify(object));
  }
  auto metadata = Metadata(Minimal());
  MetadataLimits limits;
  limits.max_artifacts = 1;
  QVERIFY(!ArtifactPlanner::Build(metadata.value, {}, limits));
  limits = {};
  limits.max_artifact_bytes = 1;
  QVERIFY(!ArtifactPlanner::Build(metadata.value, {}, limits));
  QVERIFY(!ArtifactPlanner::Build(VersionMetadata{}, {}));
  auto environment = RuleEnvironment{};
  environment.architecture = static_cast<LaunchArchitecture>(99);
  QVERIFY(!ArtifactPlanner::Build(metadata.value, environment));
  auto object = Minimal();
  object.insert(
      "libraries",
      QJsonArray{QJsonObject{
          {"name", "g:a:1"},
          {"downloads", QJsonObject{{"artifact", JsonDownload("a.jar")}}}}});
  metadata = Metadata(object);
  limits = {};
  limits.max_libraries = 1;
  QVERIFY(bool(ArtifactPlanner::Build(metadata.value, {}, limits)));
  object.insert("libraries", QJsonArray{QJsonObject{{"name", "g:a:1"}},
                                        QJsonObject{{"name", "g:b:1"}}});
  metadata = Metadata(object);
  QVERIFY(!ArtifactPlanner::Build(metadata.value, {}, limits));
  auto broken = Minimal();
  broken.insert(
      "libraries",
      QJsonArray{QJsonObject{
          {"name", "g:a:1"},
          {"extract", QJsonObject{{"exclude", QJsonArray{"../unsafe"}}}}}});
  QVERIFY(!Verify(broken));
}
void VersionMetadataTests::assetPlans() {
  const QString hash = QString::fromLatin1(Hash("ab"));
  QJsonObject assets{
      {"virtual", true},
      {"map_to_resources", true},
      {"objects",
       QJsonObject{
           {"sounds/音效.ogg", QJsonObject{{"hash", hash}, {"size", 2}}},
           {"textures/alias.png", QJsonObject{{"hash", hash}, {"size", 2}}}}}};
  const auto bytes = Json(assets);
  auto version = Minimal();
  auto ref = version.value("assetIndex").toObject();
  ref.insert("sha1", QString::fromLatin1(Hash(bytes)));
  ref.insert("size", bytes.size());
  ref.insert("totalSize", 4);
  version.insert("assetIndex", ref);
  auto metadata = Metadata(version);
  QVERIFY(bool(metadata));
  auto index =
      MetadataParser::ParseAssetIndex(bytes, metadata.value.data().asset_index);
  QVERIFY2(bool(index), index.error.code.c_str());
  QVERIFY(index.value.is_virtual());
  QVERIFY(index.value.map_to_resources());
  auto base = ArtifactPlanner::Build(metadata.value, {});
  auto plan = ArtifactPlanner::WithAssets(metadata.value, {}, index.value);
  QVERIFY2(bool(plan), plan.error.code.c_str());
  QCOMPARE(base.value.artifacts.size(), 2);
  QCOMPARE(plan.value.artifacts.size(), 3);
  QCOMPARE(plan.value.asset_projections.size(), 4);
  QCOMPARE(plan.value.legacy_assets_path, "resources");
  QCOMPARE(plan.value.legacy_assets_root, AssetProjectionRoot::kGameDirectory);
  const auto& artifact = plan.value.artifacts.last();
  QCOMPARE(artifact.relative_path,
           "assets/objects/" + hash.left(2) + '/' + hash);
  QCOMPARE(
      artifact.url.toString(),
      "https://resources.download.minecraft.net/" + hash.left(2) + '/' + hash);
  for (const auto& projection : plan.value.asset_projections) {
    QVERIFY(SafeMetadataPath(projection.relative_path));
    QCOMPARE(projection.object_path, artifact.relative_path);
  }
  MetadataLimits limits;
  limits.max_assets = 1;
  QVERIFY(
      !ArtifactPlanner::WithAssets(metadata.value, {}, index.value, limits));
  limits = {};
  limits.max_artifacts = 2;
  QVERIFY(
      !ArtifactPlanner::WithAssets(metadata.value, {}, index.value, limits));
  QVERIFY(
      !ArtifactPlanner::WithAssets(metadata.value, {}, AssetIndexMetadata{}));
  // Mutating a COPY of typed data cannot bypass the verified wrapper.
  auto reference = metadata.value.data().asset_index;
  reference.id = "other";
  QVERIFY(!MetadataParser::ParseAssetIndex(bytes, reference));
  reference = metadata.value.data().asset_index;
  reference.download.size += 1;
  QVERIFY(!MetadataParser::ParseAssetIndex(bytes, reference));
  QVERIFY(!MetadataParser::ParseAssetIndex(bytes + ' ',
                                           metadata.value.data().asset_index));
  assets.remove("map_to_resources");
  auto virtual_bytes = Json(assets);
  ref.insert("sha1", QString::fromLatin1(Hash(virtual_bytes)));
  ref.insert("size", virtual_bytes.size());
  version.insert("assetIndex", ref);
  metadata = Metadata(version);
  index = MetadataParser::ParseAssetIndex(virtual_bytes,
                                          metadata.value.data().asset_index);
  plan = ArtifactPlanner::WithAssets(metadata.value, {}, index.value);
  QCOMPARE(plan.value.legacy_assets_path, "assets/virtual/test-assets");
}
void VersionMetadataTests::assetRejection() {
  const auto valid_asset =
      QJsonObject{{"hash", QString(40, 'a')}, {"size", 10}};
  auto accepts = [](const QJsonObject& object) {
    const auto bytes = Json(object);
    auto version = Minimal();
    auto ref = version.value("assetIndex").toObject();
    ref.insert("sha1", QString::fromLatin1(Hash(bytes)));
    ref.insert("size", bytes.size());
    version.insert("assetIndex", ref);
    auto metadata = Metadata(version);
    return metadata && bool(MetadataParser::ParseAssetIndex(
                           bytes, metadata.value.data().asset_index));
  };
  for (const auto& name :
       {"../x", "A/../b", "C:/x", "NUL.txt", "a\\b", "a:stream", "x/", "x."})
    QVERIFY(
        !accepts(QJsonObject{{"objects", QJsonObject{{name, valid_asset}}}}));
  for (const auto& pair : {qMakePair(QString("A/x"), QString("a/y")),
                           qMakePair(QString("a"), QString("a/x"))})
    QVERIFY(!accepts(
        QJsonObject{{"objects", QJsonObject{{pair.first, valid_asset},
                                            {pair.second, valid_asset}}}}));
  for (const auto& size : {QJsonValue(-1), QJsonValue(1.5), QJsonValue("10"),
                           QJsonValue(5LL * 1024 * 1024 * 1024)}) {
    auto bad = valid_asset;
    bad.insert("size", size);
    QVERIFY(
        !accepts(QJsonObject{{"objects", QJsonObject{{"sound.ogg", bad}}}}));
  }
  auto bad = valid_asset;
  bad.insert("hash", "not-a-sha1");
  QVERIFY(!accepts(QJsonObject{{"objects", QJsonObject{{"sound.ogg", bad}}}}));
  bad = valid_asset;
  bad.insert("size", 11);
  QVERIFY(!accepts(
      QJsonObject{{"objects", QJsonObject{{"a", valid_asset}, {"b", bad}}}}));
  QVERIFY(!accepts(QJsonObject{{"objects", QJsonArray{}}}));
  QVERIFY(
      !accepts(QJsonObject{{"objects", QJsonObject{}}, {"virtual", "true"}}));
  QVERIFY(!accepts(
      QJsonObject{{"objects", QJsonObject{}}, {"map_to_resources", 1}}));
}
void VersionMetadataTests::modernArgumentsAndFeatures() {
  auto object = Modern(
      {"--gameDir", "${game_directory}", "literal with spaces",
       "\"literal quoted\"",
       QJsonObject{
           {"rules", QJsonArray{Rule("allow", {}, {{"is_demo_user", true}})}},
           {"value", "--demo"}},
       QJsonObject{
           {"rules",
            QJsonArray{Rule("allow", {}, {{"has_custom_resolution", true}})}},
           {"value", QJsonArray{"--width", "${resolution_width}", "--height",
                                "${resolution_height}"}}},
       QJsonObject{
           {"rules",
            QJsonArray{Rule("allow", {}, {{"has_quick_plays_support", true}})}},
           {"value", QJsonArray{"--quickPlayPath", "${quickPlayPath}"}}},
       QJsonObject{
           {"rules", QJsonArray{Rule("allow", {},
                                     {{"is_quick_play_singleplayer", true}})}},
           {"value", QJsonArray{"--quickPlaySingleplayer",
                                "${quickPlaySingleplayer}"}}}});
  auto metadata = Metadata(object);
  QVERIFY(bool(metadata));
  auto environment = Environment();
  auto identity = MinecraftOfflineIdentity("Player_1").value;
  environment.rules.features.insert("is_demo_user", true);  // Typed false wins.
  environment.rules.features.insert("has_custom_resolution", true);
  auto arguments =
      LaunchArgumentBuilder::Build(metadata.value, environment, identity);
  QVERIFY(bool(arguments));
  QCOMPARE(arguments.value.game,
           QStringList({"--gameDir", environment.game_directory,
                        "literal with spaces", "\"literal quoted\""}));
  QVERIFY(arguments.value.jvm.contains(environment.classpath.join(';')));
  environment.demo = true;
  environment.resolution = QSize(1280, 720);
  environment.quick_play =
      QuickPlay{"C:/游戏目录/quick play.json", "世界 with spaces", {}, {}};
  arguments =
      LaunchArgumentBuilder::Build(metadata.value, environment, identity);
  QVERIFY(bool(arguments));
  QVERIFY(arguments.value.game.contains("--demo"));
  const int width = arguments.value.game.indexOf("--width");
  QCOMPARE(arguments.value.game[width + 1], "1280");
  QCOMPARE(
      arguments.value
          .game[arguments.value.game.indexOf("--quickPlaySingleplayer") + 1],
      "世界 with spaces");
  QCOMPARE(
      arguments.value.game[arguments.value.game.indexOf("--quickPlayPath") + 1],
      environment.quick_play->path);
  environment.quick_play->multiplayer = "localhost:25565";
  QVERIFY(!LaunchArgumentBuilder::Build(metadata.value, environment, identity));
  environment.quick_play.reset();
  environment.resolution = QSize(-1, 10);
  QVERIFY(!LaunchArgumentBuilder::Build(metadata.value, environment, identity));
  environment = Environment();
  environment.user_jvm_arguments = QStringList{"-Xmx3G", "-XX:+UseG1GC"};
  arguments =
      LaunchArgumentBuilder::Build(metadata.value, environment, identity);
  QVERIFY(bool(arguments));
  QVERIFY(arguments.value.jvm.contains("-Xmx3G"));
  QVERIFY(arguments.value.jvm.contains("-XX:+UseG1GC"));
  QVERIFY(arguments.value.jvm.contains(environment.classpath.join(';')));
  environment.rules.os = LaunchOs::kLinux;
  environment.java_executable = "/opt/java/bin/java";
  environment.game_directory = "/home/用户/game path";
  environment.assets_root = "/home/assets";
  environment.game_assets = "/home/assets/virtual/test-assets";
  environment.natives_directory = "/home/natives";
  environment.library_directory = "/home/libraries";
  environment.classpath = {"/home/a b.jar", "/home/测试.jar"};
  arguments =
      LaunchArgumentBuilder::Build(metadata.value, environment, identity);
  QVERIFY(bool(arguments));
  QVERIFY(arguments.value.jvm.contains("/home/a b.jar:/home/测试.jar"));
  environment.classpath.append("/home/with:colon.jar");
  QVERIFY(!LaunchArgumentBuilder::Build(metadata.value, environment, identity));
}
void VersionMetadataTests::legacyArgumentsAndQuotes() {
  const QString source =
      R"(--name "${auth_player_name}" --dir ${game_directory} --assets '${game_assets}' --literal "C:\Program Files\游戏\client.jar" --empty "" --mixed pre"two words"post)";
  auto tokens = TokenizeLegacyArguments(source);
  QVERIFY(bool(tokens));
  QCOMPARE(tokens.value[3], "${game_directory}");
  QCOMPARE(tokens.value[tokens.value.indexOf("--literal") + 1],
           "C:\\Program Files\\游戏\\client.jar");
  QCOMPARE(tokens.value[tokens.value.indexOf("--empty") + 1], "");
  QCOMPARE(tokens.value.last(), "pretwo wordspost");
  QVERIFY(!TokenizeLegacyArguments("--dir \"unclosed"));
  QVERIFY(!TokenizeLegacyArguments("--dir 'unclosed"));
  QCOMPARE(TokenizeLegacyArguments("a\\ b").value, QStringList{"a b"});
  auto object = Minimal();
  object.insert("minecraftArguments", source);
  auto metadata = Metadata(object);
  QVERIFY(bool(metadata));
  auto environment = Environment();
  environment.game_directory += "/";
  auto arguments = LaunchArgumentBuilder::Build(
      metadata.value, environment, MinecraftOfflineIdentity("Player").value);
  QVERIFY(bool(arguments));
  QCOMPARE(arguments.value.game[3], environment.game_directory);
  QCOMPARE(arguments.value.game[5], environment.game_assets);
  QCOMPARE(arguments.value.game.size(), tokens.value.size());
  QVERIFY(arguments.value.jvm.contains("-Djava.library.path=" +
                                       environment.natives_directory));
  // `${game_assets}` cannot guess whether the verified index is virtual or
  // mapped to resources. An installer supplies the chosen projection path.
  environment.game_assets.clear();
  QVERIFY(!LaunchArgumentBuilder::Build(
      metadata.value, environment, MinecraftOfflineIdentity("Player").value));
  MetadataLimits limits;
  limits.max_arguments = 1;
  QVERIFY(!TokenizeLegacyArguments("one two", limits));
}
void VersionMetadataTests::placeholdersAndRedaction() {
  auto identity = MinecraftOfflineIdentity("Player").value;
  identity.kind = LaunchIdentityKind::kMicrosoft;
  identity.access_token = "fixture-sensitive-credential-never-log";
  identity.client_id = "fixture-client";
  identity.xuid = "12345";
  auto environment = Environment();
  auto metadata = Metadata(Modern({"--accessToken", "${auth_access_token}",
                                   "--unknown", "${not_supported}"}));
  auto failed =
      LaunchArgumentBuilder::Build(metadata.value, environment, identity);
  QVERIFY(!failed);
  QVERIFY(failed.value.process_arguments.isEmpty());
  QCOMPARE(failed.error.code, std::string("versions.arguments.placeholder"));
  QVERIFY(!QString::fromStdString(failed.error.message)
               .contains(identity.access_token));
  QVERIFY(failed.error.context.empty());
  metadata = Metadata(Modern(
      {QJsonObject{{"rules", QJsonArray{Rule("allow", {{"name", "linux"}})}},
                   {"value", "${unknown_inactive}"}},
       "${game_directory}", "${auth_session}", "${auth_uuid}", "${user_type}",
       "${clientid}", "${auth_xuid}"}));
  environment.game_directory = "C:/dir/${not_reinterpreted} with spaces";
  auto arguments =
      LaunchArgumentBuilder::Build(metadata.value, environment, identity);
  QVERIFY(bool(arguments));
  QCOMPARE(arguments.value.game[0], environment.game_directory);
  QVERIFY(arguments.value.game[1].startsWith("token:"));
  QCOMPARE(arguments.value.game[3], "msa");
  QCOMPARE(arguments.value.game[4], "fixture-client");
  QCOMPARE(arguments.value.game[5], "12345");
  auto offline = MinecraftOfflineIdentity("Player").value;
  arguments =
      LaunchArgumentBuilder::Build(metadata.value, environment, offline);
  QVERIFY(bool(arguments));
  QCOMPARE(arguments.value.game[1], "0");
  QCOMPARE(arguments.value.game[3], "legacy");
  auto fake = offline;
  fake.kind = LaunchIdentityKind::kMicrosoft;
  QVERIFY(!LaunchArgumentBuilder::Build(metadata.value, environment, fake));
  fake = offline;
  fake.access_token = "not-zero";
  QVERIFY(!LaunchArgumentBuilder::Build(metadata.value, environment, fake));
  for (const auto& placeholder :
       {"${unfinished", "${}", "${unknown}", "${game_directory}${unknown}"}) {
    metadata = Metadata(Modern({placeholder}));
    QVERIFY(bool(metadata));
    QVERIFY(
        !LaunchArgumentBuilder::Build(metadata.value, environment, offline));
  }
  metadata = Metadata(Modern({"${game_directory}"}));
  environment.classpath[0] = "C:/with;separator.jar";
  QVERIFY(!LaunchArgumentBuilder::Build(metadata.value, environment, offline));
}
void VersionMetadataTests::offlineIdentity() {
  auto notch = MinecraftOfflineIdentity("Notch");
  QVERIFY(bool(notch));
  QCOMPARE(notch.value.uuid, "b50ad385-829d-3141-a216-7e7d7539ba7f");
  QCOMPARE(notch.value.access_token, "0");
  QCOMPARE(notch.value.user_properties, "{}");
  QCOMPARE(notch.value.kind, LaunchIdentityKind::kOffline);
  QCOMPARE(QUuid(notch.value.uuid).version(), QUuid::Name);
  QCOMPARE(QUuid(notch.value.uuid).variant(), QUuid::DCE);
  QVERIFY(MinecraftOfflineIdentity("notch").value.uuid != notch.value.uuid);
  for (const auto& name :
       {"", "a name", "名字", "a-b", "a.b", "abcdefghijklmnopq", "../a"})
    QVERIFY(!MinecraftOfflineIdentity(name));
  QVERIFY(bool(MinecraftOfflineIdentity("abcdefghijklmnop")));
}
void VersionMetadataTests::javaMajors_data() {
  QTest::addColumn<int>("major");
  for (int major : {8, 16, 17, 21, 25, 26})
    QTest::newRow(qPrintable(QString::number(major))) << major;
}
void VersionMetadataTests::javaMajors() {
  QFETCH(int, major);
  auto object = Minimal();
  object.insert("javaVersion", QJsonObject{{"majorVersion", major}});
  auto metadata = Metadata(object);
  QVERIFY(bool(metadata));
  auto arguments = LaunchArgumentBuilder::Build(
      metadata.value, Environment(), MinecraftOfflineIdentity("Player").value);
  QVERIFY(bool(arguments));
  QCOMPARE(arguments.value.required_java_major, major);
}
void VersionMetadataTests::duplicateLibrarySharing() {
  auto object = Minimal();
  const auto shared = JsonDownload("g/shared.jar");
  QJsonObject ordinary{{"name", "g:shared:1"},
                       {"downloads", QJsonObject{{"artifact", shared}}}};
  auto with_native = ordinary;
  with_native.insert(
      "downloads",
      QJsonObject{
          {"artifact", shared},
          {"classifiers",
           QJsonObject{{"natives-windows", JsonDownload("g/native.jar")}}}});
  with_native.insert("natives", QJsonObject{{"windows", "natives-windows"}});
  object.insert("libraries", QJsonArray{ordinary, with_native, with_native});
  auto metadata = Metadata(object);
  QVERIFY(bool(metadata));
  QCOMPARE(metadata.value.data().libraries.size(), 3);
  auto plan = ArtifactPlanner::Build(metadata.value, {});
  QVERIFY(bool(plan));
  QCOMPARE(plan.value.classpath.count("libraries/g/shared.jar"), 1);
  QCOMPARE(Paths(plan.value).count("libraries/g/native.jar"), 1);
  auto conflict = with_native;
  auto bad = shared;
  bad.insert("sha1", QString(40, 'c'));
  conflict.insert("downloads", QJsonObject{{"artifact", bad}});
  object.insert("libraries", QJsonArray{ordinary, conflict});
  QVERIFY(!Verify(object));
}
void VersionMetadataTests::ruleBudgets() {
  QJsonArray rules{Rule("allow"), Rule("disallow", {{"name", "osx"}})};
  auto object = Modern({QJsonObject{{"rules", rules}, {"value", "allowed"}}});
  object.insert("libraries",
                QJsonArray{QJsonObject{{"name", "g:a:1"}, {"rules", rules}}});
  auto metadata = Metadata(object);
  QVERIFY(bool(metadata));
  MetadataLimits limits;
  limits.max_rules = 1;
  QVERIFY(!ArtifactPlanner::Build(metadata.value, {}, limits));
  QVERIFY(!LaunchArgumentBuilder::Build(
      metadata.value, Environment(), MinecraftOfflineIdentity("Player").value,
      limits));
  RuleEnvironment environment;
  environment.os_arch = "x86_64";
  auto parsed =
      ParseMetadataRules(QJsonArray{Rule("allow", {{"arch", "x86"}})});
  QVERIFY(!RulesAllow(parsed.value, environment).value);
  environment.os_arch = "x86";
  QVERIFY(RulesAllow(parsed.value, environment).value);
}
void VersionMetadataTests::argumentEdgeCases() {
  // Odd/even backslash runs before quote delimiters; no shell expansion.
  QCOMPARE(TokenizeLegacyArguments(R"("C:\Games\\" end)").value,
           QStringList({"C:\\Games\\", "end"}));
  auto escaped = TokenizeLegacyArguments(R"("literal \"quote\"" )");
  QVERIFY(bool(escaped));
  QCOMPARE(escaped.value, QStringList{"literal \"quote\""});
  auto metadata = Metadata(Modern({"${clientid}", "${auth_xuid}"}));
  auto identity = MinecraftOfflineIdentity("Player").value;
  identity.kind = LaunchIdentityKind::kMicrosoft;
  identity.access_token = "fixture-not-a-real-token";
  identity.client_id.clear();
  identity.xuid.clear();
  QVERIFY(
      !LaunchArgumentBuilder::Build(metadata.value, Environment(), identity));
  auto environment = Environment();
  environment.classpath.clear();
  QVERIFY(!LaunchArgumentBuilder::Build(
      metadata.value, environment, MinecraftOfflineIdentity("Player").value));
}
void VersionMetadataTests::loggingValidationAndMerge() {
  const auto reference =
      Object(Bytes(QString(NARCISSUS_VERSION_FIXTURE_ROOT) + "/1.7.10.json"))
          .value("logging")
          .toObject();
  QVERIFY(reference.contains("client"));
  auto base = Minimal();
  base.insert("id", "base");
  base.insert("logging", reference);
  auto verified = Verify(base);
  QVERIFY(bool(verified));
  auto patch = Verify(QJsonObject{{"id", "child"}, {"inheritsFrom", "base"}});
  auto metadata = MetadataParser::Resolve(
      "child", {{"base", verified.value}, {"child", patch.value}});
  QVERIFY(bool(metadata));
  QVERIFY(metadata.value.data().logging_client.has_value());
  QCOMPARE(metadata.value.data().logging_client->file_id, "client-1.7.xml");
  auto plan = ArtifactPlanner::Build(metadata.value, {});
  QVERIFY(bool(plan));
  QCOMPARE(Paths(plan.value).count("assets/log_configs/client-1.7.xml"), 1);
  auto environment = Environment();
  environment.logging_config_path = "C:/配置 目录/client-1.7.xml";
  auto arguments = LaunchArgumentBuilder::Build(
      metadata.value, environment, MinecraftOfflineIdentity("Player").value);
  QVERIFY(bool(arguments));
  QCOMPARE(arguments.value.jvm.count("-Dlog4j.configurationFile=" +
                                     environment.logging_config_path),
           1);
  environment.logging_config_path.clear();
  QVERIFY(!LaunchArgumentBuilder::Build(
      metadata.value, environment, MinecraftOfflineIdentity("Player").value));
  const auto newer =
      Object(Bytes(QString(NARCISSUS_VERSION_FIXTURE_ROOT) + "/1.12.2.json"))
          .value("logging");
  patch = Verify(QJsonObject{
      {"id", "child"}, {"inheritsFrom", "base"}, {"logging", newer}});
  QVERIFY(bool(patch));
  metadata = MetadataParser::Resolve(
      "child", {{"base", verified.value}, {"child", patch.value}});
  QVERIFY(bool(metadata));
  QCOMPARE(metadata.value.data().logging_client->file_id, "client-1.12.xml");
  auto rejects = [&](const QJsonValue& logging) {
    auto bad = base;
    bad.insert("logging", logging);
    if (Verify(bad)) return false;
    // Rejection happens before a later descendant could override the field.
    QJsonObject bad_patch{
        {"id", "bad"}, {"inheritsFrom", "base"}, {"logging", logging}};
    return !Verify(bad_patch);
  };
  for (const QJsonValue& invalid :
       {QJsonValue(QJsonValue::Null), QJsonValue("bad"),
        QJsonValue(QJsonArray{}), QJsonValue(QJsonObject{}),
        QJsonValue(QJsonObject{{"client", QJsonArray{}}})})
    QVERIFY(rejects(invalid));
  const auto client = reference.value("client").toObject();
  for (const auto& pair :
       {qMakePair(QString("type"), QString("log4j-unknown")),
        qMakePair(QString("argument"), QString("-jar ${path}")),
        qMakePair(QString("argument"),
                  QString("-Dlog4j.configurationFile=https://evil/config")),
        qMakePair(QString("argument"),
                  QString("-Dlog4j.configurationFile=${path}\n"))}) {
    auto bad = client;
    bad.insert(pair.first, pair.second);
    QVERIFY(rejects(QJsonObject{{"client", bad}}));
  }
  for (const auto& field : {"type", "argument", "file"}) {
    auto bad = client;
    bad.remove(field);
    QVERIFY(rejects(QJsonObject{{"client", bad}}));
  }
  const auto file = client.value("file").toObject();
  for (const auto& id : {"../x.xml", "C:/x.xml", "NUL.xml", "NUL .xml",
                         "CON .xml", "x:stream", "a/b.xml", "x.xml\n", ""}) {
    auto bad_file = file;
    bad_file.insert("id", id);
    auto bad = client;
    bad.insert("file", bad_file);
    QVERIFY(rejects(QJsonObject{{"client", bad}}));
  }
  for (const auto& pair :
       {qMakePair(QString("sha1"), QJsonValue("invalid")),
        qMakePair(QString("sha1"), QJsonValue(123)),
        qMakePair(QString("size"), QJsonValue(-1)),
        qMakePair(QString("size"), QJsonValue(0)),
        qMakePair(QString("size"), QJsonValue(1.5)),
        qMakePair(QString("size"), QJsonValue("966")),
        qMakePair(QString("url"), QJsonValue("http://host/config.xml")),
        qMakePair(QString("url"),
                  QJsonValue("https://user:password@host/config.xml")),
        qMakePair(QString("url"), QJsonValue("/relative.xml")),
        qMakePair(QString("path"), QJsonValue("elsewhere.xml"))}) {
    auto bad_file = file;
    bad_file.insert(pair.first, pair.second);
    auto bad = client;
    bad.insert("file", bad_file);
    QVERIFY(rejects(QJsonObject{{"client", bad}}));
  }
  auto bad = client;
  bad.insert("extra", true);
  QVERIFY(rejects(QJsonObject{{"client", bad}}));
  auto game_with_path = base;
  game_with_path.insert("minecraftArguments", "${path}");
  metadata = Metadata(game_with_path);
  QVERIFY(bool(metadata));
  QVERIFY(!LaunchArgumentBuilder::Build(
      metadata.value, Environment(), MinecraftOfflineIdentity("Player").value));
  MetadataLimits limits;
  limits.max_artifact_bytes = 100;
  QVERIFY(!ArtifactPlanner::Build(metadata.value, {}, limits));
}
void VersionMetadataTests::jvmSelectorRejection_data() {
  QTest::addColumn<QStringList>("attack");
  const QList<QStringList> attacks{
      {"-jar", "C:/unverified.jar"},
      {"-jar=C:/unverified.jar"},
      {"-m", "other/Main"},
      {"--module=other/Main"},
      {"--module", "other/Main"},
      {"--source", "21"},
      {"--source=21"},
      {"@C:/unverified.args"},
      {"-cp", "C:/unverified.jar"},
      {"--class-path=C:/unverified.jar"},
      {"-classpath", "C:/unverified.jar"},
      {"-cp=C:/unverified.jar"},
      {"-Djava.class.path=C:/unverified.jar"},
      {"-Djava.system.class.loader=other.Loader"},
      {"-Dlog4j.configurationFile=C:/unverified.xml"},
      {"-Djava.library.path=C:/unverified"},
      {"--module-path", "C:/unverified.jar"},
      {"--patch-module=java.base=C:/unverified.jar"},
      {"-Xbootclasspath/a:C:/unverified.jar"},
      {"-XX:VMOptionsFile=C:/unverified.txt"},
      {"-XX:Flags=C:/unverified.txt"},
      {"--"},
      {"example.UnverifiedMain"},
      {"-cp C:/unverified.jar"},
      {"-version"},
      {"--dry-run"}};
  for (qsizetype i = 0; i < attacks.size(); ++i)
    QTest::newRow(qPrintable(QString::number(i))) << attacks[i];
}
void VersionMetadataTests::jvmSelectorRejection() {
  QFETCH(QStringList, attack);
  const auto identity = MinecraftOfflineIdentity("Player").value;
  auto environment = Environment();
  QJsonArray jvm{"-Djava.library.path=${natives_directory}", "-cp",
                 "${classpath}"};
  QJsonArray injected;
  for (const auto& item : attack) {
    jvm.append(item);
    injected.append(item);
  }
  auto metadata = Metadata(Modern({"game"}, jvm));
  QVERIFY(bool(metadata));
  auto rejected =
      LaunchArgumentBuilder::Build(metadata.value, environment, identity);
  QVERIFY(!rejected);
  QVERIFY(rejected.value.process_arguments.isEmpty());
  QVERIFY(rejected.error.context.empty());
  environment.user_jvm_arguments = attack;
  metadata = Metadata(Modern({"game"}));
  QVERIFY(!LaunchArgumentBuilder::Build(metadata.value, environment, identity));
  auto base = Modern({"game"});
  base.insert("id", "base");
  auto verified_base = Verify(base);
  auto patch =
      Verify(QJsonObject{{"id", "patch"},
                         {"inheritsFrom", "base"},
                         {"arguments", QJsonObject{{"jvm", injected}}}});
  QVERIFY(bool(patch));
  metadata = MetadataParser::Resolve(
      "patch", {{"base", verified_base.value}, {"patch", patch.value}});
  QVERIFY(bool(metadata));
  environment.user_jvm_arguments.reset();
  QVERIFY(!LaunchArgumentBuilder::Build(metadata.value, environment, identity));
  auto defaults = Modern({"game"});
  auto arguments = defaults.value("arguments").toObject();
  arguments.insert("default-user-jvm", injected);
  defaults.insert("arguments", arguments);
  metadata = Metadata(defaults);
  QVERIFY(bool(metadata));
  QVERIFY(!LaunchArgumentBuilder::Build(metadata.value, environment, identity));
}
void VersionMetadataTests::trustedClasspathNormalization() {
  const auto identity = MinecraftOfflineIdentity("Player").value;
  auto environment = Environment();
  for (const auto& option : {"-cp", "-classpath", "--class-path"}) {
    for (bool equals : {false, true}) {
      QJsonArray jvm{"-cp", "${classpath}"};
      if (equals)
        jvm.append(QString(option) + "=${classpath}");
      else {
        jvm.append(option);
        jvm.append("${classpath}");
      }
      jvm.append("-XX:+UseG1GC");
      auto metadata = Metadata(Modern({"game"}, jvm));
      QVERIFY(bool(metadata));
      auto built =
          LaunchArgumentBuilder::Build(metadata.value, environment, identity);
      QVERIFY(bool(built));
      QCOMPARE(built.value.jvm.count("-cp"), 1);
      QCOMPARE(built.value.jvm[built.value.jvm.indexOf("-cp") + 1],
               environment.classpath.join(';'));
      QCOMPARE(built.value.process_arguments[built.value.jvm.size()],
               metadata.value.data().main_class);
      environment.user_jvm_arguments =
          QStringList{option, environment.classpath.join(';')};
      QVERIFY(
          !LaunchArgumentBuilder::Build(metadata.value, environment, identity));
      environment.user_jvm_arguments.reset();
    }
  }
  auto metadata = Metadata(Modern({"game"}, {}));
  QVERIFY(bool(metadata));
  auto built =
      LaunchArgumentBuilder::Build(metadata.value, environment, identity);
  QVERIFY(bool(built));
  QCOMPARE(built.value.jvm.count("-cp"), 1);
  environment.user_jvm_arguments =
      QStringList{"-Xms512m", "-Xmx3G", "-Xss1M", "-XX:+UseG1GC",
                  "-XX:MaxGCPauseMillis=200"};
  QVERIFY(bool(
      LaunchArgumentBuilder::Build(metadata.value, environment, identity)));
  for (const auto& property :
       {"-Djava.class.path=${classpath}",
        "-Djava.library.path=${natives_directory}",
        "-Dlog4j.configurationFile=C:/unverified.xml", "-Duser.path=C:/path"}) {
    environment.user_jvm_arguments = QStringList{property};
    QVERIFY(
        !LaunchArgumentBuilder::Build(metadata.value, environment, identity));
  }
  // An unresolved selector introduced by substitution must also fail closed.
  environment = Environment();
  environment.launcher_name = "-jar";
  metadata =
      Metadata(Modern({"game"}, {"${launcher_name}", "C:/unverified.jar"}));
  QVERIFY(bool(metadata));
  QVERIFY(!LaunchArgumentBuilder::Build(metadata.value, environment, identity));
}
void VersionMetadataTests::strictIdentityRegression() {
  for (const auto& tail : {QString("\n"), QString("\r"), QString("\t"),
                           QString(QChar(0x85)), QString(QChar::Null)}) {
    QVERIFY(!MinecraftOfflineIdentity("Notch" + tail));
    auto version = Minimal();
    version.insert("mainClass", "example.Main" + tail);
    QVERIFY(!Verify(version));
    version = Minimal();
    version.insert("id", "test" + tail);
    QVERIFY(!Verify(version));
    version = Minimal();
    version.insert("javaVersion",
                   QJsonObject{{"majorVersion", 17},
                               {"component", "java-runtime" + tail}});
    QVERIFY(!Verify(version));
    QVERIFY(!ParseMavenCoordinate("com.example:artifact:1" + tail));
    auto identity = MinecraftOfflineIdentity("Notch").value;
    identity.player_name += tail;
    QVERIFY(!LaunchArgumentBuilder::Build(Metadata(Minimal()).value,
                                          Environment(), identity));
    identity = MinecraftOfflineIdentity("Notch").value;
    identity.uuid += tail;
    QVERIFY(!LaunchArgumentBuilder::Build(Metadata(Minimal()).value,
                                          Environment(), identity));
    auto rules = ParseMetadataRules(QJsonArray{
        Rule("allow",
             {{"versionRange", QJsonObject{{"min", "10.0.17134" + tail}}}})});
    QVERIFY(!rules);
  }
  QVERIFY(bool(MinecraftOfflineIdentity("Notch")));
  auto valid = Minimal();
  valid.insert("mainClass", "example.Main$Inner");
  QVERIFY(bool(Verify(valid)));
}
void VersionMetadataTests::windowsCommandLineBudget() {
  const auto identity = MinecraftOfflineIdentity("Player").value;
  auto environment = Environment();
  environment.java_executable = "C:/Program Files/Java 测试😀/bin/java.exe";
  const auto metadata = Metadata(Modern({"u", "v"})).value;
  const auto baseline =
      LaunchArgumentBuilder::Build(metadata, environment, identity);
  QVERIFY(bool(baseline));
  QCOMPARE(baseline.value.windows_command_line_utf16_units,
           ExpectedWindowsUnits(environment.java_executable,
                                baseline.value.process_arguments));
  for (qsizetype target : {32766, 32767, 32768}) {
    const qsizetype second_size =
        target - baseline.value.windows_command_line_utf16_units + 2 - 16384;
    QVERIFY(second_size > 0 && second_size <= 16384);
    auto boundary =
        Metadata(Modern({QString(16384, 'u'), QString(second_size, 'v')}));
    QVERIFY(bool(boundary));
    auto built =
        LaunchArgumentBuilder::Build(boundary.value, environment, identity);
    QCOMPARE(bool(built), target <= 32767);
    if (built) {
      QCOMPARE(built.value.windows_command_line_utf16_units, target);
      QCOMPARE(ExpectedWindowsUnits(environment.java_executable,
                                    built.value.process_arguments),
               target);
    } else {
      QCOMPARE(built.error.code,
               std::string("versions.arguments.windows_length"));
      QVERIFY(built.value.process_arguments.isEmpty());
    }
  }
  for (const auto& argument :
       {QString(""), QString("literal \"quote\" value"),
        QString("C:\\游戏 with spaces\\ends\\"), QString("😀é配置"),
        QString("backslashes\\\\\"quoted")}) {
    auto quoted = Metadata(Modern({argument}));
    QVERIFY(bool(quoted));
    auto built =
        LaunchArgumentBuilder::Build(quoted.value, environment, identity);
    QVERIFY(bool(built));
    QCOMPARE(built.value.windows_command_line_utf16_units,
             ExpectedWindowsUnits(environment.java_executable,
                                  built.value.process_arguments));
    QCOMPARE(built.value.game[0], argument);
  }
  // The reported real-world regression: 250 individually valid paths exceed
  // Windows' aggregate limit. No argfile fallback (Java 8 included) is guessed.
  auto wide = Environment();
  wide.classpath.clear();
  for (int i = 0; i < 250; ++i)
    wide.classpath.append("C:/library path/" + QString(150, 'a') +
                          QString::number(i) + ".jar");
  auto failed = LaunchArgumentBuilder::Build(metadata, wide, identity);
  QVERIFY(!failed);
  QCOMPARE(failed.error.code, std::string("versions.arguments.windows_length"));
  auto absent_executable = Environment();
  absent_executable.java_executable.clear();
  QVERIFY(!LaunchArgumentBuilder::Build(metadata, absent_executable, identity));
  auto quoted_executable = Environment();
  quoted_executable.java_executable = "C:/Java\"bad\"/java.exe";
  QVERIFY(!LaunchArgumentBuilder::Build(metadata, quoted_executable, identity));
  auto linux = Environment();
  linux.rules.os = LaunchOs::kLinux;
  linux.java_executable = "/opt/java/bin/java";
  linux.game_directory = "/game";
  linux.assets_root = "/assets";
  linux.natives_directory = "/natives";
  linux.library_directory = "/libraries";
  linux.game_assets = "/assets/virtual";
  linux.classpath = {"/libraries/a.jar"};
  auto built = LaunchArgumentBuilder::Build(metadata, linux, identity);
  QVERIFY(bool(built));
  QCOMPARE(built.value.windows_command_line_utf16_units, qsizetype(0));
}
void VersionMetadataTests::mismatchedOsVersionRanges() {
  auto windows = ParseMetadataRules(QJsonArray{
      Rule("allow", {{"name", "windows"},
                     {"versionRange", QJsonObject{{"min", "10.0.17134"}}}})});
  QVERIFY(bool(windows));
  RuleEnvironment linux;
  linux.os = LaunchOs::kLinux;
  linux.os_version = "6.8.0-31-generic";
  auto ignored = RulesAllow(windows.value, linux);
  QVERIFY(bool(ignored));
  QVERIFY(!ignored.value);
  auto arch_rule = ParseMetadataRules(QJsonArray{
      Rule("allow", {{"arch", "x86"},
                     {"versionRange", QJsonObject{{"max", "10.0.17134"}}}})});
  ignored = RulesAllow(arch_rule.value, linux);
  QVERIFY(bool(ignored));
  QVERIFY(!ignored.value);
  // Invalid bounds/regex remain an error even on an OS/arch that cannot match.
  auto corrupted = windows.value;
  corrupted.entries[0].minimum_os_version = "not.numeric";
  QVERIFY(!RulesAllow(corrupted, linux));
  corrupted = windows.value;
  corrupted.entries[0].os_arch = "[";
  QVERIFY(!RulesAllow(corrupted, linux));
  corrupted = windows.value;
  corrupted.entries[0].maximum_os_version = "9";
  QVERIFY(!RulesAllow(corrupted, linux));
  corrupted = windows.value;
  corrupted.entries[0].features.insert("bad\n", true);
  QVERIFY(!RulesAllow(corrupted, linux));
  const auto provenance = Object(
      Bytes(QString(NARCISSUS_VERSION_FIXTURE_ROOT) + "/provenance.json"));
  for (auto it = provenance.begin(); it != provenance.end(); ++it) {
    const auto info = it.value().toObject();
    for (const auto& root : {QString(NARCISSUS_VERSION_FIXTURE_ROOT),
                             QString(NARCISSUS_VERSION_OFFICIAL_ROOT)}) {
      const auto bytes = Bytes(root + '/' + it.key() + ".json");
      if (bytes.isEmpty() && root == QString(NARCISSUS_VERSION_OFFICIAL_ROOT))
        continue;
      const auto expected =
          info.value(root == QString(NARCISSUS_VERSION_OFFICIAL_ROOT)
                         ? "source_sha1"
                         : "fixture_sha1")
              .toString()
              .toLatin1();
      auto verified =
          MetadataParser::ParseVerifiedVersion(bytes, it.key(), expected);
      QVERIFY(bool(verified));
      auto metadata =
          MetadataParser::Resolve(it.key(), {{it.key(), verified.value}});
      QVERIFY(bool(metadata));
      auto plan = ArtifactPlanner::Build(metadata.value, linux);
      QVERIFY2(bool(plan), plan.error.code.c_str());
      auto environment = Environment();
      environment.rules = linux;
      environment.java_executable = "/opt/java/bin/java";
      environment.game_directory = "/游戏目录/with spaces";
      environment.assets_root = "/assets";
      environment.natives_directory = "/natives";
      environment.library_directory = "/libraries";
      environment.game_assets = "/assets/virtual";
      environment.logging_config_path = "/assets/log_configs/trusted.xml";
      environment.classpath.clear();
      for (const auto& path : plan.value.classpath)
        environment.classpath.append("/root/" + path);
      auto built = LaunchArgumentBuilder::Build(
          metadata.value, environment,
          MinecraftOfflineIdentity("Player").value);
      QVERIFY2(bool(built), built.error.code.c_str());
      if (metadata.value.data().java_major == 25)
        QVERIFY(built.value.jvm.contains("-XX:+UseZGC"));
    }
  }
}
void VersionMetadataTests::pureConcurrentFunctions() {
  const auto object = Modern({"--dir", "${game_directory}", "${auth_uuid}"});
  const auto identity = MinecraftOfflineIdentity("Player").value;
  QList<QFuture<QStringList>> futures;
  // There is no TaskContext/cancellation state or global OS/account state in
  // these APIs. Repeated concurrent calls return the same value independently.
  for (int i = 0; i < 16; ++i) {
    futures.append(QtConcurrent::run([object, identity] {
      auto metadata = Metadata(object);
      auto plan = ArtifactPlanner::Build(metadata.value, {});
      auto arguments =
          LaunchArgumentBuilder::Build(metadata.value, Environment(), identity);
      return plan && arguments ? arguments.value.process_arguments
                               : QStringList{};
    }));
  }
  const auto expected = LaunchArgumentBuilder::Build(Metadata(object).value,
                                                     Environment(), identity)
                            .value.process_arguments;
  QVERIFY(!expected.isEmpty());
  for (auto& future : futures) QCOMPARE(future.result(), expected);
}
}  // namespace narcissus::qt
QTEST_GUILESS_MAIN(narcissus::qt::VersionMetadataTests)
#include "version_metadata_tests.moc"
