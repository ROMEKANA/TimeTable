#include "localdata.h"
#include "dataIntegrity.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QStandardPaths>

// 実行ファイルを更新しても同じフォルダーなら同じ保存先を使う。
LocalData::LocalData(const QString &installationDirectory, const QString &rootOverride)
{
    const QString root = rootOverride.isEmpty()
        ? QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) : rootOverride;
    if (root.isEmpty() || installationDirectory.isEmpty()) return;

    const QFileInfo installation(installationDirectory);
    QString path = installation.canonicalFilePath();
    if (path.isEmpty()) path = installation.absoluteFilePath();
    path = QDir::cleanPath(QDir::fromNativeSeparators(path));
#ifdef Q_OS_WIN
    path = path.toCaseFolded();
#endif
    const QByteArray id = QCryptographicHash::hash(path.toUtf8(), QCryptographicHash::Sha256).toHex();
    instanceDirectory = QDir(root).filePath("instances/" + QString::fromLatin1(id));
}

QString LocalData::directory() const
{
    return instanceDirectory;
}

QString LocalData::filePath(const QString &name) const
{
    return instanceDirectory.isEmpty() ? QString() : QDir(instanceDirectory).filePath(name);
}

// JSONオブジェクトだけを受け入れ、欠損・形式不正・一時的な読込失敗を見分ける。
LocalData::ReadResult LocalData::readObject(const QString &path, QJsonObject *object)
{
    *object = {};
    if (path.isEmpty()) return ReadResult::Failed;
    const QFileInfo info(path);
    if (!info.exists()) return ReadResult::Missing;
    QFile file(path);
    if (!info.isFile() || !file.open(QIODevice::ReadOnly)) return ReadResult::Failed;
    const QByteArray bytes = file.readAll();
    if (file.error() != QFileDevice::NoError) return ReadResult::Failed;
    const QJsonDocument document = QJsonDocument::fromJson(bytes);
    if (!document.isObject()) return ReadResult::Invalid;
    *object = document.object();
    return ReadResult::Ok;
}

// 共有データ用の世代バックアップや保存先への代替書き込みを使わない。
bool LocalData::writeObject(const QString &name, const QJsonObject &object, QString *error) const
{
    const QString path = filePath(name);
    if (path.isEmpty())
    {
        *error = "端末設定フォルダーの場所を取得できません。";
        return false;
    }
    return DataIntegrity::atomicWrite(path, QJsonDocument(object).toJson(QJsonDocument::Indented), error);
}
