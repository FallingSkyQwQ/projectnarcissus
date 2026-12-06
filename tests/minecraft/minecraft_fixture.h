// SPDX-License-Identifier: GPL-3.0-only
#ifndef NARCISSUS_TESTS_MINECRAFT_MINECRAFT_FIXTURE_H_
#define NARCISSUS_TESTS_MINECRAFT_MINECRAFT_FIXTURE_H_
#include <archive.h>
#include <archive_entry.h>

#include <QCryptographicHash>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTcpServer>
#include <QTcpSocket>

#include "qt/minecraft/minecraft_install.h"
namespace narcissus::qt::minecraft_test {
inline QByteArray Bytes(const QString& path) {
  QFile file(path);
  return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}
inline bool Write(const QString& path, const QByteArray& bytes) {
  QFile file(path);
  return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}
inline QByteArray Sha1(const QByteArray& bytes) {
  return QCryptographicHash::hash(bytes, QCryptographicHash::Sha1).toHex();
}
inline QByteArray Json(const QJsonObject& object) {
  return QJsonDocument(object).toJson(QJsonDocument::Compact);
}
inline QByteArray Zip(const QMap<QString, QByteArray>& files) {
  QByteArray output(1024 * 1024, '\0');
  size_t used = 0;
  auto* writer = archive_write_new();
  archive_write_set_format_zip(writer);
  if (archive_write_open_memory(writer, output.data(), size_t(output.size()),
                                &used) != ARCHIVE_OK)
    return {};
  for (auto it = files.cbegin(); it != files.cend(); ++it) {
    auto* entry = archive_entry_new();
    const auto name = it.key().toUtf8();
    archive_entry_set_pathname(entry, name.constData());
    archive_entry_set_size(entry, it.value().size());
    archive_entry_set_filetype(entry, AE_IFREG);
    archive_entry_set_perm(entry, 0644);
    archive_write_header(writer, entry);
    archive_write_data(writer, it.value().constData(),
                       size_t(it.value().size()));
    archive_entry_free(entry);
  }
  archive_write_close(writer);
  archive_write_free(writer);
  output.resize(qsizetype(used));
  return output;
}
class HttpFixture : public QTcpServer {
 public:
  QMap<QString, QByteArray> files;
  QMap<QString, int> counts;
  QMap<QString, int> failures;
  qint64 served = 0;
  QString delay_path;
  int delay_ms = 200;
  HttpFixture() {
    listen(QHostAddress::LocalHost, 0);
    connect(this, &QTcpServer::newConnection, this, [this] {
      while (hasPendingConnections()) {
        auto* socket = nextPendingConnection();
        auto pending = std::make_shared<QByteArray>();
        connect(
            socket, &QTcpSocket::readyRead, socket, [this, socket, pending] {
              *pending += socket->readAll();
              if (!pending->contains("\r\n\r\n")) return;
              const QString path = QString::fromLatin1(pending->split(' ')[1]);
              pending->clear();
              counts[path]++;
              const bool found = files.contains(path);
              const bool retry = failures.value(path) > 0;
              if (retry) failures[path]--;
              const auto body = retry ? QByteArray() : files.value(path);
              auto reply = [this, socket, body, found, retry] {
                if (socket->state() != QAbstractSocket::ConnectedState) return;
                served += body.size();
                socket->write(
                    "HTTP/1.1 " +
                    QByteArray(retry   ? "500 Retry"
                               : found ? "200 OK"
                                       : "404 Missing") +
                    "\r\nContent-Length: " + QByteArray::number(body.size()) +
                    "\r\nConnection: close\r\n\r\n" + body);
                socket->disconnectFromHost();
              };
              if (path == delay_path)
                QTimer::singleShot(delay_ms, socket, reply);
              else
                reply();
            });
        connect(socket, &QTcpSocket::disconnected, socket,
                &QObject::deleteLater);
      }
    });
  }
  MinecraftIo io() const {
    MinecraftIo result;
    result.http.allow_loopback_http_for_tests = true;
    result.fixture_origin =
        QUrl(QString("http://127.0.0.1:%1").arg(serverPort()));
    result.source = SourceLock::kOfficial;
    return result;
  }
};
struct Fixture {
  HttpFixture http;
  QByteArray client, native, index, version, catalogue;
  QJsonObject document;
  int major;
  explicit Fixture(int java_major) : major(java_major) {
    client =
        Bytes(QString(NARCISSUS_MINECRAFT_FIXTURE_ROOT) + "/owned-client.jar");
    native = Zip({{"META-INF/secret.txt", "excluded"},
                  {"owned.dll", "owned fixture native"}});
    Build();
  }
  QJsonObject Download(const QString& path, const QByteArray& bytes,
                       bool include_path = false) {
    http.files.insert(path, bytes);
    QJsonObject result{{"url", "https://libraries.minecraft.net" + path},
                       {"sha1", QString::fromLatin1(Sha1(bytes))},
                       {"size", qint64(bytes.size())}};
    if (include_path) result.insert("path", path.mid(1));
    return result;
  }
  void Build(const QString& logical = "sound/test.ogg", bool collide = false,
             bool old_maven = false) {
    http.files.clear();
    const QByteArray asset = "owned asset fixture";
    const QString hash = QString::fromLatin1(Sha1(asset));
    http.files.insert('/' + hash.left(2) + '/' + hash, asset);
    index =
        Json({{"virtual", true},
              {"map_to_resources", true},
              {"objects",
               QJsonObject{
                   {logical, QJsonObject{{"hash", hash},
                                         {"size", qint64(asset.size())}}}}}});
    QJsonArray libraries;
    libraries.append(QJsonObject{
        {"name", "owned:natives:1"},
        {"natives", QJsonObject{{"windows", "natives-windows"}}},
        {"extract", QJsonObject{{"exclude", QJsonArray{"META-INF/"}}}},
        {"downloads",
         QJsonObject{
             {"classifiers",
              QJsonObject{
                  {"natives-windows",
                   Download("/owned/natives/1/natives-1-natives-windows.jar",
                            native, true)}}}}}});
    if (collide)
      libraries.append(QJsonObject{
          {"name", "owned:other:1"},
          {"natives", QJsonObject{{"windows", "natives-windows"}}},
          {"extract", QJsonObject{{"exclude", QJsonArray{"META-INF/"}}}},
          {"downloads",
           QJsonObject{
               {"classifiers",
                QJsonObject{
                    {"natives-windows",
                     Download("/owned/other/1/other-1-natives-windows.jar",
                              native, true)}}}}}});
    if (old_maven) {
      libraries.append(QJsonObject{{"name", "owned:legacy:1"}});
      http.files.insert("/owned/legacy/1/legacy-1.jar",
                        Zip({{"fixture.txt", "legacy"}}));
      http.files.insert(
          "/owned/legacy/1/legacy-1.jar.sha1",
          Sha1(http.files["/owned/legacy/1/legacy-1.jar"]) + '\n');
    }
    document = {
        {"id", "fixture"},
        {"type", "release"},
        {"mainClass", "OwnedClient"},
        {"javaVersion",
         QJsonObject{{"component", "fixture"}, {"majorVersion", major}}},
        {"assets", "fixture"},
        {"assetIndex", Download("/index.json", index)},
        {"downloads", QJsonObject{{"client", Download("/client.jar", client)}}},
        {"logging",
         QJsonObject{
             {"client",
              QJsonObject{
                  {"type", "log4j2-xml"},
                  {"argument", "-Dlog4j.configurationFile=${path}"},
                  {"file", Download("/logging.xml", "<Configuration/>\n")}}}}},
        {"libraries", libraries},
        {"arguments",
         QJsonObject{
             {"jvm", QJsonArray{"-cp", "${classpath}",
                                "-Djava.library.path=${natives_directory}"}},
             {"game", QJsonArray{"${auth_player_name}", "${auth_uuid}",
                                 "--accessToken", "${auth_access_token}",
                                 "quoted space", "\"exact\""}}}}};
    auto ref = document["assetIndex"].toObject();
    ref.insert("id", "fixture");
    document.insert("assetIndex", ref);
    auto logging = document["logging"].toObject();
    auto lc = logging["client"].toObject();
    auto lf = lc["file"].toObject();
    lf.insert("id", "logging.xml");
    lc.insert("file", lf);
    logging.insert("client", lc);
    document.insert("logging", logging);
    PublishMetadata();
  }
  void PublishMetadata() {
    version = Json(document);
    http.files.insert("/fixture.json", version);
    catalogue =
        Json({{"latest",
               QJsonObject{{"release", "fixture"}, {"snapshot", "fixture"}}},
              {"versions",
               QJsonArray{QJsonObject{
                   {"id", "fixture"},
                   {"type", "release"},
                   {"url", "https://piston-meta.mojang.com/fixture.json"},
                   {"sha1", QString::fromLatin1(Sha1(version))},
                   {"time", "2026-12-01T00:00:00Z"},
                   {"releaseTime", "2026-12-01T00:00:00Z"}}}}});
    http.files.insert("/mc/game/version_manifest_v2.json", catalogue);
  }
};

}  // namespace narcissus::qt::minecraft_test
#endif  // NARCISSUS_TESTS_MINECRAFT_MINECRAFT_FIXTURE_H_
