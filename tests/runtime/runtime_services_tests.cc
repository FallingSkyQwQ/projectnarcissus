// SPDX-License-Identifier: GPL-3.0-only
#include <archive.h>
#include <archive_entry.h>
#include <zlib.h>

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLockFile>
#include <QProcess>
#include <QSignalSpy>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QSslCertificate>
#include <QSslConfiguration>
#include <QSslKey>
#include <QSslSocket>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <QUrlQuery>
#include <QtConcurrentRun>
#include <cstdio>
#include <cstdlib>
#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include "qt/application/application_facade.h"
#include "qt/java/java_runtime.h"
#include "qt/platform/helper_console.h"
#include "qt/storage/atomic_publish.h"
namespace narcissus::qt {
namespace {
QByteArray Bytes(const QString& path) {
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) return {};
  return file.readAll();
}
bool Write(const QString& path, const QByteArray& bytes) {
  QFile file(path);
  return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}
class TestDirectory : public QTemporaryDir {
 public:
  ~TestDirectory() {
    // Asynchronous repository destruction is deliberately nonblocking in
    // production. Only the test fixture waits before removing its owned files.
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < 5000) {
      QDirIterator locks(path(), {"*.lock"}, QDir::Files,
                         QDirIterator::Subdirectories);
      if (!locks.hasNext() && QSqlDatabase::connectionNames().isEmpty()) break;
      QTest::qWait(2);
    }
  }
};
bool FixtureSql(const QString& path, const QString& command) {
  auto future = QtConcurrent::run([path, command] {
    const QString name = "stage3-sql-" + NewId();
    bool ok = false;
    {
      auto db = QSqlDatabase::addDatabase("QSQLITE", name);
      db.setDatabaseName(path);
      if (db.open()) {
        QSqlQuery query(db);
        ok = query.exec(command);
      }
    }
    QSqlDatabase::removeDatabase(name);
    return ok;
  });
  future.waitForFinished();
  return future.result();
}
struct JobResult {
  domain::TaskSummary task;
  domain::Error error;
  bool finished = false;
};
JobResult Execute(const QString& profile, TaskCoordinator::Job job,
                  int timeout_ms = 10000,
                  std::function<void(TaskCoordinator*, QString)> started = {}) {
  QElapsedTimer released;
  released.start();
  while (QFileInfo::exists(QDir(profile).filePath("jobs.sqlite.lock")) &&
         released.elapsed() < 5000) {
    QLockFile stale(QDir(profile).filePath("jobs.sqlite.lock"));
    stale.setStaleLockTime(0);
    if (stale.tryLock(0)) stale.unlock();
    QTest::qWait(2);
  }
  AsyncRepository repository(QDir(profile).filePath("jobs.sqlite"));
  QSignalSpy loaded(&repository, &AsyncRepository::loaded);
  repository.Start();
  if (!loaded.wait(5000))
    return {{}, MakeError("test.load", "No repository acknowledgment."), false};
  if (loaded[0][0].value<RepositorySnapshot>().error)
    return {{}, loaded[0][0].value<RepositorySnapshot>().error, false};
  TaskCoordinator coordinator(&repository);
  coordinator.SetReady(true);
  JobResult result;
  const auto connection =
      QObject::connect(&coordinator, &TaskCoordinator::taskFinished,
                       &repository, [&](const domain::TaskSummary& task) {
                         result.task = task;
                         result.error = task.error;
                         result.finished = task.history_persisted;
                       });
  const QString id =
      coordinator.Submit("Worker fixture", std::move(job), {timeout_ms});
  if (started) started(&coordinator, id);
  QElapsedTimer timer;
  timer.start();
  while (!result.finished && timer.elapsed() < timeout_ms + 5000)
    QTest::qWait(1);
  QObject::disconnect(connection);
  coordinator.BeginShutdown();
  return result;
}
class HttpFixture : public QTcpServer {
 public:
  using Handler = std::function<void(QTcpSocket*, const QByteArray&)>;
  Handler handler;
  QList<QByteArray> requests;
  HttpFixture() {
    listen(QHostAddress::LocalHost, 0);
    connect(this, &QTcpServer::newConnection, this, [this] {
      while (hasPendingConnections()) {
        auto* socket = nextPendingConnection();
        auto buffer = std::make_shared<QByteArray>();
        connect(socket, &QTcpSocket::readyRead, this, [this, socket, buffer] {
          *buffer += socket->readAll();
          if (buffer->contains("\r\n\r\n")) {
            const auto request = *buffer;
            buffer->clear();
            requests.append(request);
            if (handler) handler(socket, request);
          }
        });
        connect(socket, &QTcpSocket::disconnected, socket,
                &QObject::deleteLater);
      }
    });
  }
  QUrl url(const QString& path = "/file") const {
    return QUrl(QString("http://127.0.0.1:%1%2").arg(serverPort()).arg(path));
  }
  static void Reply(QTcpSocket* socket, const QByteArray& body,
                    int status = 200, const QByteArray& extra = {}) {
    socket->write(
        "HTTP/1.1 " + QByteArray::number(status) +
        " Fixture\r\nContent-Length: " + QByteArray::number(body.size()) +
        "\r\nConnection: close\r\n" + extra + "\r\n" + body);
    socket->disconnectFromHost();
  }
};
// Public, self-signed test identity; never a production credential.
constexpr char kTestCertificate[] = R"pem(-----BEGIN CERTIFICATE-----
MIIDJzCCAg+gAwIBAgIUKo7Vw2lYBnyvnRXYTGKgKIj0YnUwDQYJKoZIhvcNAQEL
BQAwFDESMBAGA1UEAwwJbG9jYWxob3N0MCAXDTI2MTIwNTE2MjQ0MloYDzIxMjYx
MTExMTYyNDQyWjAUMRIwEAYDVQQDDAlsb2NhbGhvc3QwggEiMA0GCSqGSIb3DQEB
AQUAA4IBDwAwggEKAoIBAQCNzMa+xla9ZOtSrBcNPNmbTMTgmHV6p5NAdE6kpsmZ
mgH2mAwdTfJygCyatJDY+2N9ZDi5R+vWwrLnqirp61bhqOt9WpKSSWGNER/EtqvB
NUFQC2qKKIxxN2S2jVsbFkkDJ10QEAcv7V53C9wv1eGmoU/z8QncCaOFEWFVu5JZ
OyvZkE1h3f7n+tqc2qEDqOqqhXmTjgh2/4fpmzLHz0HZvT82fflpH3kHVVS/rexT
Zn+1rS6F1E/uNiMbtDAtNvQ63o657VvbcBumaaNUh8xxAayqbYaXh1QkeP6WgpDN
P6BqnUzsgMjNDyo40ni0tdmJcSGA2/LeF/HQonl1W9GjAgMBAAGjbzBtMB0GA1Ud
DgQWBBTCSxDkPwbL6o68K5spkYN4dsnfTTAfBgNVHSMEGDAWgBTCSxDkPwbL6o68
K5spkYN4dsnfTTAPBgNVHRMBAf8EBTADAQH/MBoGA1UdEQQTMBGHBH8AAAGCCWxv
Y2FsaG9zdDANBgkqhkiG9w0BAQsFAAOCAQEANzbxrDvMtJ8M9b54UbGCZXl2bbhf
VukKSV50coJHx/594dNF2cHpTNrt8M+a9n2Y7fj4guobC4rzfyTqVH2HsyklvXUu
lSxCoeOnWCZSwA+R/Hc2xqATH4FbkX3dsp3M3k59yKkMX1mak6qIDe8bnxGVSs6b
p/YL/f63fpOcQxR/Zf31BNwmk3ouP2vbk69kPpsu7t4J5ioacgukVWs4UWUYZ90K
cjimbYIPJ1OI7P+W4opoBHqmk3c0bcYlRYpGYO/02i2DrW8gmG2Vav7Vkfdt20Nd
TbnkvGWOige4ds1pGsmWkCrw29lJ+XQIZZki1E9PT8woqQSuN0W09gksRA==
-----END CERTIFICATE-----
)pem";
constexpr char kTestPrivateKey[] = R"pem(-----BEGIN PRIVATE KEY-----
MIIEvAIBADANBgkqhkiG9w0BAQEFAASCBKYwggSiAgEAAoIBAQCNzMa+xla9ZOtS
rBcNPNmbTMTgmHV6p5NAdE6kpsmZmgH2mAwdTfJygCyatJDY+2N9ZDi5R+vWwrLn
qirp61bhqOt9WpKSSWGNER/EtqvBNUFQC2qKKIxxN2S2jVsbFkkDJ10QEAcv7V53
C9wv1eGmoU/z8QncCaOFEWFVu5JZOyvZkE1h3f7n+tqc2qEDqOqqhXmTjgh2/4fp
mzLHz0HZvT82fflpH3kHVVS/rexTZn+1rS6F1E/uNiMbtDAtNvQ63o657VvbcBum
aaNUh8xxAayqbYaXh1QkeP6WgpDNP6BqnUzsgMjNDyo40ni0tdmJcSGA2/LeF/HQ
onl1W9GjAgMBAAECggEAOdAjt+RluRJMX4iKXXtRvV+vZWLDgx6PitfguIDH8Tg5
VLDpP4loMAbSKME1zUGxbo5OEjygiw8Woh1fIcAxzA9y88jZuYrxmvJAYZOYs01j
M59z8KBXolFTXpqDaqfLXN3Ps5zVUVUWDrNnMpmhRq6+SlccDfpgEQDlDm9LW9WI
yzWlWjqqBtfwUstBFue7bnWUkWCaVC0Hg/FJa0gUTVBLjOkauNFSNk1yI4nUIvRU
EKpol4vfDMX9tZqMC0QiNbS+kodM9eKtPENgwzJ8OZNsxLuxcdQlFJ8GGDsA8Reu
RQ8j8Z3j3YrCTg6fo0nFyMdN/5iKGAgLb7IYNrzAAQKBgQDBDRlnenMue9EvEkGK
WBOFRcqpXSscax8cKTn68u4b4adBlblVS+9oxAdSTHnlDcp/WrWjzLvDDNhdeons
CbEBO07uWB0J9qOGOmTMOg6UeR1VmTW1yNTquXQCIyAh8n4nmMH8tmeci81dwB+e
xVKLvPdwxJ+dRVZ+J2FnDY0tAQKBgQC8CX17+rtn3KlLehWty/9Mp2cWDC5iMJi4
isvIRE83i9ETuqFPekZWtHBENBXBjeH9PdsYCnOyWrn0ReBc6qZRfG21KQn2js4W
MtWnhPs3i9LNyp86wcRH6oUwp35l2PymOdB/HKJRZUtN64GqjJOoXuYA/rPPdaGI
lpN3zRYqowKBgCY5Ib6LUCL0AQcA5lkt9y98EhRWjiKiUxaQUxqM3vhGRYeGzZtF
3bEwnwJ8geYIRP/SRgSYlNSZxn07tfM2OAW2aHpol9dRLi91gF+vXxOmp1g7bZcA
nKec8Is7yTDvgmr0o/QVaY5lX9QgJiKZjy57y8JYLAJHqEhyI6bz1/ABAoGAPPkK
0p/sEvKvhsTwsKl8gFusBq8ufzJo4zZGfAsCcO2Kf04+Lmpk0oqx+Lu27ktWo2pi
V/pTp9rZf4cFCLwh8DxbyqmjDGskEnirZSWu3EUftxFj7oaUYgl+5Nb7GoVw72nB
3OXpEGG7OGoMYsQwwSD8jggJQFVRatwAt5EuBecCgYAfkAST+cFU47k/gePpCJ5W
0CkZuSJleYer//0yDNPqoce+FoIsATXSJhOX1dlC/NwPbSHVBxg7D5BDMbk2ZFvk
LbiZc0PU1SIIoLCqpgvyvO5YZ3TVVcrkzPLH8Wgkg5krqhU+UFJW2L/czp78URId
9Wc5INB+ECLmjR/5ILQIYQ==
-----END PRIVATE KEY-----
)pem";
class TlsFixture : public QTcpServer {
 protected:
  void incomingConnection(qintptr descriptor) override {
    auto* socket = new QSslSocket(this);
    socket->setSocketDescriptor(descriptor);
    auto config = QSslConfiguration::defaultConfiguration();
    config.setLocalCertificate(QSslCertificate(QByteArray(kTestCertificate)));
    config.setPrivateKey(QSslKey(QByteArray(kTestPrivateKey), QSsl::Rsa));
    config.setPeerVerifyMode(QSslSocket::VerifyNone);
    config.setProtocol(QSsl::TlsV1_2OrLater);
    socket->setSslConfiguration(config);
    connect(socket, &QSslSocket::disconnected, socket, &QObject::deleteLater);
    connect(socket, &QIODevice::readyRead, socket, [socket] {
      if (socket->readAll().contains("\r\n\r\n"))
        HttpFixture::Reply(socket, "must-not-be-trusted");
    });
    socket->startServerEncryption();
  }
};
HttpPolicy LocalPolicy() { return {true, 1200, 600, 4}; }
DownloadSpec Spec(const QUrl& url, const QString& file,
                  const QByteArray& bytes) {
  return {url,
          file,
          {bytes.size(),
           QCryptographicHash::hash(bytes, QCryptographicHash::Sha1).toHex(),
           QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex(),
           QCryptographicHash::hash(bytes, QCryptographicHash::Sha512).toHex()},
          1024 * 1024,
          1,
          10};
}
QByteArray UrlHash(const QUrl& url) {
  return QCryptographicHash::hash(url.toEncoded(QUrl::FullyEncoded),
                                  QCryptographicHash::Sha256)
      .toHex();
}
QByteArray SpecHash(const DownloadSpec& spec) {
  return QCryptographicHash::hash(QByteArray::number(spec.integrity.size) +
                                      '\n' + spec.integrity.sha1.toLower() +
                                      '\n' + spec.integrity.sha256.toLower() +
                                      '\n' + spec.integrity.sha512.toLower(),
                                  QCryptographicHash::Sha256)
      .toHex();
}
bool SeedLegacy(const DownloadSpec& spec, const QByteArray& prefix,
                const QUrl& source) {
  return Write(spec.destination + ".narcissus.part", prefix) &&
         Write(spec.destination + ".narcissus.part.json",
               QJsonDocument(
                   QJsonObject{
                       {"owner", "narcissus-download-v1"},
                       {"spec", QString::fromLatin1(SpecHash(spec))},
                       {"source", source.toString()},
                       {"bytes", prefix.size()},
                       {"prefix", QString::fromLatin1(
                                      QCryptographicHash::hash(
                                          prefix, QCryptographicHash::Sha256)
                                          .toHex())},
                       {"validator", "legacy-validator"}})
                   .toJson());
}
[[noreturn]] void CrashFixtureProcess() {
#ifdef Q_OS_WIN
  TerminateProcess(GetCurrentProcess(), 86);
  ExitProcess(86);
#else
  std::_Exit(86);
#endif
}
QByteArray CrashBody() { return QByteArray(65536, 'R'); }
QByteArray TarHeader(const QByteArray& name, char type, qint64 size) {
  QByteArray header(512, 0);
  header.replace(0, name.size(), name);
  header.replace(100, 7, "0000644");
  header.replace(108, 7, "0000000");
  header.replace(116, 7, "0000000");
  const QByteArray length = QByteArray::number(size, 8).rightJustified(11, '0');
  header.replace(124, 11, length);
  header[156] = type;
  header.replace(257, 5, "ustar");
  header.replace(263, 2, "00");
  header.replace(148, 8, QByteArray(8, ' '));
  qint64 sum = 0;
  for (char byte : header) sum += static_cast<unsigned char>(byte);
  header.replace(148, 6, QByteArray::number(sum, 8).rightJustified(6, '0'));
  header[154] = 0;
  header[155] = ' ';
  return header;
}
QByteArray PaxRecord(const QByteArray& key, const QByteArray& value) {
  const QByteArray suffix = " " + key + "=" + value + "\n";
  qint64 length = suffix.size() + 1;
  for (;;) {
    const auto result = QByteArray::number(length) + suffix;
    if (result.size() == length) return result;
    length = result.size();
  }
}
QByteArray TarMetadata(qint64 comment_size) {
  const auto pax = PaxRecord("comment", QByteArray(comment_size, 'x'));
  QByteArray raw = TarHeader("PaxHeader", 'x', pax.size()) + pax;
  raw += QByteArray((512 - pax.size() % 512) % 512, 0);
  raw += TarHeader("file", '0', 7) + "1234567" + QByteArray(505, 0) +
         QByteArray(1024, 0);
  return raw;
}
QByteArray GzipBytes(const QByteArray& raw) {
  z_stream stream{};
  if (deflateInit2(&stream, 9, Z_DEFLATED, 15 + 16, 8, Z_DEFAULT_STRATEGY) !=
      Z_OK)
    return {};
  QByteArray compressed(deflateBound(&stream, raw.size()), 0);
  stream.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(raw.data()));
  stream.avail_in = raw.size();
  stream.next_out = reinterpret_cast<Bytef*>(compressed.data());
  stream.avail_out = compressed.size();
  const int status = deflate(&stream, Z_FINISH);
  compressed.resize(stream.total_out);
  deflateEnd(&stream);
  return status == Z_STREAM_END ? compressed : QByteArray{};
}
struct Entry {
  QByteArray name;
  QByteArray bytes;
  int type = AE_IFREG;
  QByteArray link = {};
};
bool ArchiveFixture(const QString& path, const QList<Entry>& entries,
                    bool zip = true, bool gzip = false) {
  auto* writer = archive_write_new();
  if (zip)
    archive_write_set_format_zip(writer);
  else
    archive_write_set_format_pax_restricted(writer);
  if (gzip) archive_write_add_filter_gzip(writer);
  QByteArray buffer(4 * 1024 * 1024, 0);
  size_t used = 0;
  bool ok = archive_write_open_memory(writer, buffer.data(), buffer.size(),
                                      &used) == ARCHIVE_OK;
  for (const auto& fixture : entries) {
    auto* entry = archive_entry_new();
    archive_entry_set_pathname(entry, fixture.name.constData());
    archive_entry_set_filetype(entry, fixture.type);
    archive_entry_set_perm(entry, 0644);
    archive_entry_set_size(entry,
                           fixture.type == AE_IFREG ? fixture.bytes.size() : 0);
    if (fixture.type == AE_IFLNK)
      archive_entry_set_symlink(entry, fixture.link.constData());
    else if (!fixture.link.isEmpty())
      archive_entry_set_hardlink(entry, fixture.link.constData());
    ok = ok && archive_write_header(writer, entry) == ARCHIVE_OK;
    if (fixture.type == AE_IFREG && fixture.link.isEmpty())
      ok = ok &&
           archive_write_data(writer, fixture.bytes.data(),
                              fixture.bytes.size()) == fixture.bytes.size();
    archive_entry_free(entry);
  }
  ok = ok && archive_write_close(writer) == ARCHIVE_OK;
  archive_write_free(writer);
  buffer.resize(used);
  return ok && Write(path, buffer);
}
}  // namespace
class RuntimeServicesTests : public QObject {
  Q_OBJECT
 private slots:
  void initTestCase() { QTest::failOnWarning(); }
  void credentialQueries_data();
  void credentialQueries();
  void sidecarIdentity();
  void unsafeLegacySidecar();
  void legacyTruncatedPrefix_data();
  void legacyTruncatedPrefix();
  void restartCrashes_data();
  void restartCrashes();
  void metadataStreamBudgets_data();
  void metadataStreamBudgets();
  void gzipIntegrity_data();
  void gzipIntegrity();
  void metadataCancellation();
  void httpsPolicy();
  void rejectUntrustedTls();
  void redirectHeaders();
  void httpLimitsAndRedirects();
  void downloadSuccessAndExisting();
  void resume_data();
  void resume();
  void rangeReject();
  void checksumMismatch();
  void retryCounters();
  void pauseAndResume();
  void cancelAndResume();
  void unownedPartial();
  void crashPrefixRecovery();
  void complete416();
  void hardlinkedPartial();
  void retryCancellation();
  void sourceMapping();
  void entryNames_data();
  void entryNames();
  void archiveMalice_data();
  void archiveMalice();
  void archiveValidAndBudget();
  void archiveCancellation();
  void gzipArchive();
  void nativePublication();
  void junctions();
  void probeFixture_data();
  void probeFixture();
  void realJava25();
  void metadataValidation();
  void facadeJavaSelection();
  void facadeDurableGate();
};
void RuntimeServicesTests::credentialQueries_data() {
  QTest::addColumn<QString>("key");
  for (const auto& key :
       {"client_secret", "clientSecret", "session", "passwd", "CLIENT-SECRET",
        "session.id", "api_key", "client%5Fsecret", "client%255Fsecret"})
    QTest::newRow(key) << QString::fromLatin1(key);
}
void RuntimeServicesTests::credentialQueries() {
  QFETCH(QString, key);
  TestDirectory temp;
  HttpFixture original, other;
  const QString secret = "keep-me-private";
  const QUrl url(original.url().toString() + "?" + key + "=" + secret);
  const QUrl https("https://example.org/file?" + key + "=" + secret);
  QVERIFY(CredentialKey(key));
  QVERIFY(!HttpClient::AllowedUrl(url, LocalPolicy()));
  QVERIFY(!HttpClient::AllowedUrl(https, {}));
  QVERIFY(!RedactText(key + "=" + secret).contains(secret));
  QVERIFY(!QJsonDocument(RedactJson(QJsonObject{{key, secret}}).toObject())
               .toJson()
               .contains(secret.toUtf8()));
  QVERIFY(!HttpClient::AllowedRedirect(url, other.url(), LocalPolicy()));
  original.handler = [&](auto* socket, const auto&) {
    HttpFixture::Reply(socket, {}, 302,
                       "Location: " + other.url().toEncoded() + "\r\n");
  };
  HttpResult response;
  Execute(temp.path(), [&](TaskContext& context) {
    NetworkCounter counter;
    response = HttpClient(LocalPolicy()).Get(url, context, counter);
    return response.error;
  });
  QVERIFY(response.error);
  QCOMPARE(original.requests.size(), 0);
  QCOMPARE(other.requests.size(), 0);
  auto spec = Spec(url, temp.filePath("asset"), "body");
  DownloadResult download;
  Execute(temp.path(), [&](TaskContext& context) {
    NetworkCounter counter;
    download = DownloadService(LocalPolicy()).Run(spec, context, counter);
    return download.error;
  });
  QVERIFY(download.error);
  QVERIFY(!QFileInfo::exists(spec.destination + ".narcissus.part.json"));
  // A safe origin redirecting into the secret is also rejected before
  // forwarding.
  original.handler = [&](auto* socket, const auto&) {
    HttpFixture::Reply(
        socket, {}, 302,
        "Location: " +
            (other.url().toString() + "?" + key + "=" + secret).toUtf8() +
            "\r\n");
  };
  spec.url = original.url();
  Execute(temp.path(), [&](TaskContext& context) {
    NetworkCounter counter;
    download = DownloadService(LocalPolicy()).Run(spec, context, counter);
    return download.error;
  });
  QCOMPARE(download.error.code, "http.redirect");
  QCOMPARE(original.requests.size(), 1);
  QCOMPARE(other.requests.size(), 0);
  const auto sidecar = Bytes(spec.destination + ".narcissus.part.json");
  QVERIFY(!sidecar.contains(secret.toUtf8()));
  QVERIFY(!sidecar.contains("client_secret"));
  QVERIFY(SafeError(response.error).message.find(secret.toStdString()) ==
          std::string::npos);
}
void RuntimeServicesTests::sidecarIdentity() {
  TestDirectory temp;
  HttpFixture server;
  const QByteArray body(65536, 's');
  const QUrl first(server.url().toString() + "?flavour=one");
  auto spec = Spec(first, temp.filePath("asset"), body);
  server.handler = [&](auto* socket, const auto&) {
    socket->write(
        "HTTP/1.1 200 OK\r\nContent-Length: 65536\r\nETag: "
        "old-validator\r\n\r\n" +
        body.left(4096));
    socket->disconnectFromHost();
  };
  DownloadResult download;
  Execute(temp.path(), [&](TaskContext& context) {
    NetworkCounter counter;
    download = DownloadService(LocalPolicy()).Run(spec, context, counter);
    return download.error;
  });
  QCOMPARE(download.error.code, "http.network");
  const auto data =
      QJsonDocument::fromJson(Bytes(spec.destination + ".narcissus.part.json"))
          .object();
  QCOMPARE(data["owner"].toString(), "narcissus-download-v2");
  QCOMPARE(data["sourceId"].toString().toLatin1(), UrlHash(first));
  QCOMPARE(data["source"].toString(), SanitizedUrl(first));
  QVERIFY(!data["source"].toString().contains("flavour"));
  spec.url = QUrl(server.url().toString() + "?flavour=two");
  server.handler = [&](auto* socket, const auto& request) {
    QVERIFY(request.contains("Range: bytes=4096-"));
    QVERIFY(!request.contains("If-Range:"));
    HttpFixture::Reply(socket, body.mid(4096), 206,
                       "Content-Range: bytes 4096-65535/65536\r\n");
  };
  Execute(temp.path(), [&](TaskContext& context) {
    NetworkCounter counter;
    download = DownloadService(LocalPolicy()).Run(spec, context, counter);
    return download.error;
  });
  QVERIFY2(!download.error, download.error.code.c_str());
  QCOMPARE(Bytes(spec.destination), body);
}
void RuntimeServicesTests::unsafeLegacySidecar() {
  TestDirectory temp;
  HttpFixture server;
  const QByteArray body(65536, 'l');
  const auto spec = Spec(server.url(), temp.filePath("asset"), body);
  const QUrl legacy(server.url().toString() + "?client_secret=keep-me-private");
  QVERIFY(SeedLegacy(spec, body.left(4096), legacy));
  DownloadResult download;
  Execute(temp.path(), [&](TaskContext& context) {
    NetworkCounter counter;
    download = DownloadService(LocalPolicy()).Run(spec, context, counter);
    return download.error;
  });
  QCOMPARE(download.error.code, "download.resume");
  QCOMPARE(server.requests.size(), 0);
  const auto bytes = Bytes(spec.destination + ".narcissus.part.json");
  QVERIFY(!bytes.contains("keep-me-private"));
  QVERIFY(!bytes.contains("client_secret"));
  const auto data = QJsonDocument::fromJson(bytes).object();
  QCOMPARE(data["owner"].toString(), "narcissus-download-v2");
  QCOMPARE(data["sourceId"].toString().toLatin1(), UrlHash(legacy));
  QVERIFY(data["validator"].toString().isEmpty());
  QCOMPARE(Bytes(spec.destination + ".narcissus.part"), body.left(4096));
  server.handler = [&](auto* socket, const auto& request) {
    QVERIFY(!request.contains("If-Range:"));
    HttpFixture::Reply(socket, body.mid(4096), 206,
                       "Content-Range: bytes 4096-65535/65536\r\n");
  };
  Execute(temp.path(), [&](TaskContext& context) {
    NetworkCounter counter;
    download = DownloadService(LocalPolicy()).Run(spec, context, counter);
    return download.error;
  });
  QVERIFY2(!download.error, download.error.code.c_str());
  QCOMPARE(Bytes(spec.destination), body);
}
void RuntimeServicesTests::legacyTruncatedPrefix_data() {
  QTest::addColumn<int>("remaining");
  QTest::newRow("legacy-zero-file") << 0;
  QTest::newRow("legacy-short-file") << 128;
}
void RuntimeServicesTests::legacyTruncatedPrefix() {
  QFETCH(int, remaining);
  TestDirectory temp;
  HttpFixture server;
  const auto body = CrashBody();
  const auto spec = Spec(server.url(), temp.filePath("asset"), body);
  QVERIFY(SeedLegacy(spec, body.left(4096), spec.url));
  QVERIFY(Write(spec.destination + ".narcissus.part", body.left(remaining)));
  server.handler = [&](auto* socket, const auto& request) {
    QVERIFY(!request.contains("Range:"));
    HttpFixture::Reply(socket, body);
  };
  DownloadResult download;
  const auto job = Execute(temp.path(), [&](TaskContext& context) {
    NetworkCounter counter;
    download = DownloadService(LocalPolicy()).Run(spec, context, counter);
    return download.error;
  });
  QVERIFY2(!download.error, download.error.code.c_str());
  QCOMPARE(Bytes(spec.destination), body);
  QCOMPARE(job.task.completed, body.size());
}
void RuntimeServicesTests::restartCrashes_data() {
  QTest::addColumn<int>("status");
  QTest::addColumn<int>("checkpoint");
  for (int status : {200, 416})
    for (int checkpoint = 0; checkpoint < 5; ++checkpoint)
      QTest::newRow(
          qPrintable(QString("%1-boundary-%2").arg(status).arg(checkpoint)))
          << status << checkpoint;
}
void RuntimeServicesTests::restartCrashes() {
  QFETCH(int, status);
  QFETCH(int, checkpoint);
  TestDirectory temp;
  HttpFixture server;
  const auto body = CrashBody();
  const auto spec = Spec(server.url(), temp.filePath("asset"), body);
  QVERIFY(SeedLegacy(spec, body.left(4096), spec.url));
  int requests = 0;
  server.handler = [&](auto* socket, const auto&) {
    if (++requests == 1 && status == 416)
      HttpFixture::Reply(socket, {}, 416, "Content-Range: bytes */65536\r\n");
    else
      HttpFixture::Reply(socket, body);
  };
  QProcess child;
  narcissus::qt::ConfigureConsoleOnlyHelper(child);
  child.start(QCoreApplication::applicationFilePath(),
              {"--crash-download", temp.path(), server.url().toString(),
               QString::number(checkpoint)});
  QTRY_VERIFY_WITH_TIMEOUT(child.state() == QProcess::NotRunning, 20000);
  QCOMPARE(child.exitCode(), 86);
  QVERIFY(!QFileInfo::exists(spec.destination));
  const QString part = spec.destination + ".narcissus.part";
  const auto meta = QJsonDocument::fromJson(Bytes(part + ".json")).object();
  const qint64 recorded = meta["bytes"].toInteger(-1),
               actual = QFileInfo(part).size();
  if (checkpoint == 0) {
    QCOMPARE(recorded, 4096);
    QCOMPARE(actual, 4096);
  }
  if (checkpoint == 1) {
    QCOMPARE(recorded, 0);
    QCOMPARE(actual, 4096);
  }
  if (checkpoint == 2) {
    QCOMPARE(recorded, 0);
    QCOMPARE(actual, 0);
  }
  if (checkpoint == 3) {
    QCOMPARE(recorded, 0);
    QCOMPARE(actual, status == 200 ? 65536 : 0);
  }
  if (checkpoint == 4) {
    QCOMPARE(recorded, status == 200 ? 65536 : 0);
    QCOMPARE(actual, recorded);
  }
  // Resume against the same origin, with real range responses and final bytes.
  server.handler = [&](auto* socket, const auto& request) {
    if (request.contains("Range: bytes=4096-"))
      HttpFixture::Reply(socket, body.mid(4096), 206,
                         "Content-Range: bytes 4096-65535/65536\r\n");
    else if (request.contains("Range: bytes=65536-"))
      HttpFixture::Reply(socket, {}, 416, "Content-Range: bytes */65536\r\n");
    else
      HttpFixture::Reply(socket, body);
  };
  DownloadResult download;
  const auto resumed = Execute(temp.path(), [&](TaskContext& context) {
    NetworkCounter counter;
    download = DownloadService(LocalPolicy()).Run(spec, context, counter);
    return download.error;
  });
  QVERIFY2(!download.error, download.error.code.c_str());
  QCOMPARE(Bytes(spec.destination), body);
  const qint64 expected = recorded == body.size() ? 0 : body.size() - recorded;
  QCOMPARE(resumed.task.completed, expected);
  QCOMPARE(resumed.task.total, -1);
}
void RuntimeServicesTests::metadataStreamBudgets_data() {
  QTest::addColumn<bool>("gzip");
  QTest::addColumn<int>("limit_kind");
  for (bool gzip : {false, true})
    for (int kind : {0, 1, 2})
      QTest::newRow(qPrintable(
          QString("%1-budget-%2").arg(gzip ? "gzip" : "tar").arg(kind)))
          << gzip << kind;
}
void RuntimeServicesTests::metadataStreamBudgets() {
  QFETCH(bool, gzip);
  QFETCH(int, limit_kind);
  TestDirectory temp;
  const QByteArray raw = TarMetadata(8 * 1024 * 1024);
  const QByteArray bytes = gzip ? GzipBytes(raw) : raw;
  QVERIFY(!bytes.isEmpty());
  if (gzip) QVERIFY(bytes.size() < 12000);
  const QString file = temp.filePath("pax.archive"),
                parent = temp.filePath("extract");
  QVERIFY(Write(file, bytes));
  ArchiveBudget budget;
  if (limit_kind == 0) {
    budget.max_total_bytes = 1024;
    budget.max_expansion_ratio = 2;
  }
  if (limit_kind == 1) {
    budget.max_total_bytes = 16 * 1024 * 1024;
    budget.max_expansion_ratio = 2;
  }
  if (limit_kind == 2) {
    budget.max_total_bytes = 16 * 1024 * 1024;
    budget.max_expansion_ratio = 1000;
  }
  ArchiveResult result;
  Execute(temp.path(), [&](TaskContext& context) {
    result = SafeArchive::Extract(file, parent, context, budget);
    return result.error;
  });
  QCOMPARE(result.error.code, "archive.budget");
  QVERIFY(result.staging.isEmpty());
  QCOMPARE(
      QDir(parent)
          .entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot)
          .size(),
      0);
}
void RuntimeServicesTests::gzipIntegrity_data() {
  QTest::addColumn<QString>("fault");
  for (const auto& fault :
       {"valid", "crc", "isize", "truncated-trailer", "truncated-deflate",
        "junk", "partial-member", "bad-header-flags", "bad-compression-method",
        "nested-gzip", "plain-tar-junk", "valid-multimember", "malformed-pax"})
    QTest::newRow(fault) << QString::fromLatin1(fault);
}
void RuntimeServicesTests::gzipIntegrity() {
  QFETCH(QString, fault);
  TestDirectory temp;
  const auto raw = TarMetadata(16);
  QByteArray bytes = GzipBytes(raw);
  QVERIFY(!bytes.isEmpty());
  if (fault == "crc") bytes[bytes.size() - 8] ^= 0x01;
  if (fault == "isize") bytes[bytes.size() - 4] ^= 0x01;
  if (fault == "truncated-trailer") bytes.chop(1);
  if (fault == "truncated-deflate") bytes.resize(bytes.size() / 2);
  if (fault == "junk") bytes += "junk";
  if (fault == "partial-member") bytes += QByteArray("\x1f\x8b", 2);
  if (fault == "bad-header-flags") bytes[3] |= 0xe0;
  if (fault == "bad-compression-method") bytes[2] = 0;
  if (fault == "nested-gzip") bytes = GzipBytes(bytes);
  if (fault == "plain-tar-junk") bytes = raw + QByteArray(512, 'x');
  if (fault == "valid-multimember")
    bytes = GzipBytes(raw.left(512)) + GzipBytes(raw.mid(512));
  if (fault == "malformed-pax") {
    auto malformed = raw;
    malformed[512] = 'X';
    bytes = GzipBytes(malformed);
  }
  const QString archive = temp.filePath("archive"),
                parent = temp.filePath("extract");
  QVERIFY(Write(archive, bytes));
  ArchiveResult result;
  Execute(temp.path(), [&](TaskContext& context) {
    result = SafeArchive::Extract(archive, parent, context);
    return result.error;
  });
  if (fault == "valid" || fault == "valid-multimember") {
    QVERIFY2(!result.error, result.error.code.c_str());
    QCOMPARE(Bytes(result.staging + "/file"), "1234567");
    QVERIFY(SafeArchive::Discard(result.staging));
  } else {
    QVERIFY2(result.error, qPrintable(fault));
    QVERIFY(result.staging.isEmpty());
  }
  QCOMPARE(
      QDir(parent)
          .entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot)
          .size(),
      0);
}
void RuntimeServicesTests::metadataCancellation() {
  TestDirectory temp;
  const QString file = temp.filePath("large.gz"),
                parent = temp.filePath("extract");
  QVERIFY(Write(file, GzipBytes(TarMetadata(64 * 1024 * 1024))));
  ArchiveBudget budget;
  budget.max_total_bytes = 128 * 1024 * 1024;
  budget.max_expansion_ratio = 1000;
  ArchiveResult result;
  bool observed = false;
  const auto job = Execute(
      temp.path(),
      [&](TaskContext& context) {
        result = SafeArchive::Extract(file, parent, context, budget);
        return result.error;
      },
      10000,
      [&](TaskCoordinator* coordinator, const QString& id) {
        auto* poll = new QTimer(coordinator);
        poll->setInterval(1);
        connect(poll, &QTimer::timeout, coordinator,
                [&, poll, coordinator, id] {
                  if (!QDir(parent)
                           .entryList({".narcissus-tar-*"},
                                      QDir::Files | QDir::Hidden)
                           .isEmpty()) {
                    observed = true;
                    coordinator->Cancel(id);
                    poll->stop();
                  }
                });
        poll->start();
      });
  QVERIFY(observed);
  QCOMPARE(job.task.state, domain::TaskState::kCanceled);
  QCOMPARE(result.error.code, "task.canceled");
  QVERIFY(result.staging.isEmpty());
  QCOMPARE(
      QDir(parent)
          .entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot)
          .size(),
      0);
}
void RuntimeServicesTests::httpsPolicy() {
  QVERIFY(HttpClient::AllowedUrl(QUrl("https://example.org/file"), {}));
  QVERIFY(!HttpClient::AllowedUrl(QUrl("http://127.0.0.1/file"), {}));
  QVERIFY(HttpClient::AllowedUrl(QUrl("http://127.0.0.1/file"), LocalPolicy()));
  QVERIFY(
      !HttpClient::AllowedUrl(QUrl("http://localhost/file"), LocalPolicy()));
  QVERIFY(
      !HttpClient::AllowedUrl(QUrl("http://example.org/file"), LocalPolicy()));
  QVERIFY(!HttpClient::AllowedUrl(
      QUrl("https://name:password@example.org/file"), {}));
}
void RuntimeServicesTests::redirectHeaders() {
  TestDirectory temp;
  HttpFixture first, second;
  HttpResult response;
  first.handler = [&](auto* socket, const auto&) {
    HttpFixture::Reply(socket, {}, 302,
                       "Location: " + second.url().toEncoded() + "\r\n");
  };
  second.handler = [](auto* socket, const auto&) {
    HttpFixture::Reply(socket, "safe");
  };
  Execute(temp.path(), [&](TaskContext& context) {
    NetworkCounter counter;
    response =
        HttpClient(LocalPolicy())
            .Get(first.url(), context, counter, 4096,
                 {{"Range", "bytes=1-"}, {"If-Range", "opaque-validator"}});
    return response.error;
  });
  QVERIFY2(!response.error, response.error.code.c_str());
  QCOMPARE(response.body, "safe");
  QCOMPARE(second.requests.size(), 1);
  QVERIFY(second.requests[0].contains("Range: bytes=1-"));
  QVERIFY(!second.requests[0].contains("If-Range"));
  QVERIFY(!second.requests[0].contains("Cookie:"));
  QVERIFY(!HttpClient::AllowedRedirect(QUrl("https://example.org/file"),
                                       second.url(), LocalPolicy()));
  QVERIFY(!HttpClient::AllowedRedirect(
      QUrl("https://example.org/file?jwt=secret"),
      QUrl("https://other.org/file?jwt=secret"), {}));
  QVERIFY(HttpClient::AllowedRedirect(
      QUrl("https://example.org:443/file?jwt=secret"),
      QUrl("https://example.org/file?jwt=secret"), {}));
}
void RuntimeServicesTests::rejectUntrustedTls() {
  TestDirectory temp;
  TlsFixture server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  const QUrl url(QString("https://127.0.0.1:%1/file").arg(server.serverPort()));
  HttpResult response;
  const auto job = Execute(temp.path(), [&](TaskContext& context) {
    NetworkCounter counter;
    response = HttpClient(LocalPolicy()).Get(url, context, counter);
    return response.error;
  });
  QVERIFY(job.finished);
  QCOMPARE(response.error.code, "http.tls");
  QVERIFY(response.body.isEmpty());
}
void RuntimeServicesTests::httpLimitsAndRedirects() {
  TestDirectory temp;
  HttpFixture server;
  HttpResult response;
  server.handler = [](auto* socket, const auto&) {
    HttpFixture::Reply(socket, QByteArray(2048, 'x'));
  };
  auto job = Execute(temp.path(), [&](TaskContext& context) {
    NetworkCounter counter;
    response =
        HttpClient(LocalPolicy()).Get(server.url(), context, counter, 1024);
    return response.error;
  });
  QVERIFY(job.finished);
  QCOMPARE(response.error.code, "http.size");
  QVERIFY(server.requests[0].contains("User-Agent: narcissus/"));
  server.handler = [&](auto* socket, const auto&) {
    HttpFixture::Reply(socket, {}, 302,
                       "Location: http://example.org/file\r\n");
  };
  job = Execute(temp.path(), [&](TaskContext& context) {
    NetworkCounter counter;
    response = HttpClient(LocalPolicy()).Get(server.url(), context, counter);
    return response.error;
  });
  QCOMPARE(response.error.code, "http.redirect");
  server.handler = [&](auto* socket, const auto&) {
    HttpFixture::Reply(socket, {}, 302,
                       "Location: " + server.url().toEncoded() + "\r\n");
  };
  Execute(temp.path(), [&](TaskContext& context) {
    NetworkCounter counter;
    response = HttpClient(LocalPolicy()).Get(server.url(), context, counter);
    return response.error;
  });
  QCOMPARE(response.error.code, "http.redirect");
  server.handler = [](auto*, const auto&) {};
  Execute(temp.path(), [&](TaskContext& context) {
    NetworkCounter counter;
    response = HttpClient(LocalPolicy()).Get(server.url(), context, counter);
    return response.error;
  });
  QCOMPARE(response.error.code, "http.timeout");
  Execute(temp.path(), [&](TaskContext& context) {
    NetworkCounter counter;
    response = HttpClient(LocalPolicy())
                   .Get(server.url(), context, counter, 4096,
                        {{"Authorization", "private"}});
    return response.error;
  });
  QCOMPARE(response.error.code, "http.credentials");
}
void RuntimeServicesTests::downloadSuccessAndExisting() {
  TestDirectory temp;
  HttpFixture server;
  const QByteArray body(128 * 1024, 'a');
  const auto spec = Spec(server.url(), temp.filePath("asset"), body);
  DownloadResult download;
  qint64 received = 0;
  server.handler = [&](auto* socket, const auto&) {
    HttpFixture::Reply(socket, body);
  };
  auto run = [&] {
    return Execute(temp.path(), [&](TaskContext& context) {
      NetworkCounter counter;
      download = DownloadService(LocalPolicy()).Run(spec, context, counter);
      received = counter.received;
      return download.error;
    });
  };
  auto job = run();
  QVERIFY2(!download.error, download.error.code.c_str());
  QVERIFY(job.finished);
  QCOMPARE(Bytes(spec.destination), body);
  QCOMPARE(received, body.size());
  QCOMPARE(job.task.completed, received);
  QCOMPARE(job.task.total, -1);
  QVERIFY(!QFileInfo::exists(spec.destination + ".narcissus.part"));
  run();
  QVERIFY(download.reused);
  QCOMPARE(received, 0);
  QVERIFY(Write(spec.destination, "keep-existing"));
  run();
  QCOMPARE(download.error.code, "download.exists");
  QCOMPARE(Bytes(spec.destination), "keep-existing");
}
void RuntimeServicesTests::resume_data() {
  QTest::addColumn<int>("status");
  QTest::newRow("206-offset") << 206;
  QTest::newRow("200-full-fallback") << 200;
  QTest::newRow("416-restart") << 416;
}
void RuntimeServicesTests::resume() {
  QFETCH(int, status);
  TestDirectory temp;
  HttpFixture server;
  const QByteArray body(65536, 'b');
  auto spec = Spec(server.url(), temp.filePath("asset"), body);
  DownloadResult download;
  server.handler = [&](auto* socket, const auto&) {
    socket->write(
        "HTTP/1.1 200 OK\r\nContent-Length: 65536\r\nETag: "
        "\"fixture\"\r\n\r\n" +
        body.left(4096));
    socket->disconnectFromHost();
  };
  Execute(temp.path(), [&](TaskContext& context) {
    NetworkCounter counter;
    download = DownloadService(LocalPolicy()).Run(spec, context, counter);
    return download.error;
  });
  QCOMPARE(download.error.code, "http.network");
  QCOMPARE(QFileInfo(spec.destination + ".narcissus.part").size(), 4096);
  int requests = 0;
  server.handler = [&](auto* socket, const QByteArray& request) {
    ++requests;
    if (status == 416 && requests == 1) {
      HttpFixture::Reply(socket, {}, 416, "Content-Range: bytes */65536\r\n");
      return;
    }
    if (status == 206) {
      QVERIFY(request.contains("Range: bytes=4096-"));
      HttpFixture::Reply(socket, body.mid(4096), 206,
                         "Content-Range: bytes 4096-65535/65536\r\n");
    } else
      HttpFixture::Reply(socket, body);
  };
  spec.max_attempts = 3;
  auto job = Execute(temp.path(), [&](TaskContext& context) {
    NetworkCounter counter;
    download = DownloadService(LocalPolicy()).Run(spec, context, counter);
    return download.error;
  });
  QVERIFY2(!download.error, download.error.code.c_str());
  QVERIFY(job.finished);
  QCOMPARE(Bytes(spec.destination), body);
}
void RuntimeServicesTests::rangeReject() {
  TestDirectory temp;
  HttpFixture server;
  const QByteArray body(32, 'c');
  const auto spec = Spec(server.url(), temp.filePath("asset"), body);
  DownloadResult download;
  server.handler = [&](auto* socket, const auto&) {
    HttpFixture::Reply(socket, body, 206, "Content-Range: bytes 1-32/33\r\n");
  };
  Execute(temp.path(), [&](TaskContext& context) {
    NetworkCounter counter;
    download = DownloadService(LocalPolicy()).Run(spec, context, counter);
    return download.error;
  });
  QCOMPARE(download.error.code, "download.range");
  QVERIFY(!QFileInfo::exists(spec.destination));
}
void RuntimeServicesTests::checksumMismatch() {
  TestDirectory temp;
  HttpFixture server;
  auto spec = Spec(server.url(), temp.filePath("asset"), "expected");
  DownloadResult download;
  server.handler = [](auto* socket, const auto&) {
    HttpFixture::Reply(socket, "tampered");
  };
  Execute(temp.path(), [&](TaskContext& context) {
    NetworkCounter counter;
    download = DownloadService(LocalPolicy()).Run(spec, context, counter);
    return download.error;
  });
  QCOMPARE(download.error.code, "download.hash");
  QVERIFY(!QFileInfo::exists(spec.destination));
}
void RuntimeServicesTests::retryCounters() {
  TestDirectory temp;
  HttpFixture server;
  const QByteArray body(65536, 'r');
  auto spec = Spec(server.url(), temp.filePath("asset"), body);
  spec.max_attempts = 3;
  int attempt = 0;
  DownloadResult download;
  qint64 received = 0;
  server.handler = [&](auto* socket, const auto&) {
    if (++attempt == 1) {
      socket->write("HTTP/1.1 200 OK\r\nContent-Length: 65536\r\n\r\n" +
                    body.left(4096));
      socket->disconnectFromHost();
    } else
      HttpFixture::Reply(socket, body);  // ignores Range, starts over
  };
  auto job = Execute(temp.path(), [&](TaskContext& context) {
    NetworkCounter counter;
    download = DownloadService(LocalPolicy()).Run(spec, context, counter);
    received = counter.received;
    return download.error;
  });
  QVERIFY(!download.error);
  QCOMPARE(received, 65536 + 4096);
  QCOMPARE(job.task.completed, received);
  QCOMPARE(job.task.total, -1);
  QCOMPARE(Bytes(spec.destination), body);
}
void RuntimeServicesTests::pauseAndResume() {
  TestDirectory temp;
  HttpFixture server;
  const QByteArray body(65536, 'p');
  const auto spec = Spec(server.url(), temp.filePath("asset"), body);
  auto control = std::make_shared<TransferControl>();
  DownloadResult download;
  server.handler = [&](auto* socket, const auto&) {
    socket->write("HTTP/1.1 200 OK\r\nContent-Length: 65536\r\n\r\n" +
                  body.left(4096));
    QTimer::singleShot(50, &server, [control] { control->paused.store(true); });
  };
  Execute(temp.path(), [&](TaskContext& context) {
    NetworkCounter counter;
    download =
        DownloadService(LocalPolicy()).Run(spec, context, counter, control);
    return download.error;
  });
  QCOMPARE(download.error.code, "download.paused");
  QVERIFY(!QFileInfo::exists(spec.destination));
  control->paused.store(false);
  server.handler = [&](auto* socket, const auto&) {
    HttpFixture::Reply(socket, body.mid(4096), 206,
                       "Content-Range: bytes 4096-65535/65536\r\n");
  };
  Execute(temp.path(), [&](TaskContext& context) {
    NetworkCounter counter;
    download =
        DownloadService(LocalPolicy()).Run(spec, context, counter, control);
    return download.error;
  });
  QVERIFY2(!download.error, download.error.code.c_str());
  QCOMPARE(Bytes(spec.destination), body);
}
void RuntimeServicesTests::cancelAndResume() {
  TestDirectory temp;
  HttpFixture server;
  const QByteArray body(65536, 'q');
  const auto spec = Spec(server.url(), temp.filePath("asset"), body);
  DownloadResult download;
  server.handler = [&](auto* socket, const auto&) {
    socket->write("HTTP/1.1 200 OK\r\nContent-Length: 65536\r\n\r\n" +
                  body.left(4096));
  };
  auto job = Execute(
      temp.path(),
      [&](TaskContext& context) {
        NetworkCounter counter;
        download = DownloadService(LocalPolicy()).Run(spec, context, counter);
        return download.error;
      },
      5000,
      [&](TaskCoordinator* coordinator, const QString& id) {
        QTimer::singleShot(120, coordinator,
                           [coordinator, id] { coordinator->Cancel(id); });
      });
  QCOMPARE(job.task.state, domain::TaskState::kCanceled);
  QCOMPARE(download.error.code, "task.canceled");
  server.handler = [&](auto* socket, const auto&) {
    HttpFixture::Reply(socket, body.mid(4096), 206,
                       "Content-Range: bytes 4096-65535/65536\r\n");
  };
  Execute(temp.path(), [&](TaskContext& context) {
    NetworkCounter counter;
    download = DownloadService(LocalPolicy()).Run(spec, context, counter);
    return download.error;
  });
  QVERIFY2(!download.error, download.error.code.c_str());
  QCOMPARE(Bytes(spec.destination), body);
}
void RuntimeServicesTests::unownedPartial() {
  TestDirectory temp;
  const auto spec =
      Spec(QUrl("https://example.org/file"), temp.filePath("asset"), "body");
  QVERIFY(Write(spec.destination + ".narcissus.part", "foreign"));
  DownloadResult download;
  Execute(temp.path(), [&](TaskContext& context) {
    NetworkCounter counter;
    download = DownloadService().Run(spec, context, counter);
    return download.error;
  });
  QCOMPARE(download.error.code, "download.resume");
  QCOMPARE(Bytes(spec.destination + ".narcissus.part"), "foreign");
}
void RuntimeServicesTests::crashPrefixRecovery() {
  TestDirectory temp;
  HttpFixture server;
  const QByteArray body(65536, 'k');
  const auto spec = Spec(server.url(), temp.filePath("asset"), body);
  DownloadResult download;
  server.handler = [&](auto* socket, const auto&) {
    socket->write("HTTP/1.1 200 OK\r\nContent-Length: 65536\r\n\r\n" +
                  body.left(4096));
    socket->disconnectFromHost();
  };
  Execute(temp.path(), [&](TaskContext& context) {
    NetworkCounter counter;
    download = DownloadService(LocalPolicy()).Run(spec, context, counter);
    return download.error;
  });
  QCOMPARE(download.error.code, "http.network");
  QFile file(spec.destination + ".narcissus.part");
  QVERIFY(file.open(QIODevice::Append));
  file.write("uncommitted-crash-tail");
  file.close();
  server.handler = [&](auto* socket, const auto& request) {
    QVERIFY(request.contains("Range: bytes=4096-"));
    HttpFixture::Reply(socket, body.mid(4096), 206,
                       "Content-Range: bytes 4096-65535/65536\r\n");
  };
  Execute(temp.path(), [&](TaskContext& context) {
    NetworkCounter counter;
    download = DownloadService(LocalPolicy()).Run(spec, context, counter);
    return download.error;
  });
  QVERIFY2(!download.error, download.error.code.c_str());
  QCOMPARE(Bytes(spec.destination), body);
}
void RuntimeServicesTests::complete416() {
  TestDirectory temp;
  HttpFixture server;
  const QByteArray body(65536, 'f');
  auto spec = Spec(server.url(), temp.filePath("asset"), body);
  DownloadResult download;
  auto control = std::make_shared<TransferControl>();
  // HTTP chunked response never terminates, leaving a complete body at pause.
  server.handler = [&](auto* socket, const auto&) {
    socket->write(
        "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n10000\r\n" +
        body + "\r\n");
    QTimer::singleShot(80, &server, [control] { control->paused.store(true); });
  };
  Execute(temp.path(), [&](TaskContext& context) {
    NetworkCounter counter;
    download =
        DownloadService(LocalPolicy()).Run(spec, context, counter, control);
    return download.error;
  });
  QCOMPARE(download.error.code, "download.paused");
  QCOMPARE(QFileInfo(spec.destination + ".narcissus.part").size(), body.size());
  control->paused.store(false);
  server.handler = [&](auto* socket, const auto& request) {
    QVERIFY(request.contains("Range: bytes=65536-"));
    HttpFixture::Reply(socket, {}, 416, "Content-Range: bytes */65536\r\n");
  };
  Execute(temp.path(), [&](TaskContext& context) {
    NetworkCounter counter;
    download =
        DownloadService(LocalPolicy()).Run(spec, context, counter, control);
    return download.error;
  });
  QVERIFY2(!download.error, download.error.code.c_str());
  QCOMPARE(Bytes(spec.destination), body);
}
void RuntimeServicesTests::hardlinkedPartial() {
#ifdef Q_OS_WIN
  TestDirectory temp;
  HttpFixture server;
  const auto spec = Spec(server.url(), temp.filePath("asset"), "data");
  DownloadResult download;
  server.handler = [](auto* socket, const auto&) {
    socket->write("HTTP/1.1 200 OK\r\nContent-Length: 4\r\n\r\nda");
    socket->disconnectFromHost();
  };
  Execute(temp.path(), [&](TaskContext& context) {
    NetworkCounter counter;
    download = DownloadService(LocalPolicy()).Run(spec, context, counter);
    return download.error;
  });
  const QString part = spec.destination + ".narcissus.part",
                outside = temp.filePath("outside");
  QProcess process;
  narcissus::qt::ConfigureConsoleOnlyHelper(process);
  process.start("cmd.exe",
                {"/c", "mklink", "/H", QDir::toNativeSeparators(outside),
                 QDir::toNativeSeparators(part)});
  QVERIFY(process.waitForFinished(3000));
  QCOMPARE(process.exitCode(), 0);
  Execute(temp.path(), [&](TaskContext& context) {
    NetworkCounter counter;
    download = DownloadService(LocalPolicy()).Run(spec, context, counter);
    return download.error;
  });
  QCOMPARE(download.error.code, "download.resume");
  QCOMPARE(Bytes(outside), "da");
#else
  QSKIP("Windows hardlink fixture");
#endif
}
void RuntimeServicesTests::retryCancellation() {
  TestDirectory temp;
  HttpFixture server;
  auto spec = Spec(server.url(), temp.filePath("asset"), "data");
  spec.max_attempts = 5;
  spec.backoff_ms = 2000;
  server.handler = [](auto* socket, const auto&) {
    HttpFixture::Reply(socket, {}, 503);
  };
  QElapsedTimer timer;
  timer.start();
  DownloadResult download;
  const auto job = Execute(
      temp.path(),
      [&](TaskContext& context) {
        NetworkCounter counter;
        download = DownloadService(LocalPolicy()).Run(spec, context, counter);
        return download.error;
      },
      5000,
      [&](TaskCoordinator* coordinator, const QString& id) {
        QTimer::singleShot(150, coordinator,
                           [coordinator, id] { coordinator->Cancel(id); });
      });
  QCOMPARE(job.task.state, domain::TaskState::kCanceled);
  QVERIFY(timer.elapsed() < 1000);
  QCOMPARE(server.requests.size(), 1);
}
void RuntimeServicesTests::sourceMapping() {
  QCOMPARE(SourceSelector::KnownMirror(
               QUrl("https://libraries.minecraft.net/org/a/b.jar"))
               .toString(),
           "https://bmclapi2.bangbang93.com/maven/org/a/b.jar");
  QVERIFY(
      SourceSelector::KnownMirror(QUrl("https://example.org/file")).isEmpty());
  QVERIFY(SourceSelector::KnownMirror(
              QUrl("https://libraries.minecraft.net/a.jar?token=secret"))
              .isEmpty());
  QVERIFY(SourceSelector::KnownMirror(
              QUrl("https://libraries.minecraft.net/../file"))
              .isEmpty());
  TestDirectory temp;
  SourceSelection selection;
  Execute(temp.path(), [&](TaskContext& context) {
    NetworkCounter counter;
    selection =
        SourceSelector::Select(QUrl("https://example.org/file"),
                               SourceLock::kKnownMirror, context, counter);
    return selection.error;
  });
  QCOMPARE(selection.error.code, "source.unsupported");
}
void RuntimeServicesTests::entryNames_data() {
  QTest::addColumn<QString>("name");
  QTest::addColumn<bool>("safe");
  for (const auto& name :
       {"../x", "/x", "C:/x", "x:y", "CON", "CONIN$", "CONOUT$", "CLOCK$",
        "nul.txt", "COM1/file", "x/../y", "x//y", "x./y", "x /y",
        "\\\\server\\file", "\\\\?\\C:\\file", "file::$DATA", "x/./y", "x\\y"})
    QTest::newRow(name) << QString(name) << false;
  QTest::newRow("safe") << QString("runtime/bin/java.exe") << true;
  QTest::newRow("unicode") << QString::fromUtf8("运行时/配置.json") << true;
}
void RuntimeServicesTests::entryNames() {
  QFETCH(QString, name);
  QFETCH(bool, safe);
  QCOMPARE(SafeArchive::SafeEntryName(name), safe);
}
void RuntimeServicesTests::archiveMalice_data() {
  QTest::addColumn<int>("kind");
  QTest::addColumn<bool>("zip");
  for (int kind = 0; kind < 6; ++kind)
    for (bool zip : {false, true}) {
      if (kind == 5 && zip) continue;
      QTest::newRow(
          qPrintable(QString("%1-%2").arg(kind).arg(zip ? "zip" : "tar")))
          << kind << zip;
    }
}
void RuntimeServicesTests::archiveMalice() {
  QFETCH(int, kind);
  QFETCH(bool, zip);
  TestDirectory temp;
  QList<Entry> entries;
  if (kind == 0) entries = {{"../outside", "bad"}};
  if (kind == 1) entries = {{"same", "a"}, {"same", "b"}};
  if (kind == 2) entries = {{"Folder/a", "a"}, {"folder/b", "b"}};
  if (kind == 3) entries = {{"link", {}, AE_IFLNK, "../outside"}};
  if (kind == 4) entries = {{"file", "a"}, {"file/child", "b"}};
  if (kind == 5)
    entries = {{"original", "a"}, {"hard", {}, AE_IFREG, "original"}};
  const QString archive = temp.filePath("malicious.archive"),
                parent = temp.filePath("extract");
  QVERIFY(ArchiveFixture(archive, entries, zip));
  ArchiveResult extracted;
  Execute(temp.path(), [&](TaskContext& context) {
    extracted = SafeArchive::Extract(archive, parent, context);
    return extracted.error;
  });
  QVERIFY(extracted.error);
  QVERIFY(extracted.staging.isEmpty());
  QCOMPARE(
      QDir(parent)
          .entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot)
          .size(),
      0);
  QVERIFY(!QFileInfo::exists(temp.filePath("outside")));
}
void RuntimeServicesTests::archiveValidAndBudget() {
  TestDirectory temp;
  const QString archive = temp.filePath("good.zip"),
                parent = temp.filePath("extract");
  QVERIFY(ArchiveFixture(
      archive, {{"runtime/", {}, AE_IFDIR}, {"runtime/file", "hello"}}));
  ArchiveResult extracted;
  Execute(temp.path(), [&](TaskContext& context) {
    extracted = SafeArchive::Extract(archive, parent, context);
    return extracted.error;
  });
  QVERIFY2(!extracted.error, extracted.error.code.c_str());
  QCOMPARE(Bytes(extracted.staging + "/runtime/file"), "hello");
  const QString final = parent + "/published";
  auto job = Execute(temp.path(), [&](TaskContext& context) {
    return SafeArchive::Publish(extracted.staging, final, context);
  });
  QVERIFY(!job.error);
  QCOMPARE(Bytes(final + "/runtime/file"), "hello");
  QVERIFY(ArchiveFixture(archive, {{"huge", QByteArray(512 * 1024, '0')}}));
  Execute(temp.path(), [&](TaskContext& context) {
    ArchiveBudget budget;
    budget.max_file_bytes = 100;
    extracted = SafeArchive::Extract(archive, parent, context, budget);
    return extracted.error;
  });
  QCOMPARE(extracted.error.code, "archive.budget");
  Execute(temp.path(), [&](TaskContext& context) {
    ArchiveBudget budget;
    budget.max_expansion_ratio = 2;
    extracted = SafeArchive::Extract(archive, parent, context, budget);
    return extracted.error;
  });
  QCOMPARE(extracted.error.code, "archive.budget");
  QCOMPARE(Bytes(final + "/runtime/file"), "hello");
}
void RuntimeServicesTests::archiveCancellation() {
  TestDirectory temp;
  const QString archive = temp.filePath("cancel.tar"),
                parent = temp.filePath("extract");
  QList<Entry> entries;
  for (int i = 0; i < 300; ++i)
    entries.append({QByteArray::number(i), QByteArray(4096, 'z')});
  QVERIFY(ArchiveFixture(archive, entries, false));
  ArchiveResult extracted;
  bool observed_staging = false;
  const auto job = Execute(
      temp.path(),
      [&](TaskContext& context) {
        extracted = SafeArchive::Extract(archive, parent, context);
        return extracted.error;
      },
      5000,
      [&](TaskCoordinator* coordinator, const QString& id) {
        auto* timer = new QTimer(coordinator);
        timer->setInterval(1);
        connect(timer, &QTimer::timeout, coordinator,
                [&, coordinator, timer, id] {
                  if (!QDir(parent)
                           .entryList(QDir::Dirs | QDir::Hidden |
                                      QDir::NoDotAndDotDot)
                           .isEmpty()) {
                    observed_staging = true;
                    coordinator->Cancel(id);
                    timer->stop();
                  }
                });
        timer->start();
      });
  QVERIFY(observed_staging);
  QCOMPARE(job.task.state, domain::TaskState::kCanceled);
  QVERIFY(extracted.staging.isEmpty());
  QCOMPARE(extracted.error.code, "task.canceled");
  QCOMPARE(
      QDir(parent)
          .entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot)
          .size(),
      0);
}
void RuntimeServicesTests::gzipArchive() {
  TestDirectory temp;
  const QString archive = temp.filePath("runtime.tar.gz"),
                parent = temp.filePath("extract");
  QVERIFY(ArchiveFixture(archive, {{"runtime/bin/java", "executable"}}, false,
                         true));
  ArchiveResult extracted;
  Execute(temp.path(), [&](TaskContext& context) {
    extracted = SafeArchive::Extract(archive, parent, context);
    return extracted.error;
  });
  QVERIFY2(!extracted.error, extracted.error.code.c_str());
  QCOMPARE(Bytes(extracted.staging + "/runtime/bin/java"), "executable");
  QVERIFY(SafeArchive::Discard(extracted.staging));
  auto bytes = Bytes(archive);
  bytes[bytes.size() / 2] ^= 0x7f;
  QVERIFY(Write(archive, bytes));
  Execute(temp.path(), [&](TaskContext& context) {
    extracted = SafeArchive::Extract(archive, parent, context);
    return extracted.error;
  });
  QVERIFY(extracted.error);
  QVERIFY(extracted.staging.isEmpty());
}
void RuntimeServicesTests::nativePublication() {
  TestDirectory temp;
  const QString source = temp.filePath("来源 file"),
                target = temp.filePath("目标 file");
  QVERIFY(Write(source, "new"));
  QVERIFY(Write(target, "keep"));
  QVERIFY(!AtomicPublish(source, target));
  QCOMPARE(Bytes(source), "new");
  QCOMPARE(Bytes(target), "keep");
  QVERIFY(QFile::remove(target));
  QVERIFY(AtomicPublish(source, target));
  QCOMPARE(Bytes(target), "new");
  QVERIFY(!QFileInfo::exists(source));
}
void RuntimeServicesTests::junctions() {
#ifdef Q_OS_WIN
  TestDirectory temp;
  const QString outside = temp.filePath("outside"),
                junction = temp.filePath("junction");
  QVERIFY(QDir().mkdir(outside));
  QVERIFY(Write(outside + "/marker", "untouched"));
  QProcess process;
  narcissus::qt::ConfigureConsoleOnlyHelper(process);
  process.start("cmd.exe",
                {"/c", "mklink", "/J", QDir::toNativeSeparators(junction),
                 QDir::toNativeSeparators(outside)});
  QVERIFY(process.waitForFinished(3000));
  QCOMPARE(process.exitCode(), 0);
  QVERIFY(QFileInfo(junction).isJunction());
  const auto spec =
      Spec(QUrl("https://example.org/file"), junction + "/asset", "body");
  DownloadResult download;
  Execute(temp.path(), [&](TaskContext& context) {
    NetworkCounter counter;
    download = DownloadService().Run(spec, context, counter);
    return download.error;
  });
  QCOMPARE(download.error.code, "download.spec");
  const QString archive = temp.filePath("good.zip");
  QVERIFY(ArchiveFixture(archive, {{"file", "hello"}}));
  ArchiveResult extracted;
  Execute(temp.path(), [&](TaskContext& context) {
    extracted = SafeArchive::Extract(archive, junction, context);
    return extracted.error;
  });
  QCOMPARE(extracted.error.code, "archive.policy");
  QCOMPARE(Bytes(outside + "/marker"), "untouched");
  QCOMPARE(QDir(outside).entryList(QDir::Files).size(), 1);
  QVERIFY(QDir().rmdir(junction));
#else
  QSKIP("Windows junction fixture");
#endif
}
void RuntimeServicesTests::probeFixture_data() {
  QTest::addColumn<QString>("mode");
  QTest::addColumn<int>("major");
  for (int major : {8, 17, 21, 25})
    QTest::newRow(qPrintable(QString::number(major)))
        << QString::number(major) << major;
  QTest::newRow("deadline") << QString("slow") << 0;
  QTest::newRow("bounded-output") << QString("large") << 0;
  QTest::newRow("invalid-output") << QString("invalid") << 0;
}
void RuntimeServicesTests::probeFixture() {
  QFETCH(QString, mode);
  QFETCH(int, major);
  TestDirectory temp;
  qputenv("NARCISSUS_TEST_JAVA_MODE", mode.toUtf8());
  JavaProbeResult probe;
  const auto job = Execute(temp.path(), [&](TaskContext& context) {
    probe = JavaRuntimeManager::Probe(QCoreApplication::applicationFilePath(),
                                      context, 250);
    return probe.error;
  });
  qunsetenv("NARCISSUS_TEST_JAVA_MODE");
  QVERIFY(job.finished);
  if (major) {
    QVERIFY2(!probe.error, probe.error.code.c_str());
    QCOMPARE(probe.runtime.major, major);
    QCOMPARE(probe.runtime.architecture, "x64");
  } else if (mode == "slow")
    QCOMPARE(probe.error.code, "java.timeout");
  else
    QVERIFY(probe.error);
}
void RuntimeServicesTests::realJava25() {
  TestDirectory temp;
  const QString executable = "C:/Program Files/Zulu/zulu-25/bin/java.exe";
  if (!QFileInfo::exists(executable))
    QSKIP("Java 25 not installed on this host");
  JavaProbeResult probe;
  Execute(temp.path(), [&](TaskContext& context) {
    probe = JavaRuntimeManager::Probe(executable, context);
    return probe.error;
  });
  QVERIFY2(!probe.error, probe.error.code.c_str());
  QCOMPARE(probe.runtime.major, 25);
  QCOMPARE(probe.runtime.architecture, "x64");
}
void RuntimeServicesTests::metadataValidation() {
  const QJsonObject package{{"link",
                             "https://github.com/adoptium/temurin25-binaries/"
                             "releases/download/test/jre.zip"},
                            {"checksum", QString(64, 'a')},
                            {"size", 1234},
                            {"name", "jre.zip"}};
  auto object = QJsonObject{{"version", QJsonObject{{"major", 25}}},
                            {"binary", QJsonObject{{"architecture", "x64"},
                                                   {"image_type", "jre"},
                                                   {"os", "windows"},
                                                   {"jvm_impl", "hotspot"},
                                                   {"package", package}}}};
  auto json = QJsonDocument(QJsonArray{object}).toJson();
  QVERIFY(!JavaRuntimeManager::ParseAsset(json, 25, "x64").error);
  QVERIFY(JavaRuntimeManager::ParseAsset(json, 21, "x64").error);
  QVERIFY(JavaRuntimeManager::ParseAsset(json, 25, "aarch64").error);
  auto binary = object["binary"].toObject();
  auto bad = package;
  bad["link"] = "http://example.org/private";
  binary["package"] = bad;
  object["binary"] = binary;
  QVERIFY(JavaRuntimeManager::ParseAsset(
              QJsonDocument(QJsonArray{object}).toJson(), 25, "x64")
              .error);
}
void RuntimeServicesTests::facadeJavaSelection() {
  TestDirectory temp;
  qputenv("NARCISSUS_TEST_JAVA_MODE", "25");
  ApplicationFacade facade(ResolveProfilePaths(temp.path()).paths);
  QTRY_VERIFY_WITH_TIMEOUT(facade.ready(), 5000);
  auto* java = facade.java();
  const QString id =
      java->scan(QUrl::fromLocalFile(QCoreApplication::applicationFilePath()));
  QVERIFY(!id.isEmpty());
  QTRY_VERIFY_WITH_TIMEOUT(!java->busy(), 30000);
  QVERIFY(java->error().isEmpty());
  bool found = false;
  for (const auto& entry : java->model()->entries())
    found |= entry.executable == QCoreApplication::applicationFilePath();
  QVERIFY(found);
  QVERIFY(!java->select(QCoreApplication::applicationFilePath()).isEmpty());
  QTRY_VERIFY_WITH_TIMEOUT(!java->busy(), 10000);
  QVERIFY(java->error().isEmpty());
  QCOMPARE(java->selectedPath(), QCoreApplication::applicationFilePath());
  const auto object =
      QJsonDocument::fromJson(Bytes(temp.filePath("java-selection.json")))
          .object();
  QCOMPARE(object["executable"].toString(), java->selectedPath());
  qunsetenv("NARCISSUS_TEST_JAVA_MODE");
  facade.BeginShutdown();
}
void RuntimeServicesTests::facadeDurableGate() {
  TestDirectory temp;
  qputenv("NARCISSUS_TEST_JAVA_MODE", "25");
  const auto paths = ResolveProfilePaths(temp.path()).paths;
  ApplicationFacade facade(paths);
  QTRY_VERIFY_WITH_TIMEOUT(facade.ready(), 5000);
  QVERIFY(FixtureSql(
      paths.database,
      "CREATE TRIGGER reject_terminal BEFORE UPDATE OF state ON tasks WHEN "
      "NEW.state=2 BEGIN SELECT RAISE(ABORT,'fixture'); END"));
  const QString id = facade.java()->scan(
      QUrl::fromLocalFile(QCoreApplication::applicationFilePath()));
  QVERIFY(!id.isEmpty());
  QTRY_COMPARE_WITH_TIMEOUT(facade.errorCode(), QString("task.persistence"),
                            30000);
  QVERIFY(facade.java()->busy());
  QCOMPARE(facade.java()->model()->rowCount(), 0);
  QVERIFY(FixtureSql(paths.database, "DROP TRIGGER reject_terminal"));
  QVERIFY(facade.retryTaskPersistence(id));
  QTRY_VERIFY_WITH_TIMEOUT(!facade.java()->busy(), 10000);
  QVERIFY(facade.java()->model()->rowCount() > 0);
  qunsetenv("NARCISSUS_TEST_JAVA_MODE");
  facade.BeginShutdown();
}
int ExistingZipProbe(const QString& archive, const QString& profile) {
  if (!QDir().mkpath(profile)) return 2;
  JavaProbeResult probe;
  const auto job = Execute(
      profile,
      [&](TaskContext& context) {
        const auto extracted = SafeArchive::Extract(archive, profile, context);
        if (extracted.error) return extracted.error;
        const auto roots =
            QDir(extracted.staging)
                .entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot |
                               QDir::NoSymLinks);
        if (roots.size() == 1)
          probe =
              JavaRuntimeManager::Probe(roots[0].absoluteFilePath(), context);
        else
          probe.error =
              MakeError("test.layout", "Unexpected JRE fixture layout.");
        const bool removed = SafeArchive::Discard(extracted.staging);
        if (probe.error) return probe.error;
        if (!removed)
          return MakeError("test.cleanup",
                           "Could not remove the owned fixture.");
        return domain::Error{};
      },
      120000);
  Write(profile + "/zip-probe.json",
        QJsonDocument(
            QJsonObject{{"finished", job.finished},
                        {"error", QString::fromStdString(job.error.code)},
                        {"major", probe.runtime.major},
                        {"version", probe.runtime.version},
                        {"architecture", probe.runtime.architecture}})
            .toJson());
  return job.finished && !job.error && probe.runtime.major == 8 &&
                 probe.runtime.architecture == "x64"
             ? 0
             : 1;
}
int LiveTest() {
  // Every explicit run installs a fresh Java 8, never a cached success. Kept
  // under build/.local for inspection, without modifying any system runtime.
  const QString root =
      QString::fromUtf8(NARCISSUS_LIVE_ROOT) + "/live-" + NewId();
  if (!QDir().mkpath(root)) return 2;
  JavaInstallResult installed;
  JavaRequirementsResult requirements;
  SourceSelection sources;
  const auto job = Execute(
      root,
      [&](TaskContext& context) {
        NetworkCounter counter;
        requirements =
            JavaRuntimeManager::CurrentRequirements(context, counter);
        if (requirements.error) return requirements.error;
        for (auto it = requirements.versions.cbegin();
             it != requirements.versions.cend(); ++it)
          std::printf("Official %s requires Java %d\n", qPrintable(it.key()),
                      it.value());
        sources =
            SourceSelector::Select(QUrl("https://piston-meta.mojang.com/mc/"
                                        "game/version_manifest_v2.json"),
                                   SourceLock::kAutomatic, context, counter);
        if (sources.error) return sources.error;
        for (const auto& source : sources.sources)
          std::printf("Available source %s: %lld ms\n",
                      qPrintable(source.url.host()),
                      static_cast<long long>(source.latency_ms));
        for (int major : {8, 17, 21, 25}) {
          const auto metadata =
              JavaRuntimeManager::QueryAsset(major, "x64", context, counter);
          if (metadata.error) return metadata.error;
          std::printf("Temurin %d verified metadata: %lld bytes\n", major,
                      static_cast<long long>(metadata.asset.size));
        }
        installed = JavaRuntimeManager::Install(
            8, "x64", root + "/runtimes", root + "/cache", context, counter);
        if (installed.error) return installed.error;
        std::printf(
            "Fresh Java: %s %s\nPath: %s\nMeasured network bytes: %lld\n",
            qPrintable(installed.runtime.version),
            qPrintable(installed.runtime.architecture),
            qPrintable(installed.runtime.executable),
            static_cast<long long>(counter.received));
        return domain::Error{};
      },
      15 * 60 * 1000);
  QJsonObject metadata;
  for (auto it = requirements.versions.cbegin();
       it != requirements.versions.cend(); ++it)
    metadata[it.key()] = it.value();
  QJsonArray source_results;
  for (const auto& source : sources.sources)
    source_results.append(QJsonObject{{"source", source.url.host()},
                                      {"latencyMs", source.latency_ms}});
  QElapsedTimer closed;
  closed.start();
  while (QFileInfo::exists(root + "/jobs.sqlite.lock") &&
         closed.elapsed() < 5000)
    QTest::qWait(2);
  Write(
      root + "/result.json",
      QJsonDocument(
          QJsonObject{
              {"finished", job.finished},
              {"error", QString::fromStdString(job.error.code)},
              {"requirements", metadata},
              {"sources", source_results},
              {"sourceErrors", QJsonArray::fromStringList(sources.errors)},
              {"installedMajor", installed.runtime.major},
              {"version", installed.runtime.version},
              {"executable", installed.runtime.executable},
              {"networkBytes", static_cast<qint64>(job.task.completed)},
              {"actualSource", installed.actual_source.toString(
                                   QUrl::RemoveQuery | QUrl::RemoveUserInfo)}})
          .toJson());
  if (!job.finished || job.error || installed.runtime.major != 8) {
    std::fprintf(stderr, "Live test failed: %s\n", job.error.code.c_str());
    return 1;
  }
  return 0;
}
}  // namespace narcissus::qt
int main(int argc, char* argv[]) {
  QCoreApplication application(argc, argv);
  const auto args = application.arguments();
  if (args.size() == 4 && args[1] == "--existing-zip-probe")
    return narcissus::qt::ExistingZipProbe(args[2], args[3]);
  if (args.size() == 5 && args[1] == "--crash-download") {
    auto spec = narcissus::qt::Spec(QUrl(args[3]), args[2] + "/asset",
                                    narcissus::qt::CrashBody());
    spec.max_attempts = 3;
    const int checkpoint = args[4].toInt();
    spec.checkpoint_observer =
        [checkpoint](narcissus::qt::DownloadCheckpoint observed) {
          if (static_cast<int>(observed) == checkpoint)
            narcissus::qt::CrashFixtureProcess();
        };
    narcissus::qt::Execute(
        args[2], [spec](narcissus::qt::TaskContext& context) {
          narcissus::qt::NetworkCounter counter;
          return narcissus::qt::DownloadService(narcissus::qt::LocalPolicy())
              .Run(spec, context, counter)
              .error;
        });
    return 87;
  }
  if (application.arguments().contains("-XshowSettings:properties")) {
    const QString mode = qEnvironmentVariable("NARCISSUS_TEST_JAVA_MODE");
    if (mode == "slow") QThread::msleep(2000);
    if (mode == "large") {
      std::fputs(QByteArray(128 * 1024, 'x').constData(), stdout);
      return 0;
    }
    if (mode == "invalid") {
      std::puts("invalid");
      return 0;
    }
    const QString version = mode == "8" ? "1.8.0_482" : mode + ".0.1";
    std::printf(
        "    java.version = %s\n    os.arch = amd64\n    java.vendor = "
        "Fixture\n",
        qPrintable(version));
    return 0;
  }
  if (application.arguments().contains("--live-test"))
    return narcissus::qt::LiveTest();
  narcissus::qt::RuntimeServicesTests tests;
  return QTest::qExec(&tests, argc, argv);
}
#include "runtime_services_tests.moc"
