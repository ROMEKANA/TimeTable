#include "sharedSession.h"
#include "dataIntegrity.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSet>
#include <QSysInfo>
#include <QUuid>
#include <algorithm>
#include <filesystem>
#include <limits>

#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif

namespace SharedSession
{
namespace
{
const QString RunLock = ".timetable.lock";
const QString UpdateLock = ".timetable-update.lock";
const QString StatusDir = ".timetable-status";
constexpr int MaxRecordBytes = 16384;
constexpr int FutureToleranceSeconds = 60;
const QRegularExpression Version(R"(\A[0-9]+\.[0-9]+\.[0-9]+\z)");
const QRegularExpression Timestamp(R"(\A[0-9]{4}-[0-9]{2}-[0-9]{2}T[0-9]{2}:[0-9]{2}:[0-9]{2}(?:\.[0-9]{3})?Z\z)");
const QRegularExpression SessionId(R"(\A[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}\z)");

std::filesystem::path nativePath(const QString &path)
{
#ifdef Q_OS_WIN
    return std::filesystem::path(path.toStdWString());
#else
    return std::filesystem::path(QFile::encodeName(path).constData());
#endif
}

// 存在しない場合と、アクセス不能やリンクの場合を区別する。
std::filesystem::file_status fileStatus(const QString &path)
{
    std::error_code error;
    const auto status = std::filesystem::symlink_status(nativePath(path), error);
    if (error == std::errc::no_such_file_or_directory) return std::filesystem::file_status(std::filesystem::file_type::not_found);
    return error ? std::filesystem::file_status{} : status;
}

QString localHost()
{
#ifdef Q_OS_WIN
    return qEnvironmentVariable("COMPUTERNAME");
#else
    return QSysInfo::machineHostName();
#endif
}

// 他のPCのPIDではローカルのプロセスを調べない。アクセス拒否も生存の可能性として扱う。
bool possiblyLocalProcess(const QJsonObject &fields)
{
#ifdef Q_OS_WIN
    const qint64 pid = fields.value("pid").toInteger();
    if (pid <= 0 || pid > std::numeric_limits<quint32>::max() ||
        fields.value("hostname").toString().compare(localHost(), Qt::CaseInsensitive) != 0)
    {
        return false;
    }
    const HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, static_cast<DWORD>(pid));
    if (!process) return GetLastError() != ERROR_INVALID_PARAMETER;
    const bool alive = WaitForSingleObject(process, 0) != WAIT_OBJECT_0;
    CloseHandle(process);
    return alive;
#else
    return false;
#endif
}

QDateTime parseUtc(const QJsonValue &value)
{
    const QString text = value.toString();
    return Timestamp.match(text).hasMatch() ? QDateTime::fromString(text, Qt::ISODateWithMs) : QDateTime{};
}

// JSONの項目とファイル名、日時をPowerShell側と同じ条件で照合する。
Record readRecord(const QString &path, bool legacy, const QDateTime &now)
{
    Record record;
    record.path = path;
    const QFileInfo info(path);
    if (!std::filesystem::is_regular_file(fileStatus(path)) || info.isJunction()) return record;
    record.modified = info.lastModified();
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return record;
    record.contents = file.read(MaxRecordBytes + 1);
    if (file.error() != QFile::NoError || record.contents.size() > MaxRecordBytes) return record;
    record.readable = true;

    if (legacy)
    {
        const auto lines = record.contents.split('\n');
        if (info.fileName() == RunLock && lines.size() >= 3)
        {
            record.fields = {{"pid", QJsonValue(lines[0].trimmed().toLongLong())},
                             {"hostname", QString::fromUtf8(lines[2].trimmed())}};
        }
        else if (info.fileName() == UpdateLock && lines.size() == 5 && lines[0].startsWith("TimeTable "))
        {
            record.fields = {{"pid", QJsonValue(lines[2].trimmed().toLongLong())},
                             {"hostname", QString::fromUtf8(lines[1].trimmed())},
                             {"version", QString::fromUtf8(lines[3].trimmed())}};
        }
    }
    else
    {
        record.fields = QJsonDocument::fromJson(record.contents).object();
        const auto &fields = record.fields;
        const QString status = fields.value("status").toString();
        const QString id = fields.value("sessionId").toString();
        const QString mode = fields.value("updateMethod").toString();
        record.started = parseUtc(fields.value("startedAt"));
        record.heartbeat = parseUtc(fields.value("lastHeartbeat"));
        const qint64 pid = fields.value("pid").toInteger();
        const bool valid = fields.value("schemaVersion").toInteger() == 1 &&
            (status == "running" || (status == "updating" && (mode == "direct" || mode == "updater") &&
                Version.match(fields.value("targetVersion").toString()).hasMatch())) &&
            !fields.value("hostname").toString().trimmed().isEmpty() && pid > 0 &&
            pid <= std::numeric_limits<quint32>::max() && Version.match(fields.value("version").toString()).hasMatch() &&
            SessionId.match(id).hasMatch() && info.fileName() == status + '-' + id + ".json" &&
            record.started.isValid() && record.heartbeat.isValid() && record.started <= record.heartbeat &&
            record.heartbeat <= now.addSecs(FutureToleranceSeconds);
        if (valid)
        {
            record.active = record.heartbeat.msecsTo(now) < StaleSeconds * 1000;
            record.recoverable = !record.active && !possiblyLocalProcess(fields);
            return record;
        }
    }

    // 不正な内容はファイルの更新日時も古い場合に限り、確認操作の候補にできる。
    record.recoverable = record.modified.isValid() && record.modified.msecsTo(now) >= StaleSeconds * 1000 &&
        !possiblyLocalProcess(record.fields);
    return record;
}

bool sameRecord(const Record &before, const Record &after)
{
    return before.path == after.path && before.contents == after.contents &&
        before.modified == after.modified && after.recoverable;
}

// Windowsでは削除権限を付けて開き、開いたファイルの内容を照合したまま削除する。
bool removeConfirmed(const Record &record)
{
#ifdef Q_OS_WIN
    const auto path = QDir::toNativeSeparators(record.path);
    const HANDLE file = CreateFileW(reinterpret_cast<LPCWSTR>(path.utf16()), DELETE | GENERIC_READ,
                                    FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    BY_HANDLE_FILE_INFORMATION info{};
    QByteArray contents(MaxRecordBytes + 1, Qt::Uninitialized);
    DWORD read = 0;
    FILE_DISPOSITION_INFO disposition{TRUE};
    constexpr qint64 EpochOffset = 11644473600000;
    const bool removed = GetFileInformationByHandle(file, &info) &&
        !(info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) &&
        qint64((quint64(info.ftLastWriteTime.dwHighDateTime) << 32 | info.ftLastWriteTime.dwLowDateTime) / 10000)
            - EpochOffset == record.modified.toMSecsSinceEpoch() &&
        ReadFile(file, contents.data(), static_cast<DWORD>(contents.size()), &read, nullptr) &&
        QByteArrayView(contents.constData(), read) == QByteArrayView(record.contents) &&
        SetFileInformationByHandle(file, FileDispositionInfo, &disposition, sizeof(disposition));
    CloseHandle(file);
    return removed;
#else
    return QFile::remove(record.path);
#endif
}

Record inaccessible(const QString &path)
{
    Record record;
    record.path = path;
    return record;
}
}

QList<Record> inspect(const QString &root, const QString &ownFile, bool ownInstanceLock)
{
    const auto now = QDateTime::currentDateTimeUtc();
    const QDir directory(root);
    QList<Record> records;
    for (const auto &name : {RunLock, UpdateLock})
    {
        if (ownInstanceLock && name == RunLock) continue;
        const QString path = directory.filePath(name);
        if (fileStatus(path).type() != std::filesystem::file_type::not_found) records.append(readRecord(path, true, now));
    }

    const QString status = directory.filePath(StatusDir);
    const auto type = fileStatus(status);
    if (type.type() == std::filesystem::file_type::not_found) return records;
    if (!std::filesystem::is_directory(type) || QFileInfo(status).isJunction())
    {
        records.append(inaccessible(status));
        return records;
    }

    std::error_code error;
    std::filesystem::directory_iterator entry(nativePath(status), error), end;
    for (; !error && entry != end; entry.increment(error))
    {
        const QString name = QString::fromStdWString(entry->path().filename().wstring());
        const QString path = QDir(status).filePath(name);
        // 一時書き込み名は除外し、同期競合などで名前が変わったJSONは状態不明として扱う。
        if (path != ownFile && name.endsWith(".json", Qt::CaseInsensitive)) records.append(readRecord(path, false, now));
    }
    if (error) records.append(inaccessible(status));
    return records;
}

QString describe(const QList<Record> &records)
{
    QStringList lines;
    const auto now = QDateTime::currentDateTimeUtc();
    for (const Record &record : records)
    {
        const auto value = [&](const char *key) {
            const QString text = record.fields.value(key).toString().simplified().left(100);
            return text.isEmpty() ? QString("取得できません") : text;
        };
        const auto date = [](const QDateTime &time) {
            return time.isValid() ? time.toLocalTime().toString("yyyy/MM/dd HH:mm:ss") : QString("取得できません");
        };
        const QString name = QFileInfo(record.path).fileName();
        const QString state = record.active ? (value("status") == "running" ? "起動中" : "更新中") :
            (name == RunLock ? "起動用ロック" : name == UpdateLock ? "更新用ロック" : "状態不明");
        const QDateTime last = record.heartbeat.isValid() ? record.heartbeat : record.modified;
        const QString age = last.isValid() && last <= now ? QString("%1 分").arg(last.secsTo(now) / 60) : "判定できません";
        lines.append(QString("%1  %2\nPC %3  /  バージョン %4\n開始 %5  /  最終ハートビート %6  /  経過 %7")
                     .arg(state, record.path, value("hostname"), value("version"), date(record.started), date(record.heartbeat), age));
    }
    return lines.join("\n\n");
}

bool clearAfterConfirmation(const QString &root, const QList<Record> &confirmed)
{
    // すべて照合してから削除する。ロックが使用中なら状態ファイルを残す。
    auto pending = confirmed;
    while (!pending.isEmpty())
    {
        const auto current = inspect(root);
        if (current.size() != pending.size()) return false;
        for (const Record &record : pending)
        {
            if (!std::any_of(current.cbegin(), current.cend(), [&](const Record &now) { return sameRecord(record, now); }))
                return false;
        }
        if (!removeConfirmed(pending.takeFirst())) return false;
    }
    return true;
}

Running::Running(const QString &root)
    : root(root), lock(QDir(root).filePath(RunLock))
{
    lock.setStaleLockTime(0);
}

Running::~Running()
{
    finish();
}

bool Running::start(QList<Record> *blockers, QString *error)
{
    *blockers = inspect(root);
    // 既存ロックに tryLock を行うとQtがPID等から回収し得るため、利用者確認なしに進まない。
    if (!blockers->isEmpty()) return false;
    if (!lock.tryLock(0))
    {
        *blockers = inspect(root);
        *error = "起動用ロックを取得できませんでした。";
        return false;
    }
    const QString directory = QDir(root).filePath(StatusDir);
    const QString id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    fields = {{"schemaVersion", 1}, {"status", "running"}, {"hostname", localHost()},
              {"pid", QCoreApplication::applicationPid()}, {"version", QCoreApplication::applicationVersion()},
              {"sessionId", id}, {"startedAt", QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)}};
    if (localHost().isEmpty() || !QDir().mkpath(directory) ||
        !std::filesystem::is_directory(fileStatus(directory)) || QFileInfo(directory).isJunction())
    {
        *error = "PC名を取得できないか、共有起動状態フォルダーを作成できませんでした。";
        return false;
    }
    path = QDir(directory).filePath("running-" + id + ".json");
    if (!heartbeat(error)) return false;
    *blockers = conflicts();
    return blockers->isEmpty();
}

