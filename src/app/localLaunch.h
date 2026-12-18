#ifndef LOCAL_LAUNCH_H
#define LOCAL_LAUNCH_H

#include <QLocalServer>
#include <functional>

// 同じ実行フォルダーへの起動要求を、共有起動管理とは独立して受け渡す。
class LocalLaunch
{
public:
    enum class ForwardResult { NoListener, Accepted, Failed };

    explicit LocalLaunch(const QString &root);
    ForwardResult forward(const QString &filePath, int retryMs = 0) const;
    // 共有起動ロックを取得したプロセスから呼ぶ。受信側が引き受けた要求だけに受理を返す。
    bool listen(const std::function<bool(const QString &)> &enqueue);
    void close();
    QString errorString() const;

private:
    QString name;
    QLocalServer server;
};

#endif
