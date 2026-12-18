#include "mainwindow.h"

#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QMessageBox>
#include <QThread>
#include <QUrl>
#include <memory>

#ifdef Q_OS_WIN
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#endif

// ファイルを選択するか、指定されたフォルダーを開く。
void MainWindow::openInFileExplorer(const QString &path, bool selectFile, const QString &failureMessage)
{
#ifdef Q_OS_WIN
    const std::wstring nativePath = QDir::toNativeSeparators(path).toStdWString();
    const auto opened = std::make_shared<bool>(false);
    // 共有フォルダーの名前解決やシェルとの通信を待つ間も画面を操作できるようにする。
    auto *worker = QThread::create([path, nativePath, selectFile, opened]()
    {
        if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE)))
            return;

        if (selectFile)
        {
            // Unicodeの絶対パスをシェル項目に変換して、親フォルダーで選択する。
            PIDLIST_ABSOLUTE item = nullptr;
            if (SUCCEEDED(SHParseDisplayName(nativePath.c_str(), nullptr, &item, 0, nullptr)))
                *opened = SUCCEEDED(SHOpenFolderAndSelectItems(item, 0, nullptr, 0));
            CoTaskMemFree(item);
        }
        else if (QFileInfo(path).isDir())
        {
            SHELLEXECUTEINFOW request{};
            request.cbSize = sizeof(request);
            request.fMask = SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
            request.lpVerb = L"explore";
            request.lpFile = nativePath.c_str();
            request.nShow = SW_SHOWNORMAL;
            *opened = ShellExecuteExW(&request);
        }
        CoUninitialize();
    });
    connect(worker, &QThread::finished, this, [this, opened, failureMessage]()
    {
        if (!*opened) QMessageBox::warning(this, "エクスプローラーを開けません", failureMessage);
    }, Qt::QueuedConnection);
    connect(worker, &QThread::finished, worker, &QObject::deleteLater);
    worker->start();
#else
    const QString folder = selectFile ? QFileInfo(path).absolutePath() : path;
    if (!QDesktopServices::openUrl(QUrl::fromLocalFile(folder)))
        QMessageBox::warning(this, "フォルダーを開けません", failureMessage);
#endif
}