bool Running::heartbeat(QString *error)
{
    const auto type = fileStatus(path);
    const QString directory = QFileInfo(path).absolutePath();
    if (!std::filesystem::is_directory(fileStatus(directory)) || QFileInfo(directory).isJunction() ||
        (type.type() != std::filesystem::file_type::not_found &&
         (lastWritten.isEmpty() || readRecord(path, false, QDateTime::currentDateTimeUtc()).contents != lastWritten)))
    {
        *error = "この起動セッションの状態ファイルを確認できません。";
        return false;
    }
    fields.insert("lastHeartbeat", QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
    const QByteArray bytes = QJsonDocument(fields).toJson(QJsonDocument::Compact);
    if (!DataIntegrity::atomicWrite(path, bytes, error)) return false;
    lastWritten = bytes;
    return true;
}

QList<Record> Running::conflicts() const
{
    return inspect(root, path, true);
}

// Updaterがこの起動セッションへ行った終了要求だけに応答する。
// 後から普通に終了しても、Updaterが確認する前に中止の通知が消えないようにする。
void Running::notifyCloseCancelled() const
{
    const QString ownId = fields.value("sessionId").toString();
    for (const Record &record : conflicts())
    {
        if (!record.active || record.fields.value("status") != "updating" ||
            record.fields.value("updateMethod") != "updater" ||
            record.fields.value("closingSessionId").toString() != ownId ||
            record.fields.value("hostname").toString().compare(localHost(), Qt::CaseInsensitive) != 0)
        {
            continue;
        }
        const QString requestId = record.fields.value("sessionId").toString();
        QFile reply(QFileInfo(record.path).absoluteDir().filePath("cancel-" + requestId + ".ack"));
        if (reply.open(QIODevice::WriteOnly | QIODevice::NewOnly)) reply.close();
    }
}

// 競合は同じファイルにつき一度だけ通知し、書き込み失敗は5秒ごとに再試行する。
void Running::monitor(const std::function<void(const QString &, const QList<Record> &)> &notify)
{
    QObject::connect(&timer, &QTimer::timeout, &timer, [this, notify, failures = 0, warned = QSet<QString>{}]() mutable {
        QString error;
        if (heartbeat(&error))
        {
            failures = 0;
            timer.setInterval(HeartbeatMs);
        }
        else
        {
            timer.setInterval(RetryMs);
            if (++failures == 3) notify(error, {});
        }
        QList<Record> newConflicts;
        for (const Record &record : conflicts())
        {
            if (warned.contains(record.path)) continue;
            warned.insert(record.path);
            newConflicts.append(record);
        }
        if (!newConflicts.isEmpty()) notify({}, newConflicts);
    });
    timer.start(HeartbeatMs);
}

bool Running::finish()
{
    timer.stop();
    timer.disconnect();
    bool ok = true;
    if (!lastWritten.isEmpty() && fileStatus(path).type() != std::filesystem::file_type::not_found)
    {
        const Record record = readRecord(path, false, QDateTime::currentDateTimeUtc());
        ok = !QFileInfo(QFileInfo(path).absolutePath()).isJunction() && record.readable &&
            record.contents == lastWritten && removeConfirmed(record);
    }
    lastWritten.clear();
    lock.unlock();
    return ok;
}
}
