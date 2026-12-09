#ifndef SHAREDSESSION_H
#define SHAREDSESSION_H

#include <QByteArray>
#include <QDateTime>
#include <QJsonObject>
#include <QLockFile>
#include <QString>
#include <QList>
#include <QTimer>
#include <functional>

namespace SharedSession
{
inline constexpr int HeartbeatMs = 30000;
inline constexpr int RetryMs = 5000;
inline constexpr int StaleSeconds = 300;

struct Record
{
    QString path;
    QJsonObject fields;
    QByteArray contents;
    QDateTime modified;
    QDateTime started;
    QDateTime heartbeat;
    bool readable = false;
    bool active = false;
    bool recoverable = false;
};

// 見えているロックと状態を取得する。読めない状態も起動を妨げる記録として返す。
QList<Record> inspect(const QString &root, const QString &ownFile = {}, bool ownInstanceLock = false);
QString describe(const QList<Record> &records);
// 確認時点の全記録が変わっていない場合だけ、利用者が確認した古い記録を解除する。
bool clearAfterConfirmation(const QString &root, const QList<Record> &confirmed);

class Running
{
public:
    explicit Running(const QString &root);
    ~Running();

    bool start(QList<Record> *blockers, QString *error);
    bool heartbeat(QString *error);
    QList<Record> conflicts() const;
    void monitor(const std::function<void(const QString &, const QList<Record> &)> &notify);
    void notifyCloseCancelled() const;
    bool finish();

private:
    QString root;
    QLockFile lock;
    QString path;
    QJsonObject fields;
    QByteArray lastWritten;
    QTimer timer;
};
}

#endif
