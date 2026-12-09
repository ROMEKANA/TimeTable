#include "dataIntegrity.h"
#include "sharedSession.h"

#include <QApplication>
#include <QCoreApplication>
#include <QDateTime>
#include <QDesktopServices>
#include <QDialog>
#include <QDir>
#include <QFile>
#include <QSaveFile>
#include <QCryptographicHash>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QMessageBox>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcess>
#include <QProgressBar>
#include <QPushButton>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTimer>
#include <QUrl>
#include <QUuid>
#include <QVersionNumber>
#include <QVBoxLayout>
#include <QVariant>
#include <memory>

#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif

namespace
{
constexpr const char *kCurrentVersion = TIMETABLE_VERSION;
constexpr const char *kLatestReleaseApiUrl =
    "https://api.github.com/repos/ROMEKANA/TimeTable/releases/latest";
constexpr const char *kReleasesPageUrl =
    "https://github.com/ROMEKANA/TimeTable/releases";

// 表示用の文字列は保持し、比較するときだけ各要素を数値として扱う。
QVersionNumber releaseVersion(const QString &text)
{
    const QVersionNumber version = QVersionNumber::fromString(text);
    if (version.segmentCount() != 3 || version.majorVersion() > 65535 ||
        version.minorVersion() > 65535 || version.microVersion() > 65535)
    {
        return {};
    }
    return version.normalized();
}

// ISO形式の公開日時をローカル日時の表示文字列へ変換する
QString releaseDateText(const QString &publishedAt)
{
    const QDateTime dateTime = QDateTime::fromString(publishedAt, Qt::ISODate);

    if (!dateTime.isValid())
    {
        return QString();
    }

    return dateTime.toLocalTime().toString("yyyy/MM/dd HH:mm");
}

class UpdaterDialog : public QDialog
{
public:
    // 更新画面を構築して最新版の確認を開始する
    explicit UpdaterDialog(QWidget *parent = nullptr)
        : QDialog(parent)
    {
        setWindowTitle("TimeTable Updater");
        resize(500, 260);

        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(18, 18, 18, 18);
        layout->setSpacing(12);

        auto *titleLabel = new QLabel("TimeTable 更新確認", this);
        QFont titleFont = titleLabel->font();
        titleFont.setBold(true);
        titleFont.setPointSize(titleFont.pointSize() + 3);
        titleLabel->setFont(titleFont);

        currentVersionLabel = new QLabel(
            QString("現在のバージョン: %1").arg(kCurrentVersion),
            this);
        statusLabel = new QLabel(this);
        statusLabel->setWordWrap(true);
        detailLabel = new QLabel(this);
        detailLabel->setWordWrap(true);
        detailLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
        progressBar = new QProgressBar(this);
        progressBar->setRange(0, 100);
        progressBar->setValue(0);
        progressBar->setVisible(false);

        auto *buttonLayout = new QHBoxLayout();
        checkButton = new QPushButton("再確認", this);
        updateButton = new QPushButton("更新する", this);
        releasePageButton = new QPushButton("リリースページを開く", this);
        auto *closeButton = new QPushButton("閉じる", this);

        updateButton->setEnabled(false);
        releasePageButton->setEnabled(false);

        buttonLayout->addWidget(checkButton);
        buttonLayout->addWidget(updateButton);
        buttonLayout->addWidget(releasePageButton);
        buttonLayout->addStretch();
        buttonLayout->addWidget(closeButton);

        layout->addWidget(titleLabel);
        layout->addWidget(currentVersionLabel);
        layout->addWidget(statusLabel);
        layout->addWidget(detailLabel, 1);
        layout->addWidget(progressBar);
        layout->addLayout(buttonLayout);

        connect(
            checkButton,
            &QPushButton::clicked,
            this,
            [this]()
            {
                checkLatestRelease();
            });
        connect(
            updateButton,
            &QPushButton::clicked,
            this,
            [this]()
            {
                downloadAndInstallLatestRelease();
            });
        connect(
            releasePageButton,
            &QPushButton::clicked,
            this,
            [this]()
            {
                if (validReleaseUrl(latestReleasePageUrl))
                {
                    QDesktopServices::openUrl(latestReleasePageUrl);
                }
            });
        connect(closeButton, &QPushButton::clicked, this, &QDialog::accept);

        QTimer::singleShot(
            0,
            this,
            [this]()
            {
                checkLatestRelease();
            });
    }

private:
    // GitHub Releasesへ最新版を問い合わせる
    void checkLatestRelease()
    {
        checkButton->setEnabled(false);
        updateButton->setEnabled(false);
        releasePageButton->setEnabled(false);
        latestReleasePageUrl = QUrl();
        latestDownloadUrl = QUrl();
        latestAssetName.clear();
        latestTagName.clear();
        progressBar->setVisible(false);
        progressBar->setValue(0);
        statusLabel->setText("GitHub Releases の最新版を確認しています...");
        detailLabel->clear();

        QNetworkRequest request{QUrl(kLatestReleaseApiUrl)};
        request.setHeader(QNetworkRequest::UserAgentHeader, "TimeTableUpdater");
        request.setRawHeader("Accept", "application/vnd.github+json");
        request.setRawHeader("X-GitHub-Api-Version", "2022-11-28");

        QNetworkReply *reply = network.get(request);

        connect(
            reply,
            &QNetworkReply::finished,
            this,
            [this, reply]()
            {
                handleReleaseReply(reply);
                reply->deleteLater();
                checkButton->setEnabled(true);
            });
    }

