#include "mainwindow.h"
#include "sharedSession.h"

#include <QApplication>
#include <QByteArray>
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QLocale>
#include <QMessageBox>
#include <QPushButton>
#include <QTranslator>
#include <algorithm>

#ifdef Q_OS_WIN
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#endif

namespace
{
#ifdef Q_OS_WIN
    // 指定したレジストリキーへ文字列値を書き込む
    void setRegistryString(
        HKEY root,
        const QString &subKey,
        const QString &valueName,
        const QString &value)
    {
        HKEY key = nullptr;

        if (RegCreateKeyExW(
                root,
                reinterpret_cast<LPCWSTR>(subKey.utf16()),
                0,
                nullptr,
                0,
                KEY_SET_VALUE,
                nullptr,
                &key,
                nullptr) != ERROR_SUCCESS)
        {
            return;
        }

        const LPCWSTR name =
            valueName.isEmpty()
                ? nullptr
                : reinterpret_cast<LPCWSTR>(valueName.utf16());
        const QByteArray data(
            reinterpret_cast<const char *>(value.utf16()),
            (value.size() + 1) * static_cast<int>(sizeof(wchar_t)));

        RegSetValueExW(
            key,
            name,
            0,
            REG_SZ,
            reinterpret_cast<const BYTE *>(data.constData()),
            static_cast<DWORD>(data.size()));
        RegCloseKey(key);
    }

    // .scheduleファイルを本アプリに関連付ける
    void registerScheduleFileAssociation()
    {
        const QString appPath =
            QDir::toNativeSeparators(QCoreApplication::applicationFilePath());
        const QString command =
            QString("\"%1\" \"%2\"").arg(appPath, "%1");

        setRegistryString(
            HKEY_CURRENT_USER,
            "Software\\Classes\\.schedule",
            QString(),
            "TimeTable.schedule");
        setRegistryString(
            HKEY_CURRENT_USER,
            "Software\\Classes\\TimeTable.schedule",
            QString(),
            "TimeTable Schedule");
        setRegistryString(
            HKEY_CURRENT_USER,
            "Software\\Classes\\TimeTable.schedule\\DefaultIcon",
            QString(),
            QString("\"%1\",0").arg(appPath));
        setRegistryString(
            HKEY_CURRENT_USER,
            "Software\\Classes\\TimeTable.schedule\\shell\\open\\command",
            QString(),
            command);

        SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    }
#else
    // Windows以外ではファイル関連付けを行わない
    void registerScheduleFileAssociation()
    {
    }
#endif

    // 起動引数から最初の.scheduleファイルのパスを取得する
    QString startupScheduleFilePath()
    {
        const QStringList arguments = QCoreApplication::arguments();

        for (int i = 1; i < arguments.size(); ++i)
        {
            const QFileInfo fileInfo(arguments[i]);

            if (fileInfo.suffix().compare("schedule", Qt::CaseInsensitive) == 0)
            {
                return fileInfo.absoluteFilePath();
            }
        }

        return QString();
    }

    // 起動を拒否した画面から、古い記録だけを明示的に解除できる。
    bool confirmSessionRecovery(const QString &root, const QList<SharedSession::Record> &records, const QString &error)
    {
        QMessageBox dialog(QMessageBox::Warning, "起動できません",
                           error.isEmpty() ? "同じ実行フォルダーに起動・更新の記録があります。" : error,
                           QMessageBox::Close);
        dialog.setTextFormat(Qt::PlainText);
        dialog.setDetailedText(SharedSession::describe(records));
        if (!records.isEmpty()) dialog.setInformativeText(SharedSession::describe(records.mid(0, 2)));
        QPushButton *recover = nullptr;
        if (!records.isEmpty() && std::all_of(records.cbegin(), records.cend(), [](const auto &record) { return record.recoverable; }))
            recover = dialog.addButton("古いロックの解除を確認…", QMessageBox::ActionRole);
        dialog.exec();
        if (!recover || dialog.clickedButton() != recover) return false;

        QMessageBox confirmation(QMessageBox::Warning, "古いロックを解除",
            "表示されたPCでTimeTableと更新処理が終了し、更新に失敗した場合は配布ファイルを復旧済みであることを確認してください。\n"
            "Google Driveの同期には遅れがあり、表示だけでは別PCでの終了を確認できません。\n\n"
            "以下の記録を解除しますか？", QMessageBox::Yes | QMessageBox::No);
        confirmation.setTextFormat(Qt::PlainText);
        confirmation.setInformativeText(SharedSession::describe(records.mid(0, 2)));
        confirmation.setDetailedText(SharedSession::describe(records));
        confirmation.setDefaultButton(QMessageBox::No);
        if (confirmation.exec() != QMessageBox::Yes) return false;
        if (SharedSession::clearAfterConfirmation(root, records)) return true;
        QMessageBox::warning(nullptr, "解除できません", "状態が変更されたか、使用中のファイルがあります。最新の状態を確認してください。");
        return false;
    }

    void showSessionWarning(QWidget *parent, const QString &message, const QString &details = {})
    {
        auto *dialog = new QMessageBox(QMessageBox::Warning, "共有起動状態", message, QMessageBox::Ok, parent);
        dialog->setTextFormat(Qt::PlainText);
        dialog->setDetailedText(details);
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        dialog->setModal(false);
        dialog->show();
    }
}

// アプリを初期化してメインウィンドウを表示する
int main(int argc, char *argv[])
{
    QApplication a(argc, argv);
    QCoreApplication::setApplicationName("TimeTable");
    QCoreApplication::setApplicationVersion(TIMETABLE_VERSION);
    const QString root = QCoreApplication::applicationDirPath();
    SharedSession::Running session(root);
    QList<SharedSession::Record> blockers;
    QString error;
    while (!session.start(&blockers, &error))
    {
        session.finish();
        if (!confirmSessionRecovery(root, blockers, error)) return 1;
        // 解除できても、利用者データを読む前に通常の取得手順をやり直す。
        error.clear();
    }
    registerScheduleFileAssociation();

    QTranslator translator;
    const QStringList uiLanguages = QLocale::system().uiLanguages();
    for (const QString &locale : uiLanguages) {
        const QString baseName = "TimeTable_" + QLocale(locale).name();
        if (translator.load(":/i18n/" + baseName)) {
            a.installTranslator(&translator);
            break;
        }
    }
    int result = 0;
    {
        MainWindow w(startupScheduleFilePath());
        QObject::connect(&w, &MainWindow::closeCancelled, &w, [&session] { session.notifyCloseCancelled(); });
        session.monitor([&w](const QString &heartbeatError, const QList<SharedSession::Record> &newConflicts) {
            if (!heartbeatError.isEmpty())
                showSessionWarning(&w, "共有起動状態を更新できません。同期先への接続と書き込み権限を確認してください。再試行を続けます。", heartbeatError);
            if (!newConflicts.isEmpty())
                showSessionWarning(&w, "同じ実行フォルダーで別の起動・更新の記録を検出しました。同時編集や更新でデータが競合する可能性があります。他のPCの利用状況を確認してください。",
                                   SharedSession::describe(newConflicts));
        });
        w.show();
        result = QCoreApplication::exec();
        // 保存確認で閉じる操作がキャンセルされた場合は、ここには到達しない。
    }
    if (!session.finish())
        QMessageBox::warning(nullptr, "起動状態を解除できません", "起動状態ファイルを削除できませんでした。同期先とREADMEの解除手順を確認してください。");
    return result;
}
