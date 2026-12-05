// SPDX-License-Identifier: GPL-3.0-only
#include "qt/archive/safe_archive.h"

#include <archive.h>
#include <archive_entry.h>
#include <zlib.h>

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QMap>
#include <QRegularExpression>
#include <QSet>
#include <QStringDecoder>
#include <QTemporaryFile>
#include <QUuid>
#include <array>
#include <memory>
#include <optional>

#include "qt/diagnostics/error.h"
#include "qt/storage/atomic_publish.h"
#include "qt/storage/profile_paths.h"
namespace narcissus::qt {
namespace {
constexpr qint64 kChunk = 64 * 1024;
constexpr qint64 kMetadataLimit = 1024 * 1024;
domain::Error BadStream() {
  return MakeError("archive.data",
                   "Archive stream, header or checksum is invalid.");
}
domain::Error StreamBudget() {
  return MakeError("archive.budget",
                   "Archive stream exceeds extraction limits.");
}
// Snapshot the complete decoded stream before libarchive sees any header.
// Gzip-only inflate verifies every member's header, CRC32 and ISIZE trailer.
// No gzread transparent passthrough, ignored trailer or external filter.
domain::Error SnapshotTar(QFile& input, QTemporaryFile& output, bool gzip,
                          TaskContext& context, const ArchiveBudget& budget) {
  const qint64 limit =
      qMin(budget.max_total_bytes,
           qMax<qint64>(1, input.size()) * budget.max_expansion_ratio);
  qint64 raw = 0, decoded = 0;
  std::array<unsigned char, kChunk> in{}, out{};
  auto read = [&]() -> qint64 {
    const qint64 bytes =
        input.read(reinterpret_cast<char*>(in.data()), in.size());
    if (bytes > 0) raw += bytes;
    return bytes;
  };
  auto write = [&](const unsigned char* bytes, qint64 size) -> domain::Error {
    if (size > limit - decoded) return StreamBudget();
    if (output.write(reinterpret_cast<const char*>(bytes), size) != size)
      return MakeError("archive.io", "Cannot write the archive snapshot.");
    decoded += size;
    return {};
  };
  if (!input.seek(0)) return BadStream();
  if (!gzip) {
    for (;;) {
      if (auto error = context.Checkpoint()) return error;
      const qint64 bytes = read();
      if (bytes < 0) return BadStream();
      if (raw > budget.max_archive_bytes) return StreamBudget();
      if (bytes == 0) break;
      if (auto error = write(in.data(), bytes)) return error;
    }
  } else {
    z_stream stream{};
    if (inflateInit2(&stream, 15 + 16) != Z_OK) return BadStream();
    struct EndInflate {
      z_stream* stream;
      ~EndInflate() { inflateEnd(stream); }
    } end{&stream};
    int members = 0;
    for (;;) {
      if (auto error = context.Checkpoint()) return error;
      if (stream.avail_in == 0) {
        const qint64 bytes = read();
        if (bytes <= 0) return BadStream();  // Missing member/trailer.
        if (raw > budget.max_archive_bytes) return StreamBudget();
        stream.next_in = in.data();
        stream.avail_in = static_cast<uInt>(bytes);
      }
      // Decode at most one byte beyond the remaining budget, then reject;
      // neither the parser nor a large output allocation precedes that check.
      const uInt capacity =
          static_cast<uInt>(qMin<qint64>(kChunk, limit - decoded + 1));
      stream.next_out = out.data();
      stream.avail_out = capacity;
      const uInt previous = stream.avail_in;
      const int status = inflate(&stream, Z_NO_FLUSH);
      const qint64 produced = capacity - stream.avail_out;
      if (auto error = write(out.data(), produced)) return error;
      if (status == Z_STREAM_END) {
        if (++members > 1024) return StreamBudget();
        if (stream.avail_in == 0) {
          const qint64 bytes = read();
          if (bytes < 0) return BadStream();
          if (raw > budget.max_archive_bytes) return StreamBudget();
          if (bytes == 0) break;  // Every trailer verified, exact EOF.
          stream.next_in = in.data();
          stream.avail_in = static_cast<uInt>(bytes);
        }
        // Any suffix must be another complete, CRC/ISIZE-valid gzip member.
        auto* next = stream.next_in;
        const uInt available = stream.avail_in;
        if (inflateReset2(&stream, 15 + 16) != Z_OK) return BadStream();
        stream.next_in = next;
        stream.avail_in = available;
      } else if (status != Z_OK && status != Z_BUF_ERROR) {
        return BadStream();
      } else if (previous == stream.avail_in && produced == 0) {
        return BadStream();
      }
    }
  }
  if (auto error = context.Checkpoint()) return error;
  if (!output.flush() || !output.seek(0)) return BadStream();
  return {};
}
bool TarNumber(const QByteArray& field, qint64 limit, qint64* output) {
  quint64 value = 0;
  if (field.isEmpty() || limit < 0) return false;
  if (static_cast<unsigned char>(field[0]) & 0x80) {
    if (static_cast<unsigned char>(field[0]) & 0x40) return false;  // Negative.
    value = static_cast<unsigned char>(field[0]) & 0x7f;
    for (qsizetype i = 1; i < field.size(); ++i) {
      const auto byte = static_cast<unsigned char>(field[i]);
      if (value > (static_cast<quint64>(limit) - byte) / 256 || byte > limit)
        return false;
      value = value * 256 + byte;
    }
  } else {
    bool ended = false, started = false;
    for (char byte : field) {
      if (byte == 0 || byte == ' ') {
        if (started) ended = true;
        continue;
      }
      if (ended || byte < '0' || byte > '7' ||
          value > (static_cast<quint64>(limit) - (byte - '0')) / 8)
        return false;
      started = true;
      value = value * 8 + byte - '0';
    }
  }
  if (value > static_cast<quint64>(limit)) return false;
  *output = static_cast<qint64>(value);
  return true;
}
domain::Error PaxSize(const QByteArray& payload, std::optional<qint64>* size,
                      TaskContext& context, qint64 limit) {
  qsizetype offset = 0;
  while (offset < payload.size()) {
    if (auto error = context.Checkpoint()) return error;
    const qsizetype space = payload.indexOf(' ', offset);
    if (space < offset + 1 || space - offset > 12) return BadStream();
    const QByteArray number = payload.mid(offset, space - offset);
    for (char byte : number)
      if (byte < '0' || byte > '9') return BadStream();
    bool ok = false;
    const qint64 length = number.toLongLong(&ok);
    if (!ok || length <= space - offset + 2 ||
        length > payload.size() - offset ||
        payload[offset + length - 1] != '\n')
      return BadStream();
    const qsizetype equal = payload.indexOf('=', space + 1);
    if (equal < space + 2 || equal >= offset + length - 1) return BadStream();
    const QByteArray key = payload.mid(space + 1, equal - space - 1);
    if (key.startsWith("GNU.sparse"))
      return MakeError("archive.entry",
                       "Sparse archive metadata is unsupported.");
    if (key == "size") {
      const QByteArray value =
          payload.mid(equal + 1, offset + length - equal - 2);
      if (value.isEmpty())
        size->reset();
      else {
        for (char byte : value)
          if (byte < '0' || byte > '9') return BadStream();
        const qint64 parsed = value.toLongLong(&ok);
        if (!ok || parsed < 0 || parsed > limit) return StreamBudget();
        *size = parsed;
      }
    }
    offset += length;
  }
  return {};
}
// A fixed-size header pass caps metadata declarations before the parser can
// allocate them, and validates data spans, padding and complete EOF blocks.
// PAX size overrides are accounted for without materializing file contents.
domain::Error PreflightTar(QTemporaryFile& input, TaskContext& context,
                           const ArchiveBudget& budget) {
  if (input.size() < 1024 || input.size() % 512 != 0 || !input.seek(0))
    return BadStream();
  std::optional<qint64> global_size, next_size;
  for (;;) {
    if (auto error = context.Checkpoint()) return error;
    const QByteArray header = input.read(512);
    if (header.size() != 512) return BadStream();
    if (header == QByteArray(512, 0)) {
      if (input.read(512) != QByteArray(512, 0)) return BadStream();
      while (!input.atEnd()) {
        if (auto error = context.Checkpoint()) return error;
        const auto tail = input.read(kChunk);
        if (tail.isEmpty() || tail != QByteArray(tail.size(), 0))
          return BadStream();
      }
      return {};
    }
    qint64 checksum = 0, size = 0;
    if (!TarNumber(header.mid(148, 8), 512 * 255, &checksum) ||
        !TarNumber(header.mid(124, 12), budget.max_total_bytes, &size))
      return BadStream();
    qint64 unsigned_sum = 0, signed_sum = 0;
    for (int i = 0; i < 512; ++i) {
      const bool check_field = i >= 148 && i < 156;
      unsigned_sum += check_field ? 32 : static_cast<unsigned char>(header[i]);
      signed_sum += check_field ? 32 : static_cast<signed char>(header[i]);
    }
    if (checksum != unsigned_sum && checksum != signed_sum) return BadStream();
    const char type = header[156];
    const bool pax = type == 'x' || type == 'g';
    const bool metadata = pax || type == 'L' || type == 'K';
    if (metadata) {
      if (size > kMetadataLimit) return StreamBudget();
    } else {
      if (type != 0 && type != '0' && type != '1' && type != '2' &&
          type != '5' && type != '7')
        return MakeError("archive.entry", "Unsupported archive entry type.");
      if (next_size)
        size = *next_size;
      else if (global_size)
        size = *global_size;
      next_size.reset();
    }
    const qint64 padded = ((size + 511) / 512) * 512;
    if (padded > input.size() - input.pos()) return BadStream();
    if (pax) {
      const auto payload = input.read(size);  // At most 1 MiB, checked above.
      if (payload.size() != size) return BadStream();
      if (auto error = PaxSize(payload, type == 'g' ? &global_size : &next_size,
                               context, budget.max_total_bytes))
        return error;
      if (!input.seek(input.pos() + padded - size)) return BadStream();
    } else if (!input.seek(input.pos() + padded))
      return BadStream();
  }
}
}  // namespace
bool SafeArchive::SafeEntryName(const QString& input) {
  if (input.isEmpty() || input.size() > 1024 || input.contains(QChar::Null) ||
      input.startsWith('/') || input.startsWith('\\') || input.contains('\\') ||
      input.contains(QRegularExpression(R"([:<>"|?*\x00-\x1f])")))
    return false;
  QString name = input;
  if (name.endsWith('/')) name.chop(1);
  static const QRegularExpression reserved(
      "^(CON|CONIN[$]|CONOUT[$]|CLOCK[$]|PRN|AUX|NUL|COM[1-9¹²³]|LPT[1-9¹²³])(?"
      ":"
      "\\.|$)",
      QRegularExpression::CaseInsensitiveOption);
  for (const auto& part : name.split('/')) {
    if (part.isEmpty() || part == "." || part == ".." || part.endsWith('.') ||
        part.endsWith(' ') || reserved.match(part).hasMatch() ||
        part.size() > 255)
      return false;
  }
  return true;
}
bool SafeArchive::Discard(const QString& staging) {
  if (!QFileInfo(staging).fileName().startsWith(".narcissus-extract-") ||
      !IsSafeStoragePath(staging))
    return false;
  // Owned directory only; never follow a reparse point during cleanup.
  QStringList dirs;
  QDirIterator it(
      staging,
      QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System,
      QDirIterator::Subdirectories);
  while (it.hasNext()) {
    const QString path = it.next();
    const QFileInfo entry(path);
    if (!IsSafeStoragePath(path)) return false;
    if (entry.isDir())
      dirs.prepend(path);
    else if (!QFile::remove(path))
      return false;
  }
  for (const auto& path : dirs)
    if (!QDir().rmdir(path)) return false;
  return QDir().rmdir(staging);
}
ArchiveResult SafeArchive::Extract(const QString& archive_path,
                                   const QString& parent, TaskContext& context,
                                   ArchiveBudget budget) {
  ArchiveResult result;
  if (!IsSafeStoragePath(archive_path) || !IsSafeStoragePath(parent) ||
      !QFileInfo(archive_path).isFile() || budget.max_archive_bytes <= 0 ||
      budget.max_archive_bytes > 4LL * 1024 * 1024 * 1024 ||
      budget.max_total_bytes <= 0 ||
      budget.max_total_bytes > 8LL * 1024 * 1024 * 1024 ||
      budget.max_file_bytes <= 0 ||
      budget.max_file_bytes > 2LL * 1024 * 1024 * 1024 ||
      budget.max_entries <= 0 || budget.max_entries > 100000 ||
      budget.max_depth <= 0 || budget.max_depth > 64 ||
      budget.max_expansion_ratio <= 0 || budget.max_expansion_ratio > 1000 ||
      QFileInfo(archive_path).size() > budget.max_archive_bytes) {
    result.error =
        MakeError("archive.policy", "Invalid archive or extraction limits.");
    return result;
  }
  if (auto error = context.Checkpoint()) {
    result.error = error;
    return result;
  }
  if (!QDir().mkpath(parent)) {
    result.error = MakeError("archive.io", "Cannot create the staging parent.");
    return result;
  }
  QFile input(archive_path);
  if (!input.open(QIODevice::ReadOnly)) {
    result.error = BadStream();
    return result;
  }
  const QByteArray magic = input.peek(4);
  const bool zip = magic.startsWith(QByteArray("PK\x03\x04", 4)) ||
                   magic.startsWith(QByteArray("PK\x05\x06", 4));
  const bool gzip = magic.startsWith(QByteArray("\x1f\x8b", 2));
  QTemporaryFile snapshot(QDir(parent).filePath(".narcissus-tar-XXXXXX"));
  QString parser_path = archive_path;
  if (!zip) {
    if (!snapshot.open() || !IsSafeStoragePath(snapshot.fileName())) {
      result.error =
          MakeError("archive.io", "Cannot create the archive snapshot.");
      return result;
    }
    result.error = SnapshotTar(input, snapshot, gzip, context, budget);
    if (!result.error) result.error = PreflightTar(snapshot, context, budget);
    if (result.error) return result;
    parser_path = snapshot.fileName();
  }
  const QString staging =
      QDir(parent).filePath(".narcissus-extract-" +
                            QUuid::createUuid().toString(QUuid::WithoutBraces));
  if (!QDir().mkdir(staging)) {
    result.error =
        MakeError("archive.io", "Cannot create the staging directory.");
    return result;
  }
  auto fail = [&](domain::Error error) {
    Discard(staging);
    result.error = error;
    return result;
  };
  std::unique_ptr<struct archive, decltype(&archive_read_free)> reader(
      archive_read_new(), archive_read_free);
  if (zip)
    archive_read_support_format_zip(reader.get());
  else
    archive_read_support_format_tar(reader.get());
  archive_read_support_filter_none(reader.get());
#ifdef Q_OS_WIN
  const int opened = archive_read_open_filename_w(
      reader.get(), reinterpret_cast<const wchar_t*>(parser_path.utf16()),
      64 * 1024);
#else
  const int opened = archive_read_open_filename(
      reader.get(), QFile::encodeName(parser_path).constData(), 64 * 1024);
#endif
  if (opened != ARCHIVE_OK)
    return fail(MakeError("archive.open", "Cannot open the archive."));
  QSet<QString> entries, files, directory_spellings;
  QMap<QString, QString> spelling;
  int count = 0;
  qint64 total = 0;
  const qint64 compressed = qMax<qint64>(1, QFileInfo(archive_path).size());
  std::array<char, 64 * 1024> buffer{};
  struct archive_entry* entry = nullptr;
  int status;
  while ((status = archive_read_next_header(reader.get(), &entry)) ==
         ARCHIVE_OK) {
    if (auto error = context.Checkpoint()) return fail(error);
    const char* raw = archive_entry_pathname_utf8(entry);
    if (!raw)
      return fail(
          MakeError("archive.path", "Archive entry is not valid UTF-8."));
    QStringDecoder decoder(QStringDecoder::Utf8);
    QString name = decoder.decode(QByteArray(raw));
    if (decoder.hasError() || !SafeEntryName(name) ||
        name.count('/') >= budget.max_depth || ++count > budget.max_entries)
      return fail(
          MakeError("archive.path", "Unsafe or excessive archive paths."));
    if (name.endsWith('/')) name.chop(1);
    const QString key =
        name.normalized(QString::NormalizationForm_C).toCaseFolded();
    const auto type = archive_entry_filetype(entry);
    if ((type != AE_IFREG && type != AE_IFDIR) ||
        archive_entry_symlink(entry) || archive_entry_hardlink(entry) ||
        archive_entry_is_encrypted(entry) || entries.contains(key))
      return fail(MakeError(
          "archive.entry",
          "Links, special or duplicate archive entries are forbidden."));
    entries.insert(key);
    // Track spelling of every implicit ancestor too, not just explicit entries.
    const auto components = name.split('/');
    QString prefix;
    for (qsizetype i = 0; i < components.size(); ++i) {
      if (!prefix.isEmpty()) prefix += '/';
      prefix += components[i];
      const auto folded =
          prefix.normalized(QString::NormalizationForm_C).toCaseFolded();
      if ((spelling.contains(folded) && spelling.value(folded) != prefix) ||
          (i + 1 < components.size() && files.contains(folded)))
        return fail(MakeError("archive.collision", "Archive paths collide."));
      spelling.insert(folded, prefix);
      if (i + 1 < components.size()) directory_spellings.insert(folded);
    }
    if (type == AE_IFREG && directory_spellings.contains(key))
      return fail(MakeError("archive.collision",
                            "A file collides with an archive directory."));
    const QString output = QDir(staging).filePath(name);
    if (!IsSafeStoragePath(output))
      return fail(MakeError("archive.path", "Archive storage path is unsafe."));
    if (type == AE_IFDIR) {
      if (archive_entry_size(entry) != 0)
        return fail(MakeError("archive.entry",
                              "Directory entries cannot contain data."));
      if (!QDir().mkpath(output))
        return fail(
            MakeError("archive.io", "Cannot create an archive directory."));
      continue;
    }
    files.insert(key);
    const qint64 declared = archive_entry_size(entry);
    if (!archive_entry_size_is_set(entry) || declared < 0 ||
        declared > budget.max_file_bytes ||
        declared > budget.max_total_bytes - total)
      return fail(
          MakeError("archive.budget", "Archive exceeds extraction limits."));
    if (!QDir().mkpath(QFileInfo(output).absolutePath()) ||
        !IsSafeStoragePath(output))
      return fail(
          MakeError("archive.path", "Cannot create a safe archive path."));
    QFile file(output);
    if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly))
      return fail(MakeError("archive.io", "Cannot create an archive file."));
    qint64 written = 0;
    for (;;) {
      if (auto error = context.Checkpoint()) {
        file.close();
        return fail(error);
      }
      const la_ssize_t bytes =
          archive_read_data(reader.get(), buffer.data(), buffer.size());
      if (bytes < 0) {
        file.close();
        return fail(
            MakeError("archive.data", "Archive data or checksum is invalid."));
      }
      if (bytes == 0) break;
      if (written > declared - bytes ||
          total > budget.max_total_bytes - bytes ||
          (total + bytes) > compressed * budget.max_expansion_ratio) {
        file.close();
        return fail(
            MakeError("archive.budget", "Archive exceeds extraction limits."));
      }
      if (!IsSafeStoragePath(output) ||
          file.write(buffer.data(), bytes) != bytes) {
        file.close();
        return fail(MakeError("archive.io", "Cannot write the archive file."));
      }
      written += bytes;
      total += bytes;
    }
    if (written != declared || !file.flush()) {
      file.close();
      return fail(MakeError("archive.data", "Archive entry size is invalid."));
    }
#ifndef Q_OS_WIN
    if (archive_entry_perm(entry) & 0111)
      file.setPermissions(file.permissions() | QFileDevice::ExeOwner);
#endif
    file.close();
  }
  if (status != ARCHIVE_EOF || count == 0)
    return fail(MakeError("archive.data", "Archive is incomplete or empty."));
  if (auto error = context.Checkpoint()) return fail(error);
  result.staging = staging;
  return result;
}
domain::Error SafeArchive::Publish(const QString& staging,
                                   const QString& destination,
                                   TaskContext& context) {
  if (auto error = context.Checkpoint()) return error;
  if (!QFileInfo(staging).fileName().startsWith(".narcissus-extract-") ||
      !IsSafeStoragePath(staging) || !IsSafeStoragePath(destination) ||
      QFileInfo::exists(destination) ||
      QFileInfo(staging).absolutePath() !=
          QFileInfo(destination).absolutePath())
    return MakeError("archive.publish",
                     "Cannot publish this staging directory.");
  QDirIterator iterator(
      staging,
      QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System,
      QDirIterator::Subdirectories);
  int checked = 0;
  while (iterator.hasNext()) {
    if (auto error = context.Checkpoint()) return error;
    if (++checked > 100000 || !IsSafeStoragePath(iterator.next()))
      return MakeError("archive.publish", "Staging contains unsafe entries.");
  }
  if (!AtomicPublish(staging, destination))
    return MakeError("archive.publish",
                     "Cannot publish the extracted directory.");
  return {};
}
}  // namespace narcissus::qt