    // 更新リンクをこのリポジトリのHTTPS URLに限定する。
    bool validReleaseUrl(const QUrl &url) const
    {
        return !url.isEmpty() && url.isValid() && url.scheme() == "https" &&
            url.host() == "github.com" && url.path().startsWith("/ROMEKANA/TimeTable/releases/");
    }

    // 最新リリースの応答を解析して更新可否を表示する
    void handleReleaseReply(QNetworkReply *reply)
    {
        if (reply->error() != QNetworkReply::NoError)
        {
            const int statusCode =
                reply
                    ->attribute(QNetworkRequest::HttpStatusCodeAttribute)
                    .toInt();

            if (statusCode == 404)
            {
                latestReleasePageUrl = QUrl(kReleasesPageUrl);
                releasePageButton->setEnabled(true);
                statusLabel->setText("公開済みリリースがまだ見つかりません。");
                detailLabel->setText(
                    "GitHub Releases に v0.1.0 などのリリースを作成すると、"
                    "ここで最新版を確認できるようになります。");
                return;
            }

            statusLabel->setText("更新確認に失敗しました。");
            detailLabel->setText(reply->errorString());
            return;
        }

        const QJsonDocument document = QJsonDocument::fromJson(reply->readAll());

        if (!document.isObject())
        {
            statusLabel->setText("更新情報を読み取れませんでした。");
            detailLabel->setText("GitHub Releases の応答形式が想定と異なります。");
            return;
        }

        const QJsonObject release = document.object();
        const QString tagName = release.value("tag_name").toString().trimmed();
        const QString releaseName = release.value("name").toString().trimmed();
        const QString htmlUrl = release.value("html_url").toString().trimmed();
        const QString publishedAt = release.value("published_at").toString().trimmed();
        const QJsonArray assets = release.value("assets").toArray();

        latestTagName = tagName;
        static const QRegularExpression releaseTag(
            R"(\Av?((?:0|[1-9][0-9]{0,4})\.(?:0|[1-9][0-9]{0,4})\.(?:[0-9]{1,2}|[1-9][0-9]{2,4}))\z)");
        latestVersionText = releaseTag.match(tagName).captured(1);
        latestReleasePageUrl = QUrl(htmlUrl);
        releasePageButton->setEnabled(validReleaseUrl(latestReleasePageUrl));

        const QVersionNumber currentVersion = releaseVersion(kCurrentVersion);
        const QVersionNumber latestVersion = releaseVersion(latestVersionText);
        const int comparison = QVersionNumber::compare(latestVersion, currentVersion);

        // 配布名にもタグと同じバージョン表記が使われる。
        const QString expectedAssetName = QString("TimeTable-v%1-win64.zip").arg(latestVersionText);
        QJsonObject selectedAsset;
        for (const QJsonValue &assetValue : assets)
        {
            const QJsonObject asset = assetValue.toObject();
            if (asset.value("name").toString() == expectedAssetName &&
                validReleaseUrl(QUrl(asset.value("browser_download_url").toString())))
            {
                selectedAsset = asset;
                break;
            }
        }

        if (!selectedAsset.isEmpty())
        {
            latestAssetName = QFileInfo(selectedAsset.value("name").toString().trimmed()).fileName();
            latestAssetSize = selectedAsset.value("size").toInteger();
            latestAssetDigest = selectedAsset.value("digest").toString();
            latestDownloadUrl =
                QUrl(selectedAsset.value("browser_download_url").toString().trimmed());
        }

        if (latestVersionText.isEmpty() || latestVersion.isNull())
        {
            statusLabel->setText("最新リリースのバージョンを判定できませんでした。");
        }
        else if (comparison > 0)
        {
            statusLabel->setText(
                QString("新しいバージョンがあります: %1 -> %2")
                    .arg(kCurrentVersion, tagName));
            updateButton->setEnabled(validReleaseUrl(latestDownloadUrl));
        }
        else if (comparison < 0)
        {
            statusLabel->setText(QString("現在のバージョンは公開版より新しいです: %1").arg(kCurrentVersion));
        }
        else
        {
            statusLabel->setText(
                QString("最新版です: %1").arg(kCurrentVersion));
        }

        QString assetText = "配布ファイル: なし";

        if (!selectedAsset.isEmpty())
        {
            if (!latestAssetName.isEmpty())
            {
                assetText = QString("配布ファイル: %1").arg(latestAssetName);
            }

            if (validReleaseUrl(latestDownloadUrl))
            {
                assetText += QString("\nダウンロードURL: %1").arg(latestDownloadUrl.toString());
            }
        }

        detailLabel->setText(
            QString("リリース: %1\nタグ: %2\n公開日時: %3\n%4")
                .arg(
                    releaseName.isEmpty() ? tagName : releaseName,
                    tagName,
                    releaseDateText(publishedAt),
                    assetText));
    }

