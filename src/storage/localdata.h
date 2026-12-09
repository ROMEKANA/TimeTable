#ifndef LOCALDATA_H
#define LOCALDATA_H

#include <QJsonObject>
#include <QString>

// 実行フォルダーごとの端末設定を、共有バックアップから切り離して扱う。
class LocalData
{
public:
    enum class ReadResult { Missing, Invalid, Failed, Ok };

    explicit LocalData(const QString &installationDirectory, const QString &rootOverride = {});
    QString directory() const;
    QString filePath(const QString &name) const;
    static ReadResult readObject(const QString &path, QJsonObject *object);
    bool writeObject(const QString &name, const QJsonObject &object, QString *error) const;

private:
    QString instanceDirectory;
};

#endif
