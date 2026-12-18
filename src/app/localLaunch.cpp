#include "localLaunch.h"

#include <QCryptographicHash>
#include <QDeadlineTimer>
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocalSocket>
#include <QThread>
#include <QTimer>

#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace
{
constexpr int MaxRequestBytes = 256 * 1024;
constexpr int TransferTimeoutMs = 3000;
constexpr char Accepted = '+';
constexpr char Rejected = '-';

// 大文字・小文字やフォルダーへのリンクの違いを吸収する。
QString serverName(const QString &root)
{
    QDir directory(root);
    QString path = directory.canonicalPath();
    if (path.isEmpty()) path = directory.absolutePath();
#ifdef Q_OS_WIN
    path = path.toCaseFolded();
#endif
    const auto hash = QCryptographicHash::hash(path.toUtf8(), QCryptographicHash::Sha256).toHex();
    return "TimeTable-launch-v1-" + QString::fromLatin1(hash.left(40));
}

bool noListener(QLocalSocket::LocalSocketError error)
{
    return error == QLocalSocket::ServerNotFoundError || error == QLocalSocket::ConnectionRefusedError;
}

// Windowsでは、起動元が持つ前面表示の権限を、接続したパイプの相手へ渡す。
void allowForeground(QLocalSocket &socket)
{
#ifdef Q_OS_WIN
    ULONG pid = 0;
    if (GetNamedPipeServerProcessId(reinterpret_cast<HANDLE>(socket.socketDescriptor()), &pid) && pid)
        AllowSetForegroundWindow(pid);
#else
    Q_UNUSED(socket);
#endif
}
}

LocalLaunch::LocalLaunch(const QString &root)
    : name(serverName(root))
{
    server.setSocketOptions(QLocalServer::UserAccessOption);
}

LocalLaunch::ForwardResult LocalLaunch::forward(const QString &filePath, int retryMs) const
{
    QLocalSocket socket;
    QDeadlineTimer retry(retryMs);

    // 共有ロックの取得に先を越された場合は、相手が待ち受けを始めるまで短時間待つ。
    for (;;)
    {
        socket.connectToServer(name);
        if (socket.state() == QLocalSocket::ConnectedState || socket.waitForConnected(100)) break;
        if (!noListener(socket.error())) return ForwardResult::Failed;
        if (retry.hasExpired()) return ForwardResult::NoListener;
        socket.abort();
        QThread::msleep(25);
    }

    allowForeground(socket);
    const QByteArray request = QJsonDocument(QJsonArray{filePath}).toJson(QJsonDocument::Compact) + '\n';
    if (request.size() > MaxRequestBytes || socket.write(request) != request.size())
        return ForwardResult::Failed;

    QDeadlineTimer transfer(TransferTimeoutMs);
    while (socket.bytesToWrite() > 0)
    {
        if (transfer.hasExpired() || !socket.waitForBytesWritten(transfer.remainingTime()))
            return ForwardResult::Failed;
    }
    // 送信できたことと、相手が処理を引き受けたことを区別する。
    while (!socket.bytesAvailable() && !transfer.hasExpired())
    {
        if (!socket.waitForReadyRead(transfer.remainingTime())) break;
    }
    return socket.read(1) == QByteArray(1, Accepted) ? ForwardResult::Accepted : ForwardResult::Failed;
}

bool LocalLaunch::listen(const std::function<bool(const QString &)> &enqueue)
{
    if (!server.listen(name))
    {
#ifndef Q_OS_WIN
        // 共有ロックを取得した呼び出し元だけが、異常終了で残ったソケットを回収する。
        QLocalSocket probe;
        probe.connectToServer(name);
        if (server.serverError() != QAbstractSocket::AddressInUseError ||
            probe.state() == QLocalSocket::ConnectedState || probe.waitForConnected(100) ||
            !noListener(probe.error()) ||
            !QLocalServer::removeServer(name) || !server.listen(name))
            return false;
#else
        return false;
#endif
    }

    QObject::connect(&server, &QLocalServer::newConnection, &server, [this, enqueue] {
        while (auto *socket = server.nextPendingConnection())
        {
            socket->setReadBufferSize(MaxRequestBytes);
            QObject::connect(socket, &QLocalSocket::disconnected, socket, &QObject::deleteLater);
            QTimer::singleShot(TransferTimeoutMs, socket, [socket] {
                socket->abort();
                socket->deleteLater();
            });

            // JSONの文字列で空白・日本語・改行を含むパスを運び、接続ごとに1件だけ受け付ける。
            auto receive = [socket, enqueue] {
                if (socket->state() != QLocalSocket::ConnectedState) return;
                if (!socket->canReadLine() && socket->bytesAvailable() < MaxRequestBytes) return;

                const QByteArray request = socket->readLine(MaxRequestBytes + 1);
                const auto document = request.endsWith('\n') ? QJsonDocument::fromJson(request) : QJsonDocument();
                const auto fields = document.array();
                const bool accepted = fields.size() == 1 && fields[0].isString() &&
                    enqueue(fields[0].toString());
                socket->write(QByteArray(1, accepted ? Accepted : Rejected));
                socket->disconnectFromServer();
            };
            QObject::connect(socket, &QLocalSocket::readyRead, socket, receive);
            receive();
        }
    });
    return true;
}

void LocalLaunch::close()
{
    server.close();
    // 終了後の警告ダイアログでイベントが処理されても、破棄済みの画面へ要求を渡さない。
    for (auto *socket : server.findChildren<QLocalSocket *>()) socket->abort();
}

QString LocalLaunch::errorString() const
{
    return server.errorString();
}