    // 最新版の配布ZIPをダウンロードする
    void downloadAndInstallLatestRelease()
    {
        if (!validReleaseUrl(latestDownloadUrl))
        {
            QMessageBox::warning(
                this,
                "更新できません",
                "ダウンロードできる配布zipが見つかりません。");
            return;
        }

        const QMessageBox::StandardButton answer = QMessageBox::question(
            this,
            "更新の確認",
            QString("TimeTable を %1 に更新します。\n"
                    "更新中は TimeTable を自動で閉じ、ファイルを置き換えます。")
                .arg(latestTagName.isEmpty() ? "最新版" : latestTagName),
            QMessageBox::Yes | QMessageBox::No,
            QMessageBox::Yes);

        if (answer != QMessageBox::Yes)
        {
            return;
        }

        checkButton->setEnabled(false);
        updateButton->setEnabled(false);
        releasePageButton->setEnabled(false);
        progressBar->setVisible(true);
        progressBar->setValue(0);
        statusLabel->setText("更新ファイルをダウンロードしています...");

        QNetworkRequest request{latestDownloadUrl};
        request.setHeader(QNetworkRequest::UserAgentHeader, "TimeTableUpdater");
        QNetworkReply *reply = network.get(request);

        connect(
            reply,
            &QNetworkReply::downloadProgress,
            this,
            [this](qint64 bytesReceived, qint64 bytesTotal)
            {
                if (bytesTotal <= 0)
                {
                    progressBar->setRange(0, 0);
                    return;
                }

                progressBar->setRange(0, 100);
                progressBar->setValue(static_cast<int>(bytesReceived * 100 / bytesTotal));
            });
        connect(
            reply,
            &QNetworkReply::finished,
            this,
            [this, reply]()
            {
                handleDownloadReply(reply);
                reply->deleteLater();
            });
    }

    // ダウンロードしたZIPを保存して更新処理を開始する
    void handleDownloadReply(QNetworkReply *reply)
    {
        if (reply->error() != QNetworkReply::NoError)
        {
            statusLabel->setText("更新ファイルのダウンロードに失敗しました。");
            detailLabel->setText(reply->errorString());
            checkButton->setEnabled(true);
            updateButton->setEnabled(validReleaseUrl(latestDownloadUrl));
            releasePageButton->setEnabled(validReleaseUrl(latestReleasePageUrl));
            progressBar->setVisible(false);
            return;
        }

        const QString tempRoot =
            QStandardPaths::writableLocation(QStandardPaths::TempLocation);
        const QString updateDir =
            QDir(tempRoot).filePath("TimeTableUpdate-" + QUuid::createUuid().toString(QUuid::Id128));

        if (!QDir().mkpath(updateDir))
        {
            checkButton->setEnabled(true);
            updateButton->setEnabled(validReleaseUrl(latestDownloadUrl));
            releasePageButton->setEnabled(validReleaseUrl(latestReleasePageUrl));
            progressBar->setVisible(false);
            statusLabel->setText("更新用の一時フォルダを作成できませんでした。");
            return;
        }

        const QString zipPath = QDir(updateDir).filePath("TimeTable-update.zip");
        QSaveFile zipFile(zipPath);
        zipFile.setDirectWriteFallback(false);

        if (!zipFile.open(QIODevice::WriteOnly))
        {
            statusLabel->setText("更新ファイルを保存できませんでした。");
            detailLabel->setText(zipFile.errorString());
            checkButton->setEnabled(true);
            updateButton->setEnabled(validReleaseUrl(latestDownloadUrl));
            releasePageButton->setEnabled(validReleaseUrl(latestReleasePageUrl));
            progressBar->setVisible(false);
            return;
        }

        const QByteArray archive = reply->readAll();
        const QString hash = QString::fromLatin1(QCryptographicHash::hash(archive, QCryptographicHash::Sha256).toHex());
        if (archive.size() != latestAssetSize || !archive.startsWith("PK") ||
            (!latestAssetDigest.isEmpty() && latestAssetDigest != "sha256:" + hash) ||
            zipFile.write(archive) != archive.size() || !zipFile.commit())
        {
            statusLabel->setText("更新ファイルの検証または保存に失敗しました。インストール先は変更していません。");
            checkButton->setEnabled(true);
            updateButton->setEnabled(validReleaseUrl(latestDownloadUrl));
            releasePageButton->setEnabled(validReleaseUrl(latestReleasePageUrl));
            progressBar->setVisible(false);
            return;
        }

        if (!startInstallHelper(zipPath, hash))
        {
            checkButton->setEnabled(true);
            updateButton->setEnabled(validReleaseUrl(latestDownloadUrl));
            releasePageButton->setEnabled(validReleaseUrl(latestReleasePageUrl));
            progressBar->setVisible(false);
            return;
        }

        statusLabel->setText("配布ZIPと起動・更新状態を確認しています...");
        detailLabel->setText("更新できる場合は、置き換え完了後にTimeTableを自動で起動します。");
    }

    // 同じ配布処理を埋め込みリソースから一時フォルダーに書き出す。
    bool startInstallHelper(const QString &zipPath, const QString &hash)
    {
        const QDir work = QFileInfo(zipPath).absoluteDir();
        for (const QString &name : {"install-update.ps1", "production-files.ps1", "shared-status.ps1", "release-package.ps1"})
        {
            QFile resource(":/update/" + name);
            QString error;
            QByteArray bytes;
            if (resource.open(QIODevice::ReadOnly)) bytes = resource.readAll();
            // Windows PowerShell 5.1でも日本語を読めるようBOMを付ける。
            const QByteArray bom = QByteArray::fromHex("efbbbf");
            if (bytes.isEmpty() ||
                !DataIntegrity::atomicWrite(work.filePath(name), bytes.startsWith(bom) ? bytes : bom + bytes, &error))
            {
                statusLabel->setText("更新用スクリプトを保存できませんでした。");
                detailLabel->setText(error);
                return false;
            }
        }

        QProcess helper;
        helper.setProgram(QDir(qEnvironmentVariable("SystemRoot")).filePath("System32/WindowsPowerShell/v1.0/powershell.exe"));
        helper.setArguments({"-NoProfile", "-ExecutionPolicy", "Bypass", "-File", work.filePath("install-update.ps1"),
                             "-Install", QCoreApplication::applicationDirPath(), "-Zip", zipPath,
                             "-UpdaterPid", QString::number(QCoreApplication::applicationPid()),
                             "-UpdaterVersion", kCurrentVersion, "-TargetVersion", latestVersionText, "-ArchiveHash", hash});
        helper.setWorkingDirectory(work.absolutePath());
#ifdef Q_OS_WIN
        helper.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments *arguments) {
            arguments->flags = (arguments->flags & ~CREATE_NEW_CONSOLE) | CREATE_NO_WINDOW;
        });
#endif
        qint64 helperPid = 0;
        if (!helper.startDetached(&helperPid))
        {
            statusLabel->setText("更新用スクリプトを起動できませんでした。");
            detailLabel->setText(work.absolutePath());
            return false;
        }

        // 更新ロックと状態ができた通知を待つ。親の終了まで補助プロセスは置き換えを開始しない。
        std::shared_ptr<void> helperProcess;
        bool exitedBeforeCheck = false;
#ifdef Q_OS_WIN
        const HANDLE handle = OpenProcess(SYNCHRONIZE, FALSE, static_cast<DWORD>(helperPid));
        exitedBeforeCheck = !handle && GetLastError() == ERROR_INVALID_PARAMETER;
        if (handle) helperProcess = std::shared_ptr<void>(handle, [](void *value) { CloseHandle(value); });
#endif
        auto *wait = new QTimer(this);
        connect(wait, &QTimer::timeout, this, [this, wait, work, helperProcess, exitedBeforeCheck] {
            if (QFileInfo::exists(work.filePath("updater-ready")))
            {
                wait->stop();
                QCoreApplication::quit();
                return;
            }
            QFile log(work.filePath("update-error.log"));
            bool exited = exitedBeforeCheck;
#ifdef Q_OS_WIN
            if (helperProcess) exited = WaitForSingleObject(helperProcess.get(), 0) == WAIT_OBJECT_0;
#endif
            const bool hasLog = log.open(QIODevice::ReadOnly);
            if (hasLog || exited)
            {
                wait->stop();
                wait->deleteLater();
                statusLabel->setText("更新前の確認で停止しました。");
                const QString message = hasLog ? QString::fromUtf8(log.readAll()) : "更新用スクリプトが準備完了前に終了しました。";
                QMessageBox box(QMessageBox::Warning, "更新できません", message, QMessageBox::Ok, this);
                box.setTextFormat(Qt::PlainText);
                box.exec();
                checkButton->setEnabled(true);
                updateButton->setEnabled(true);
                releasePageButton->setEnabled(validReleaseUrl(latestReleasePageUrl));
                progressBar->hide();
            }
        });
        wait->start(250);
        return true;
    }

    QLabel *currentVersionLabel = nullptr;
    QLabel *statusLabel = nullptr;
    QLabel *detailLabel = nullptr;
    QProgressBar *progressBar = nullptr;
    QPushButton *checkButton = nullptr;
    QPushButton *updateButton = nullptr;
    QPushButton *releasePageButton = nullptr;
    QNetworkAccessManager network;
    QUrl latestReleasePageUrl;
    QUrl latestDownloadUrl;
    QString latestAssetName;
    qint64 latestAssetSize = 0;
    QString latestAssetDigest;
    QString latestTagName;
    QString latestVersionText;
};
}

// 更新アプリを初期化して更新画面を表示する
int main(int argc, char *argv[])
{
    QApplication app(argc, argv);
    QApplication::setApplicationName("TimeTableUpdater");
    QApplication::setApplicationVersion(kCurrentVersion);

    // ローカルの起動記録は補助処理がプロセスを照合し、正常終了を待つ。
    QList<SharedSession::Record> blockers;
    for (const auto &record : SharedSession::inspect(QCoreApplication::applicationDirPath()))
    {
        const auto name = QFileInfo(record.path).fileName();
        if (name == ".timetable.lock" || (record.active && record.fields.value("status") == "running" &&
            record.fields.value("hostname").toString().compare(qEnvironmentVariable("COMPUTERNAME"), Qt::CaseInsensitive) == 0))
            continue;
        blockers.append(record);
    }
    if (!blockers.isEmpty())
    {
        QMessageBox dialog(QMessageBox::Warning, "更新できません", "起動・更新の記録を確認してください。", QMessageBox::Close);
        dialog.setTextFormat(Qt::PlainText);
        dialog.setInformativeText(SharedSession::describe(blockers.mid(0, 2)));
        dialog.setDetailedText(SharedSession::describe(blockers));
        dialog.exec();
        return 1;
    }

    UpdaterDialog dialog;
    dialog.show();

    return QApplication::exec();
}
