#include "mainwindow.h"
#include "editpassword.h"
#include "settingsdialog.h"
#include "ui_mainwindow.h"

#include <QAction>
#include <QByteArray>
#include <QCheckBox>
#include <QCloseEvent>
#include <QColor>
#include <QColorDialog>
#include <QCoreApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QDesktopServices>
#include <QUrl>
#include <QFile>
#include <QFormLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProcess>
#include <QPushButton>
#include <QScrollArea>
#include <QStatusBar>
#include <QVBoxLayout>

namespace
{
    enum class MasterFieldType
    {
        Int,
        Double,
        Color,
        Text,
        Bool
    };

    struct MasterField
    {
        QString key;
        QString label;
        MasterFieldType type;
        int defaultInt = 0;
        int minInt = 0;
        int maxInt = 999999;
        double defaultDouble = 0.0;
        double minDouble = 0.0;
        double maxDouble = 999999.0;
        QString defaultText;
    };

    // 文字列リストから空要素を除いてJSON配列に変換する
    QJsonArray stringListToJsonArray(const QStringList &values)
    {
        QJsonArray array;

        for (const QString &value : values)
        {
            const QString text = value.trimmed();

            if (!text.isEmpty())
            {
                array.append(text);
            }
        }

        return array;
    }

    // 複数行の入力を重複のない文字列リストに変換する
    QStringList stringListFromText(const QString &text)
    {
        QStringList result;

        for (const QString &line : text.split('\n'))
        {
            const QString value = line.trimmed();

            if (!value.isEmpty() && !result.contains(value))
            {
                result.append(value);
            }
        }

        return result;
    }

    // JSON配列から空要素と重複を除いた文字列リストを取得する
    QStringList stringListFromJsonArray(
        const QJsonObject &root,
        const QString &key)
    {
        QStringList result;

        for (const QJsonValue &value : root.value(key).toArray())
        {
            const QString text = value.toString().trimmed();

            if (!text.isEmpty() && !result.contains(text))
            {
                result.append(text);
            }
        }

        return result;
    }

    // JSONオブジェクトから色を取得し、無効なら既定値を返す
    QString colorText(
        const QJsonObject &root,
        const QString &key,
        const QString &defaultValue)
    {
        const QString text = root.value(key).toString(defaultValue).trimmed();
        return QColor(text).isValid() ? text : defaultValue;
    }
}

// 起動ファイルの指定なしでメインウィンドウを構築する
MainWindow::MainWindow(QWidget *parent)
    : MainWindow(QString(), parent)
{
}

// 起動時に開く時間割ファイルを受け取って画面全体を初期化する
MainWindow::MainWindow(const QString &startupScheduleFilePath, QWidget *parent)
    : QMainWindow(parent),
      ui(new Ui::MainWindow),
      startupScheduleFilePath(startupScheduleFilePath)
{
    ui->setupUi(this);

    setWindowTitle("塾時間割表");
    // resize(1500, 760);

    loadMasterData();
    loadApplicationState();

    setupActions();

    setupScheduleTab();
    setupStudentTab();
    setupStudentScheduleTab();
    setupTeacherTab();
    renderEntry();
    updateEditModeUi();
    setupExportTab();
    setupGuidanceReportPdfTab();
    setupManualTab();

    ui->scheduleTable->setCurrentCell(0, 0);
}

// メインウィンドウのUIを破棄する
MainWindow::~MainWindow()
{
    delete ui;
}

// 未反映・未保存の内容を確認して終了可否を決める
void MainWindow::closeEvent(QCloseEvent *event)
{
    if (!guidanceReportPdfSourcePath.isEmpty() && !confirmDiscardGuidanceReportInput())
    {
        event->ignore();
        return;
    }
    if (!confirmStudentEditorChanges())
    {
        event->ignore();
        return;
    }

    if (!confirmTeacherEditorChanges())
    {
        event->ignore();
        return;
    }

    if (!confirmSaveScheduleChanges("時間割の保存"))
    {
        event->ignore();
        return;
    }

    saveApplicationState();
    event->accept();
}

// 前回終了時の週・タブ・ウィンドウ状態を読み込む
void MainWindow::loadApplicationState()
{
    scheduleEditLocked = true;

    QByteArray bytes;
    if (!readDataFile(dataFilePath("appState"), &bytes)) return;
    const QJsonDocument document = QJsonDocument::fromJson(bytes);

    const QJsonObject root = document.object();

    if (scheduleEditLockedOnStartup == 0)
    {
        scheduleEditLocked = root.value("scheduleEditLocked").toBool(true);
    }

    const QDate savedMonday =
        QDate::fromString(root.value("scheduleMonday").toString(), "yyyy-MM-dd");

    if (savedMonday.isValid())
    {
        startupScheduleMonday = mondayOf(savedMonday);
    }

    const QByteArray geometry =
        QByteArray::fromBase64(root.value("windowGeometry").toString().toLatin1());

    if (!geometry.isEmpty())
    {
        restoreGeometry(geometry);
    }

    const QString tabName = root.value("mainTabName").toString();
    for (int index = 0; index < ui->mainTabWidget->count(); ++index)
    {
        if (ui->mainTabWidget->widget(index)->objectName() == tabName)
        {
            ui->mainTabWidget->setCurrentIndex(index);
            return;
        }
    }
    if (QWidget *tab = legacyMainTab(root.value("mainTabIndex").toInt(-1)))
        ui->mainTabWidget->setCurrentWidget(tab);
}

// 現在の週・タブ・ウィンドウ状態を保存する
bool MainWindow::saveApplicationState()
{
    QJsonObject root;
    root["scheduleMonday"] = scheduleMonday.toString("yyyy-MM-dd");
    QWidget *tab = ui->mainTabWidget->currentWidget();
    root["mainTabName"] = tab->objectName();
    const int newTabIndex = ui->mainTabWidget->indexOf(ui->studentScheduleTab);
    const int index = ui->mainTabWidget->currentIndex();
    root["mainTabIndex"] = index == newTabIndex ? 0 : index - (index > newTabIndex ? 1 : 0);
    root["scheduleEditLocked"] = scheduleEditLocked;
    root["windowGeometry"] =
        QString::fromLatin1(saveGeometry().toBase64());

    return writeDataFile(dataFilePath("appState"), QJsonDocument(root).toJson(QJsonDocument::Indented));
}

// 保存済みの画面状態と手編集したマニュアルの番号は従来の対応を保つ。
QWidget *MainWindow::legacyMainTab(int index) const
{
    if (index < 0 || index >= ui->mainTabWidget->count() - 1) return nullptr;
    const int newTabIndex = ui->mainTabWidget->indexOf(ui->studentScheduleTab);
    return ui->mainTabWidget->widget(index + (index >= newTabIndex ? 1 : 0));
}

// 指定したデータ名のJSONファイルパスを返す
QString MainWindow::dataFilePath(QString data)
{
    QDir dir(QCoreApplication::applicationDirPath() + "/data");

    if (!dir.exists())
    {
        dir.mkpath(".");
    }

    return dir.filePath(data + ".json");
}

// 生徒データファイルの場所をエクスプローラーで開く
void MainWindow::openStudentDataFileLocation()
{
    const bool started = QProcess::startDetached(
        "explorer.exe",
        {"/select,", QDir::toNativeSeparators(dataFilePath("students"))});

    if (!started)
    {
        QMessageBox::warning(
            this,
            "フォルダを開けません",
            "students.json の場所を開けませんでした。");
    }
}

// 講師データファイルの場所をエクスプローラーで開く
void MainWindow::openTeacherDataFileLocation()
{
    const bool started = QProcess::startDetached(
        "explorer.exe",
        {"/select,", QDir::toNativeSeparators(dataFilePath("teachers"))});

    if (!started)
    {
        QMessageBox::warning(
            this,
            "フォルダを開けません",
            "teachers.json の場所を開けませんでした。");
    }
}

// マスターJSONを正規化して各設定をメンバーへ読み込む
void MainWindow::loadMasterData()
{
    QJsonObject root = loadMasterJson();
    normalizeMasterJson(&root);
    if (!masterLoadFailed) saveMasterJson(root);

    grades = stringListFromJsonArray(root, "grades");
    genders = stringListFromJsonArray(root, "genders");
    subjects = stringListFromJsonArray(root, "subjects");

    auto readInt = [&root](const QString &key, int defaultValue) -> int
    {
        if (!root.contains(key) || !root[key].isDouble())
        {
            return defaultValue;
        }
        return root[key].toInt();
    };

    auto readText = [&root](const QString &key, const QString &defaultValue) -> QString
    {
        const QString value = root.value(key).toString(defaultValue).trimmed();
        return value.isEmpty() ? defaultValue : value;
    };

    cellSectionSize = qMax(40, readInt("cellSectionSize", 115));
    MaxStudentPerTeacher = qMax(1, readInt("MaxStudentPerTeacher", 2));
    scheduleDisplayFontPointSize =
        qBound(6, readInt("scheduleDisplayFontPointSize", scheduleDisplayFontPointSize), 48);
    scheduleDisplayHeaderFontPointSize =
        qBound(6, readInt("scheduleDisplayHeaderFontPointSize", scheduleDisplayHeaderFontPointSize), 48);
    scheduleDisplayCellHeight =
        qBound(0, readInt("scheduleDisplayCellHeight", scheduleDisplayCellHeight), 500);
    scheduleDisplayHeaderHeight =
        qBound(18, readInt("scheduleDisplayHeaderHeight", scheduleDisplayHeaderHeight), 300);
    scheduleDisplayTimeHeaderWidth =
        qBound(24, readInt("scheduleDisplayTimeHeaderWidth", scheduleDisplayTimeHeaderWidth), 300);
    scheduleVerticalLineWidth =
        qMax(0, readInt("scheduleVerticalLineWidth", scheduleVerticalLineWidth));
    scheduleHorizontalLineWidth =
        qMax(0, readInt("scheduleHorizontalLineWidth", scheduleHorizontalLineWidth));
    scheduleVerticalSectionLineWidth =
        qMax(0, readInt("scheduleVerticalSectionLineWidth", scheduleVerticalSectionLineWidth));
    scheduleHorizontalSectionLineWidth =
        qMax(0, readInt("scheduleHorizontalSectionLineWidth", scheduleHorizontalSectionLineWidth));
    schedulePrintDarknessPercent =
        qMax(1, readInt("schedulePrintDarknessPercent", schedulePrintDarknessPercent));
    schedulePrintLineWidthPercent =
        qMax(1, readInt("schedulePrintLineWidthPercent", schedulePrintLineWidthPercent));
    schedulePrintSizePercent =
        qBound(50, readInt("schedulePrintSizePercent", schedulePrintSizePercent), 100);
    schedulePrintFontPointSize =
        qBound(5, readInt("schedulePrintFontPointSize", schedulePrintFontPointSize), 48);
    schedulePrintHeaderFontPointSize =
        qBound(5, readInt("schedulePrintHeaderFontPointSize", schedulePrintHeaderFontPointSize), 48);
    schedulePrintTimeColumnPadding =
        qBound(0, readInt("schedulePrintTimeColumnPadding", schedulePrintTimeColumnPadding), 500);
    schedulePrintDayHeaderHeight =
        qBound(20, readInt("schedulePrintDayHeaderHeight", schedulePrintDayHeaderHeight), 500);
    schedulePrintTeacherHeaderHeight =
        qBound(20, readInt("schedulePrintTeacherHeaderHeight", schedulePrintTeacherHeaderHeight), 500);
    schedulePrintAutoShrinkText =
        qBound(0, readInt("schedulePrintAutoShrinkText", schedulePrintAutoShrinkText), 1);
    studentScheduleTemplate = StudentSchedule::TextTemplate::fromSettings(root);
    studentHonorificEnabled =
        qBound(0, readInt("studentHonorificEnabled", studentHonorificEnabled), 1);
    studentHonorificDefaultSuffix =
        readText("studentHonorificDefaultSuffix", studentHonorificDefaultSuffix);
    studentHonorificSpecialGender =
        readText("studentHonorificSpecialGender", studentHonorificSpecialGender);
    studentHonorificSpecialSuffix =
        readText("studentHonorificSpecialSuffix", studentHonorificSpecialSuffix);
    teacherScheduleBlocksPerPage =
        qBound(1, readInt("teacherScheduleBlocksPerPage", teacherScheduleBlocksPerPage), 20);
    teacherScheduleOneLessonPerLine =
        qBound(0, readInt("teacherScheduleOneLessonPerLine", teacherScheduleOneLessonPerLine), 1);
    teacherScheduleFontPointSize =
        qBound(5, readInt("teacherScheduleFontPointSize", teacherScheduleFontPointSize), 24);
    teacherScheduleIncludeEmptyStudentSlots =
        qBound(0, readInt("teacherScheduleIncludeEmptyStudentSlots", teacherScheduleIncludeEmptyStudentSlots), 1);
    teacherScheduleIncludeEmptySlots =
        qBound(0, readInt("teacherScheduleIncludeEmptySlots", teacherScheduleIncludeEmptySlots), 1);
    schedulePdfOutputDir =
        readText("schedulePdfOutputDir", schedulePdfOutputDir);
    guidanceReportPdfDir =
        readText("guidanceReportPdfDir", guidanceReportPdfDir);
    guidanceReportPdfOutputDir =
        readText("guidanceReportPdfOutputDir", guidanceReportPdfOutputDir);
    guidanceReportPdfRemoveSpacesFromAutoInput =
        qBound(0, readInt("guidanceReportPdfRemoveSpacesFromAutoInput", guidanceReportPdfRemoveSpacesFromAutoInput), 1);
    studentSelectionVisibleRowCount =
        qBound(1, readInt("studentSelectionVisibleRowCount", studentSelectionVisibleRowCount), 30);
    lessonMemoLookbackWeeks =
        qBound(0, readInt("lessonMemoLookbackWeeks", lessonMemoLookbackWeeks), 52);
    scheduleEditConfirmOnUnlock = root.value("scheduleEditConfirmOnUnlock").toInt(EditPassword::Confirmation);
    scheduleEditPassword = root.value("scheduleEditPassword").toInt(0);
    scheduleEditLockedOnStartup =
        qBound(0, readInt("scheduleEditLockedOnStartup", scheduleEditLockedOnStartup), 1);
    scheduleEditConfirmOnHistoryClear =
        qBound(0, readInt("scheduleEditConfirmOnHistoryClear", scheduleEditConfirmOnHistoryClear), 1);
    guidanceReportTitleFontPointSize =
        qBound(5, readInt("guidanceReportTitleFontPointSize", guidanceReportTitleFontPointSize), 72);
    guidanceReportInfoFontPointSize =
        qBound(5, readInt("guidanceReportInfoFontPointSize", guidanceReportInfoFontPointSize), 72);
    guidanceReportOuterLineWidth =
        qBound(0, readInt("guidanceReportOuterLineWidth", guidanceReportOuterLineWidth), 30);
    guidanceReportLineWidth =
        qBound(0, readInt("guidanceReportLineWidth", guidanceReportLineWidth), 30);
    guidanceReportGridLineWidth =
        qBound(0, readInt("guidanceReportGridLineWidth", guidanceReportGridLineWidth), 30);
    guidanceReportBoldFontPointSize =
        qBound(5, readInt("guidanceReportBoldFontPointSize", guidanceReportBoldFontPointSize), 72);
    guidanceReportTextFontPointSize =
        qBound(5, readInt("guidanceReportTextFontPointSize", guidanceReportTextFontPointSize), 72);
    defaultSalaryOneOnTwoRate =
        qMax(0, readInt("salaryOneOnTwoRate", defaultSalaryOneOnTwoRate));
    defaultSalaryOneOnOneRate =
        qMax(0, readInt("salaryOneOnOneRate", defaultSalaryOneOnOneRate));
    defaultSalaryHighSchoolAllowance =
        qMax(0, readInt("salaryHighSchoolAllowance", defaultSalaryHighSchoolAllowance));
    defaultSalaryTransportPay =
        qMax(0, readInt("salaryTransportPay", defaultSalaryTransportPay));

    auto readColor = [&root](const QString &key, const QString &defaultValue) -> QString
    {
        const QString value = root.value(key).toString(defaultValue).trimmed();
        return QColor(value).isValid() ? value : defaultValue;
    };

    scheduleOddRowColor =
        readColor("scheduleOddRowColor", scheduleOddRowColor);
    scheduleEmptyCellColor =
        readColor("scheduleEmptyCellColor", scheduleEmptyCellColor);
    scheduleOddRowEmptyCellColor =
        readColor("scheduleOddRowEmptyCellColor", scheduleOddRowEmptyCellColor);
    scheduleOverCapacityCellColor =
        readColor("scheduleOverCapacityCellColor", scheduleOverCapacityCellColor);
    scheduleSelectedCellColor =
        readColor("scheduleSelectedCellColor", scheduleSelectedCellColor);
    scheduleSameStudentCellColor =
        readColor("scheduleSameStudentCellColor", "#FFC0CB");
    studentScheduleSurnameColor =
        readColor("studentScheduleSurnameColor", scheduleSameStudentCellColor);
    scheduleSelectedCellTextColor =
        readColor("scheduleSelectedCellTextColor", scheduleSelectedCellTextColor);
    scheduleTextColor =
        readColor("scheduleTextColor", scheduleTextColor);
    scheduleOddRowTextColor =
        readColor("scheduleOddRowTextColor", scheduleOddRowTextColor);
    scheduleVerticalLineColor =
        readColor("scheduleVerticalLineColor", scheduleVerticalLineColor);
    scheduleHorizontalLineColor =
        readColor("scheduleHorizontalLineColor", scheduleHorizontalLineColor);
    scheduleVerticalSectionLineColor =
        readColor("scheduleVerticalSectionLineColor", scheduleVerticalSectionLineColor);
    scheduleHorizontalSectionLineColor =
        readColor("scheduleHorizontalSectionLineColor", scheduleHorizontalSectionLineColor);
    guidanceReportTitleColor =
        readColor("guidanceReportTitleColor", guidanceReportTitleColor);
    guidanceReportInfoColor =
        readColor("guidanceReportInfoColor", guidanceReportInfoColor);
    guidanceReportOuterLineColor =
        readColor("guidanceReportOuterLineColor", guidanceReportOuterLineColor);
    guidanceReportLineColor =
        readColor("guidanceReportLineColor", guidanceReportLineColor);
    guidanceReportGridLineColor =
        readColor("guidanceReportGridLineColor", guidanceReportGridLineColor);
    guidanceReportBoldTextColor =
        readColor("guidanceReportBoldTextColor", guidanceReportBoldTextColor);
    guidanceReportTextColor =
        readColor("guidanceReportTextColor", guidanceReportTextColor);

    auto readFloat = [&root](const QString &key, float defaultValue) -> float
    {
        if (!root.contains(key) || !root[key].isDouble())
        {
            return defaultValue;
        }
        return root[key].toDouble();
    };

    scrollSpeed = qMax(0.005, readFloat("scrollSpeed", 0.01));
}

// マスターデータのJSONオブジェクトを読み込む
QJsonObject MainWindow::loadMasterJson()
{
    QByteArray bytes;
    masterLoadFailed = false;
    if (!readDataFile(dataFilePath("master"), &bytes))
    {
        masterLoadFailed = QFile::exists(dataFilePath("master"));
        return {};
    }
    const QJsonObject loaded = QJsonDocument::fromJson(bytes).object();
    QJsonObject normalized = loaded;
    normalizeMasterJson(&normalized);
    for (auto it = loaded.begin(); it != loaded.end(); ++it)
        if (normalized.contains(it.key()) && normalized.value(it.key()).type() != it.value().type())
        {
            masterLoadFailed = true;
            QMessageBox::warning(this, "読み込みエラー", "master.json の項目の型が正しくありません。元ファイルは変更せず、バックアップへ退避しました。\n項目: " + it.key());
            return {};
        }
    return loaded;
}

// 指定したマスター一覧の現在値を既定値として返す
QStringList MainWindow::masterListDefaultValues(const QString &key) const
{
    if (key == "grades")
    {
        return grades;
    }

    if (key == "genders")
    {
        return genders;
    }

    if (key == "subjects")
    {
        return subjects;
    }

    return {};
}

// マスターJSONの欠落値や範囲外の値を補正する
void MainWindow::normalizeMasterJson(QJsonObject *root) const
{
    if (root == nullptr)
    {
        return;
    }

    auto normalizeList = [this, root](const QString &key)
    {
        QStringList values = stringListFromJsonArray(*root, key);

        if (values.isEmpty())
        {
            values = masterListDefaultValues(key);
        }

        (*root)[key] = stringListToJsonArray(values);
    };

    auto normalizeInt = [root](
                            const QString &key,
                            int defaultValue,
                            int minValue,
                            int maxValue)
    {
        (*root)[key] = qBound(
            minValue,
            root->value(key).toInt(defaultValue),
            maxValue);
    };

    auto normalizeDouble = [root](
                               const QString &key,
                               double defaultValue,
                               double minValue,
                               double maxValue)
    {
        (*root)[key] = qBound(
            minValue,
            root->value(key).toDouble(defaultValue),
            maxValue);
    };

    auto normalizeColor = [root](
                              const QString &key,
                              const QString &defaultValue)
    {
        const QString text =
            root->value(key).toString(defaultValue).trimmed();
        (*root)[key] = QColor(text).isValid() ? text : defaultValue;
    };

    auto normalizeText = [root](
                             const QString &key,
                             const QString &defaultValue)
    {
        const QString text =
            root->value(key).toString(defaultValue).trimmed();
        (*root)[key] = text.isEmpty() ? defaultValue : text;
    };

    normalizeList("grades");
    normalizeList("genders");
    normalizeList("subjects");
    root->remove("days");
    root->remove("periods");

    normalizeText("manualFontFamily", "Yu Gothic UI");
    normalizeInt("manualBodyFontSize", 11, 6, 48);
    normalizeInt("manualTitleFontSize", 22, 6, 72);
    normalizeInt("manualHeadingFontSize", 16, 6, 72);
    normalizeInt("manualSubheadingFontSize", 13, 6, 72);
    normalizeInt("manualLineHeight", 140, 100, 240);
    normalizeInt("manualParagraphSpacing", 8, 0, 48);
    normalizeInt("manualMargin", 16, 0, 80);
    normalizeColor("manualTextColor", "#202020");
    normalizeColor("manualHeadingColor", "#244765");
    normalizeColor("manualImportantColor", "#c62828");
    normalizeColor("manualLinkColor", "#1565c0");
    normalizeColor("manualBackgroundColor", "#ffffff");

    normalizeInt("cellSectionSize", cellSectionSize, 40, 2000);
    normalizeInt("MaxStudentPerTeacher", MaxStudentPerTeacher, 1, 20);
    normalizeDouble("scrollSpeed", scrollSpeed, 0.005, 10.0);
    normalizeInt("scheduleDisplayFontPointSize", scheduleDisplayFontPointSize, 6, 48);
    normalizeInt("scheduleDisplayHeaderFontPointSize", scheduleDisplayHeaderFontPointSize, 6, 48);
    normalizeInt("scheduleDisplayCellHeight", scheduleDisplayCellHeight, 0, 500);
    normalizeInt("scheduleDisplayHeaderHeight", scheduleDisplayHeaderHeight, 18, 300);
    normalizeInt("scheduleDisplayTimeHeaderWidth", scheduleDisplayTimeHeaderWidth, 24, 300);

    normalizeColor("scheduleOddRowColor", scheduleOddRowColor);
    normalizeColor("scheduleEmptyCellColor", scheduleEmptyCellColor);
    normalizeColor("scheduleOddRowEmptyCellColor", scheduleOddRowEmptyCellColor);
    normalizeColor("scheduleOverCapacityCellColor", scheduleOverCapacityCellColor);
    normalizeColor("scheduleSelectedCellColor", scheduleSelectedCellColor);
    normalizeColor("scheduleSameStudentCellColor", "#FFC0CB");
    normalizeColor("studentScheduleSurnameColor", root->value("scheduleSameStudentCellColor").toString());
    normalizeColor("scheduleSelectedCellTextColor", scheduleSelectedCellTextColor);
    normalizeColor("scheduleTextColor", scheduleTextColor);
    normalizeColor("scheduleOddRowTextColor", scheduleOddRowTextColor);
    normalizeColor("scheduleVerticalLineColor", scheduleVerticalLineColor);
    normalizeInt("scheduleVerticalLineWidth", scheduleVerticalLineWidth, 0, 20);
    normalizeColor("scheduleHorizontalLineColor", scheduleHorizontalLineColor);
    normalizeInt("scheduleHorizontalLineWidth", scheduleHorizontalLineWidth, 0, 20);
    normalizeColor("scheduleVerticalSectionLineColor", scheduleVerticalSectionLineColor);
    normalizeInt("scheduleVerticalSectionLineWidth", scheduleVerticalSectionLineWidth, 0, 30);
    normalizeColor("scheduleHorizontalSectionLineColor", scheduleHorizontalSectionLineColor);
    normalizeInt("scheduleHorizontalSectionLineWidth", scheduleHorizontalSectionLineWidth, 0, 30);

    normalizeInt("schedulePrintDarknessPercent", schedulePrintDarknessPercent, 1, 300);
    normalizeInt("schedulePrintLineWidthPercent", schedulePrintLineWidthPercent, 1, 300);
    normalizeInt("schedulePrintSizePercent", schedulePrintSizePercent, 50, 100);
    normalizeInt("schedulePrintFontPointSize", schedulePrintFontPointSize, 5, 48);
    normalizeInt("schedulePrintHeaderFontPointSize", schedulePrintHeaderFontPointSize, 5, 48);
    normalizeInt("schedulePrintTimeColumnPadding", schedulePrintTimeColumnPadding, 0, 500);
    normalizeInt("schedulePrintDayHeaderHeight", schedulePrintDayHeaderHeight, 20, 500);
    normalizeInt("schedulePrintTeacherHeaderHeight", schedulePrintTeacherHeaderHeight, 20, 500);
    normalizeInt("schedulePrintAutoShrinkText", schedulePrintAutoShrinkText, 0, 1);
    StudentSchedule::TextTemplate::fromSettings(*root).writeSettings(*root);
    normalizeInt("studentHonorificEnabled", studentHonorificEnabled, 0, 1);
    normalizeText("studentHonorificDefaultSuffix", studentHonorificDefaultSuffix);
    normalizeText("studentHonorificSpecialGender", studentHonorificSpecialGender);
    normalizeText("studentHonorificSpecialSuffix", studentHonorificSpecialSuffix);
    normalizeInt("teacherScheduleBlocksPerPage", teacherScheduleBlocksPerPage, 1, 20);
    normalizeInt("teacherScheduleOneLessonPerLine", teacherScheduleOneLessonPerLine, 0, 1);
    normalizeInt("teacherScheduleFontPointSize", teacherScheduleFontPointSize, 5, 24);
    normalizeInt("teacherScheduleIncludeEmptyStudentSlots", teacherScheduleIncludeEmptyStudentSlots, 0, 1);
    normalizeInt("teacherScheduleIncludeEmptySlots", teacherScheduleIncludeEmptySlots, 0, 1);
    normalizeText("schedulePdfOutputDir", schedulePdfOutputDir);
    normalizeText("guidanceReportPdfDir", guidanceReportPdfDir);
    normalizeText("guidanceReportPdfOutputDir", guidanceReportPdfOutputDir);
    normalizeInt("guidanceReportPdfRemoveSpacesFromAutoInput", guidanceReportPdfRemoveSpacesFromAutoInput, 0, 1);
    normalizeInt("studentSelectionVisibleRowCount", studentSelectionVisibleRowCount, 1, 30);
    normalizeInt("lessonMemoLookbackWeeks", lessonMemoLookbackWeeks, 0, 52);
    (*root)["scheduleEditConfirmOnUnlock"] = EditPassword::normalizeUnlockMethod(
        root->value("scheduleEditConfirmOnUnlock").toInt(EditPassword::Confirmation));
    (*root)["scheduleEditPassword"] = EditPassword::normalizeStoredValue(root->value("scheduleEditPassword").toInt(0));
    normalizeInt("scheduleEditLockedOnStartup", scheduleEditLockedOnStartup, 0, 1);
    normalizeInt("scheduleEditConfirmOnHistoryClear", scheduleEditConfirmOnHistoryClear, 0, 1);

    normalizeInt("guidanceReportTitleFontPointSize", guidanceReportTitleFontPointSize, 5, 72);
    normalizeInt("guidanceReportInfoFontPointSize", guidanceReportInfoFontPointSize, 5, 72);
    normalizeInt("guidanceReportOuterLineWidth", guidanceReportOuterLineWidth, 0, 30);
    normalizeInt("guidanceReportLineWidth", guidanceReportLineWidth, 0, 30);
    normalizeInt("guidanceReportGridLineWidth", guidanceReportGridLineWidth, 0, 30);
    normalizeInt("guidanceReportBoldFontPointSize", guidanceReportBoldFontPointSize, 5, 72);
    normalizeInt("guidanceReportTextFontPointSize", guidanceReportTextFontPointSize, 5, 72);
    normalizeColor("guidanceReportTitleColor", guidanceReportTitleColor);
    normalizeColor("guidanceReportInfoColor", guidanceReportInfoColor);
    normalizeColor("guidanceReportOuterLineColor", guidanceReportOuterLineColor);
    normalizeColor("guidanceReportLineColor", guidanceReportLineColor);
    normalizeColor("guidanceReportGridLineColor", guidanceReportGridLineColor);
    normalizeColor("guidanceReportBoldTextColor", guidanceReportBoldTextColor);
    normalizeColor("guidanceReportTextColor", guidanceReportTextColor);

    normalizeInt("salaryOneOnTwoRate", defaultSalaryOneOnTwoRate, 0, 999999);
    normalizeInt("salaryOneOnOneRate", defaultSalaryOneOnOneRate, 0, 999999);
    normalizeInt("salaryHighSchoolAllowance", defaultSalaryHighSchoolAllowance, 0, 999999);
    normalizeInt("salaryTransportPay", defaultSalaryTransportPay, 0, 999999);
    root->remove("salaryBusinessPay");
    root->remove("scheduleSelectedCellWhiteText");
}

// マスターデータのJSONオブジェクトを保存する
bool MainWindow::saveMasterJson(const QJsonObject &root)
{
    QJsonObject normalizedRoot = root;
    normalizeMasterJson(&normalizedRoot);

    if (masterLoadFailed)
    {
        QMessageBox::warning(this, "保存エラー", "master.json の読み込みに失敗しているため、設定は保存できません。元ファイルを確認してください。");
        return false;
    }
    return writeDataFile(dataFilePath("master"), QJsonDocument(normalizedRoot).toJson(QJsonDocument::Indented));
}

// 設定変更後に必要な画面と時間割構造だけを更新する
void MainWindow::refreshAfterMasterDataChanged(
    bool scheduleStructureChanged,
    bool masterListsChanged)
{
    loadMasterData();

    if (scheduleStructureChanged)
    {
        schedule.resize(days.size());

        for (QVector<TeacherColumn> &daySchedule : schedule)
        {
            if (daySchedule.isEmpty())
            {
                TeacherColumn emptyColumn;
                daySchedule.append(emptyColumn);
            }

            for (TeacherColumn &teacher : daySchedule)
            {
                teacher.lessons.resize(periods.size());

                for (QVector<LessonData> &periodLessons : teacher.lessons)
                {
                    periodLessons.resize(MaxStudentPerTeacher);
                }

                normalizeTeacherLessonMaxStudents(teacher);
            }
        }
    }

    if (masterListsChanged)
    {
        ui->studentGradeComboBox->clear();
        ui->studentGradeComboBox->addItem("");
        ui->studentGradeComboBox->addItems(grades);

        ui->studenGenderComboBox->clear();
        ui->studenGenderComboBox->addItem("");
        ui->studenGenderComboBox->addItems(genders);

        sortStudentList(allStudents);
        clearStudentEntry();
        renderStudentList();

        if (!ui->teacherListView->currentIndex().isValid())
        {
            clearTeacherEntry();
        }
    }

    renderTable();

    if (scheduleStructureChanged)
    {
        clearCellEditHistory();
    }

    updateScheduleEditModeUi();
}

#if 0
// 旧設定ダイアログ群。統合設定画面への移行前の実装として残す。
// 曜日・時限などのマスター一覧を複数行で編集する
void MainWindow::editMasterListValues(const QString &key, const QString &label)
{
    if ((key == "days" || key == "periods") &&
        !ensureScheduleEditable(label + "の編集"))
    {
        return;
    }

    QJsonObject root = loadMasterJson();
    normalizeMasterJson(&root);

    const bool scheduleHeaderEdit = key == "days" || key == "periods";
    const QStringList currentValues =
        scheduleHeaderEdit
            ? (key == "days" ? days : periods)
            : stringListFromJsonArray(root, key);

    QDialog dialog(this);
    dialog.setWindowTitle(label + "の編集");
    dialog.resize(420, 420);

    QVBoxLayout layout(&dialog);
    auto *editor = new QPlainTextEdit(&dialog);
    editor->setPlainText(currentValues.join('\n'));
    layout.addWidget(editor);

    QDialogButtonBox buttonBox(
        QDialogButtonBox::Save | QDialogButtonBox::Cancel,
        &dialog);
    layout.addWidget(&buttonBox);

    connect(
        &buttonBox,
        &QDialogButtonBox::accepted,
        &dialog,
        &QDialog::accept);
    connect(
        &buttonBox,
        &QDialogButtonBox::rejected,
        &dialog,
        &QDialog::reject);

    if (dialog.exec() != QDialog::Accepted)
    {
        return;
    }

    QStringList values = stringListFromText(editor->toPlainText());

    if (values.isEmpty())
    {
        return;
    }

    if (!confirmTeacherEditorChanges())
    {
        return;
    }

    if (!confirmClearCellEditHistory(label + "の編集"))
    {
        return;
    }

    if (scheduleHeaderEdit)
    {
        if (key == "days")
        {
            days = values;
        }
        else
        {
            periods = values;
        }

        schedule.resize(days.size());

        for (QVector<TeacherColumn> &daySchedule : schedule)
        {
            if (daySchedule.isEmpty())
            {
                TeacherColumn emptyColumn;
                daySchedule.append(emptyColumn);
            }

            for (TeacherColumn &teacher : daySchedule)
            {
                teacher.lessons.resize(periods.size());

                for (QVector<LessonData> &periodLessons : teacher.lessons)
                {
                    periodLessons.resize(MaxStudentPerTeacher);
                }

                normalizeTeacherLessonMaxStudents(teacher);
            }
        }

        renderTable();
        clearCellEditHistory();
        statusBar()->showMessage("この時間割の" + label + "を変更しました", 2000);
        return;
    }

    root[key] = stringListToJsonArray(values);

    if (!confirmClearCellEditHistory("マスターデータの管理"))
    {
        return;
    }

    if (!saveMasterJson(root))
    {
        return;
    }

    refreshAfterMasterDataChanged();
    statusBar()->showMessage(label + "を保存しました", 2000);
}

// 数値や文字列のマスター設定を編集する画面を表示する
void MainWindow::showMasterDataDialog()
{
    QJsonObject root = loadMasterJson();
    normalizeMasterJson(&root);

    const QVector<MasterField> fields = {
        {"cellSectionSize", "【画面表示】時間割セル横幅", MasterFieldType::Int, cellSectionSize, 40, 2000},
        {"scheduleDisplayCellHeight", "【画面表示】時間割セル縦幅（0で自動）", MasterFieldType::Int, scheduleDisplayCellHeight, 0, 500},
        {"scheduleDisplayFontPointSize", "【画面表示】時間割セル文字サイズ", MasterFieldType::Int, scheduleDisplayFontPointSize, 6, 48},
        {"scheduleDisplayHeaderFontPointSize", "【画面表示】時間割ヘッダー文字サイズ", MasterFieldType::Int, scheduleDisplayHeaderFontPointSize, 6, 48},
        {"scheduleDisplayHeaderHeight", "【画面表示】横ヘッダー高さ", MasterFieldType::Int, scheduleDisplayHeaderHeight, 18, 300},
        {"scheduleDisplayTimeHeaderWidth", "【画面表示】縦ヘッダー幅", MasterFieldType::Int, scheduleDisplayTimeHeaderWidth, 24, 300},
        {"MaxStudentPerTeacher", "【画面表示】1コマ最大生徒数", MasterFieldType::Int, MaxStudentPerTeacher, 1, 20},
        {"scrollSpeed", "【画面表示】横スクロール速度", MasterFieldType::Double, 0, 0, 0, scrollSpeed, 0.005, 10.0},

        {"scheduleVerticalLineWidth", "【画面・印刷共通】縦線の太さ", MasterFieldType::Int, scheduleVerticalLineWidth, 0, 20},
        {"scheduleHorizontalLineWidth", "【画面・印刷共通】横線の太さ", MasterFieldType::Int, scheduleHorizontalLineWidth, 0, 20},
        {"scheduleVerticalSectionLineWidth", "【画面・印刷共通】曜日区切り縦線の太さ", MasterFieldType::Int, scheduleVerticalSectionLineWidth, 0, 30},
        {"scheduleHorizontalSectionLineWidth", "【画面・印刷共通】時限区切り横線の太さ", MasterFieldType::Int, scheduleHorizontalSectionLineWidth, 0, 30},

        {"schedulePrintDarknessPercent", "【印刷】濃さ(%)", MasterFieldType::Int, schedulePrintDarknessPercent, 1, 300},
        {"schedulePrintLineWidthPercent", "【印刷】線幅(%)", MasterFieldType::Int, schedulePrintLineWidthPercent, 1, 300},
        {"schedulePrintSizePercent", "【印刷】時間割全体サイズ(%)", MasterFieldType::Int, schedulePrintSizePercent, 50, 100},
        {"schedulePrintFontPointSize", "【印刷】時間割セル文字サイズ", MasterFieldType::Int, schedulePrintFontPointSize, 5, 48},
        {"schedulePrintHeaderFontPointSize", "【印刷】時間割ヘッダー文字サイズ", MasterFieldType::Int, schedulePrintHeaderFontPointSize, 5, 48},
        {"schedulePrintTimeColumnPadding", "【印刷】時間列の追加幅", MasterFieldType::Int, schedulePrintTimeColumnPadding, 0, 500},
        {"schedulePrintDayHeaderHeight", "【印刷】曜日ヘッダー高さ", MasterFieldType::Int, schedulePrintDayHeaderHeight, 20, 500},
        {"schedulePrintTeacherHeaderHeight", "【印刷】講師ヘッダー高さ", MasterFieldType::Int, schedulePrintTeacherHeaderHeight, 20, 500},
        {"schedulePrintAutoShrinkText", "【印刷】文字が入らない時に自動縮小（0=オフ、1=オン）", MasterFieldType::Int, schedulePrintAutoShrinkText, 0, 1},
        {"studentHonorificEnabled", "【敬称】生徒名に敬称を付ける（0=オフ、1=オン）", MasterFieldType::Int, studentHonorificEnabled, 0, 1},
        {"studentHonorificDefaultSuffix", "【敬称】通常の敬称", MasterFieldType::Text, 0, 0, 0, 0.0, 0.0, 0.0, studentHonorificDefaultSuffix},
        {"studentHonorificSpecialGender", "【敬称】特別に変える性別", MasterFieldType::Text, 0, 0, 0, 0.0, 0.0, 0.0, studentHonorificSpecialGender},
        {"studentHonorificSpecialSuffix", "【敬称】特別な性別の敬称", MasterFieldType::Text, 0, 0, 0, 0.0, 0.0, 0.0, studentHonorificSpecialSuffix},
        {"teacherScheduleBlocksPerPage", "【講師予定表】1ページのブロック数", MasterFieldType::Int, teacherScheduleBlocksPerPage, 1, 20},
        {"teacherScheduleOneLessonPerLine", "【講師予定表】1コマ分を1行で表示（0=オフ、1=オン）", MasterFieldType::Int, teacherScheduleOneLessonPerLine, 0, 1},
        {"teacherScheduleFontPointSize", "【講師予定表】文字サイズ", MasterFieldType::Int, teacherScheduleFontPointSize, 5, 24},
        {"teacherScheduleIncludeEmptyStudentSlots", "【講師予定表】空き生徒枠も空欄で印刷（0=オフ、1=オン）", MasterFieldType::Int, teacherScheduleIncludeEmptyStudentSlots, 0, 1},
        {"teacherScheduleIncludeEmptySlots", "【講師予定表】授業なしの時限も空欄で印刷（0=オフ、1=オン）", MasterFieldType::Int, teacherScheduleIncludeEmptySlots, 0, 1},
        {"schedulePdfOutputDir", "【PDF】時間割PDFの保存先フォルダ", MasterFieldType::Text, 0, 0, 0, 0.0, 0.0, 0.0, schedulePdfOutputDir},
        {"guidanceReportPdfOutputDir", "【指導報告書PDF】分割後の保存先フォルダ", MasterFieldType::Text, 0, 0, 0, 0.0, 0.0, 0.0, guidanceReportPdfOutputDir},
        {"guidanceReportPdfRemoveSpacesFromAutoInput", "【指導報告書PDF】自動入力時に名前・教科の空白を削除（0=オフ、1=オン）", MasterFieldType::Int, guidanceReportPdfRemoveSpacesFromAutoInput, 0, 1},
        {"studentSelectionVisibleRowCount", "【選択ダイアログ】生徒名・教科リスト表示行数", MasterFieldType::Int, studentSelectionVisibleRowCount, 1, 30},
        {"lessonMemoLookbackWeeks", "【授業メモ】空欄時にさかのぼる週数（0でオフ）", MasterFieldType::Int, lessonMemoLookbackWeeks, 0, 52},

        {"scheduleEditLockedOnStartup", "【編集ロック】アプリの起動時、閲覧モードに固定する（オフの場合は終了時の状態を保存）", MasterFieldType::Bool, scheduleEditLockedOnStartup},

        {"guidanceReportTitleFontPointSize", "【指導報告書】指導報告書の文字サイズ", MasterFieldType::Int, guidanceReportTitleFontPointSize, 5, 72},
        {"guidanceReportInfoFontPointSize", "【指導報告書】学年・氏名・教科のサイズ", MasterFieldType::Int, guidanceReportInfoFontPointSize, 5, 72},
        {"guidanceReportOuterLineWidth", "【指導報告書】外枠の太さ", MasterFieldType::Int, guidanceReportOuterLineWidth, 0, 30},
        {"guidanceReportLineWidth", "【指導報告書】枠の太さ", MasterFieldType::Int, guidanceReportLineWidth, 0, 30},
        {"guidanceReportGridLineWidth", "【指導報告書】マス目の太さ", MasterFieldType::Int, guidanceReportGridLineWidth, 0, 30},
        {"guidanceReportBoldFontPointSize", "【指導報告書】太文字の大きさ", MasterFieldType::Int, guidanceReportBoldFontPointSize, 5, 72},
        {"guidanceReportTextFontPointSize", "【指導報告書】その他文字の大きさ", MasterFieldType::Int, guidanceReportTextFontPointSize, 5, 72},

        {"salaryOneOnTwoRate", "【給与】1:2コマ給の既定値", MasterFieldType::Int, defaultSalaryOneOnTwoRate, 0, 999999},
        {"salaryOneOnOneRate", "【給与】1:1コマ給の既定値", MasterFieldType::Int, defaultSalaryOneOnOneRate, 0, 999999},
        {"salaryHighSchoolAllowance", "【給与】高校生手当の既定値", MasterFieldType::Int, defaultSalaryHighSchoolAllowance, 0, 999999},
        {"salaryTransportPay", "【給与】交通費の既定値", MasterFieldType::Int, defaultSalaryTransportPay, 0, 999999}};

    QDialog dialog(this);
    dialog.setWindowTitle("マスターデータの管理");
    dialog.resize(720, 720);

    QVBoxLayout dialogLayout(&dialog);
    QScrollArea scrollArea(&dialog);
    QWidget formWidget(&scrollArea);
    QFormLayout formLayout(&formWidget);

    struct FieldEditor
    {
        MasterField field;
        QWidget *widget;
    };

    QVector<FieldEditor> editors;

    for (const MasterField &field : fields)
    {
        QWidget *editor = nullptr;

        if (field.type == MasterFieldType::Bool)
        {
            auto *checkBox = new QCheckBox(&formWidget);
            checkBox->setChecked(root.value(field.key).toInt(field.defaultInt) != 0);
            editor = checkBox;
        }
        else
        {
            auto *lineEdit = new QLineEdit(&formWidget);

            if (field.type == MasterFieldType::Int)
            {
                const int value = qBound(
                    field.minInt,
                    root.value(field.key).toInt(field.defaultInt),
                    field.maxInt);
                lineEdit->setText(QString::number(value));
            }
            else if (field.type == MasterFieldType::Double)
            {
                const double value = qBound(
                    field.minDouble,
                    root.value(field.key).toDouble(field.defaultDouble),
                    field.maxDouble);
                lineEdit->setText(QString::number(value));
            }
            else if (field.type == MasterFieldType::Color)
            {
                lineEdit->setText(colorText(root, field.key, field.defaultText));
            }
            else
            {
                lineEdit->setText(root.value(field.key).toString(field.defaultText));
            }

            editor = lineEdit;
        }

        formLayout.addRow(field.label, editor);
        editors.append({field, editor});
    }

    formWidget.setLayout(&formLayout);
    scrollArea.setWidget(&formWidget);
    scrollArea.setWidgetResizable(true);
    dialogLayout.addWidget(&scrollArea);

    QDialogButtonBox buttonBox(
        QDialogButtonBox::Save | QDialogButtonBox::Cancel,
        &dialog);
    dialogLayout.addWidget(&buttonBox);

    connect(
        &buttonBox,
        &QDialogButtonBox::accepted,
        &dialog,
        &QDialog::accept);
    connect(
        &buttonBox,
        &QDialogButtonBox::rejected,
        &dialog,
        &QDialog::reject);

    if (dialog.exec() != QDialog::Accepted)
    {
        return;
    }

    for (const FieldEditor &editor : editors)
    {
        const MasterField &field = editor.field;

        if (field.type == MasterFieldType::Bool)
        {
            auto *checkBox = qobject_cast<QCheckBox *>(editor.widget);
            root[field.key] = checkBox != nullptr && checkBox->isChecked() ? 1 : 0;
            continue;
        }
        auto *lineEdit = qobject_cast<QLineEdit *>(editor.widget);
        const QString text =
            lineEdit == nullptr ? QString() : lineEdit->text().trimmed();

        if (field.type == MasterFieldType::Int)
        {
            bool ok = false;
            const int parsed = text.toInt(&ok);
            root[field.key] =
                qBound(field.minInt, ok ? parsed : field.defaultInt, field.maxInt);
        }
        else if (field.type == MasterFieldType::Double)
        {
            bool ok = false;
            const double parsed = text.toDouble(&ok);
            root[field.key] =
                qBound(field.minDouble, ok ? parsed : field.defaultDouble, field.maxDouble);
        }
        else if (field.type == MasterFieldType::Color)
        {
            root[field.key] =
                QColor(text).isValid() ? text : field.defaultText;
        }
        else
        {
            root[field.key] = text.isEmpty() ? field.defaultText : text;
        }
    }

    if (!confirmTeacherEditorChanges())
    {
        return;
    }

    if (!saveMasterJson(root))
    {
        return;
    }

    refreshAfterMasterDataChanged();
    statusBar()->showMessage("マスターデータを保存しました", 2000);
}

// 時間割と指導報告書の色設定画面を表示する
void MainWindow::showScheduleColorDialog()
{
    QJsonObject root = loadMasterJson();
    normalizeMasterJson(&root);

    struct ColorField
    {
        QString key;
        QString label;
        QString defaultColor;
    };

    const QVector<ColorField> fields = {
        {"scheduleOddRowColor", "【時間割】奇数行の網掛け色", scheduleOddRowColor},
        {"scheduleEmptyCellColor", "【時間割】偶数行の空きコマ色", scheduleEmptyCellColor},
        {"scheduleOddRowEmptyCellColor", "【時間割】奇数行の空きコマ色", scheduleOddRowEmptyCellColor},
        {"scheduleOverCapacityCellColor", "【時間割】最大人数外セルの色", scheduleOverCapacityCellColor},
        {"scheduleSelectedCellColor", "【時間割】選択中セルの色", scheduleSelectedCellColor},
        {"scheduleSelectedCellTextColor", "【時間割】選択中セルの文字色", scheduleSelectedCellTextColor},
        {"scheduleTextColor", "【時間割】通常行の文字色", scheduleTextColor},
        {"scheduleOddRowTextColor", "【時間割】奇数行の文字色", scheduleOddRowTextColor},
        {"scheduleVerticalLineColor", "【時間割】縦線の色", scheduleVerticalLineColor},
        {"scheduleHorizontalLineColor", "【時間割】横線の色", scheduleHorizontalLineColor},
        {"scheduleVerticalSectionLineColor", "【時間割】曜日区切り縦線の色", scheduleVerticalSectionLineColor},
        {"scheduleHorizontalSectionLineColor", "【時間割】時限区切り横線の色", scheduleHorizontalSectionLineColor},
        {"guidanceReportTitleColor", "【指導報告書】指導報告書の文字色", guidanceReportTitleColor},
        {"guidanceReportInfoColor", "【指導報告書】学年・氏名・教科の色", guidanceReportInfoColor},
        {"guidanceReportOuterLineColor", "【指導報告書】外枠の色", guidanceReportOuterLineColor},
        {"guidanceReportLineColor", "【指導報告書】枠の色", guidanceReportLineColor},
        {"guidanceReportGridLineColor", "【指導報告書】マス目の色", guidanceReportGridLineColor},
        {"guidanceReportBoldTextColor", "【指導報告書】太文字の色", guidanceReportBoldTextColor},
        {"guidanceReportTextColor", "【指導報告書】文字の色", guidanceReportTextColor}};

    QDialog dialog(this);
    dialog.setWindowTitle("色の設定");

    QFormLayout formLayout(&dialog);
    QVector<QPushButton *> buttons;

    auto buttonStyle = [](const QString &colorText)
    {
        return QString("background-color: %1; color: %2;")
            .arg(colorText)
            .arg(QColor(colorText).lightness() < 128 ? "#ffffff" : "#000000");
    };

    for (const ColorField &field : fields)
    {
        const QString colorText =
            QColor(root.value(field.key).toString(field.defaultColor)).isValid()
                ? root.value(field.key).toString(field.defaultColor)
                : field.defaultColor;
        auto *button = new QPushButton(colorText, &dialog);
        button->setStyleSheet(buttonStyle(colorText));
        button->setProperty("colorKey", field.key);
        button->setProperty("colorText", colorText);
        buttons.append(button);
        formLayout.addRow(field.label, button);

        connect(
            button,
            &QPushButton::clicked,
            this,
            [this, button, field, buttonStyle]()
            {
                const QColor current(button->property("colorText").toString());
                const QColor selected =
                    QColorDialog::getColor(
                        current.isValid() ? current : QColor(field.defaultColor),
                        this,
                        field.label);

                if (!selected.isValid())
                {
                    return;
                }

                const QString colorText = selected.name();
                button->setText(colorText);
                button->setProperty("colorText", colorText);
                button->setStyleSheet(buttonStyle(colorText));
            });
    }

    QDialogButtonBox buttonBox(
        QDialogButtonBox::Save | QDialogButtonBox::Cancel,
        &dialog);
    formLayout.addRow(&buttonBox);

    connect(
        &buttonBox,
        &QDialogButtonBox::accepted,
        &dialog,
        &QDialog::accept);
    connect(
        &buttonBox,
        &QDialogButtonBox::rejected,
        &dialog,
        &QDialog::reject);

    if (dialog.exec() != QDialog::Accepted)
    {
        return;
    }

    for (const QPushButton *button : buttons)
    {
        const QString key = button->property("colorKey").toString();
        const QString colorText = button->property("colorText").toString();

        if (QColor(colorText).isValid())
        {
            root[key] = colorText;
        }
    }

    if (!confirmTeacherEditorChanges())
    {
        return;
    }

    if (!saveMasterJson(root))
    {
        return;
    }

    refreshAfterMasterDataChanged();
    statusBar()->showMessage("色の設定を保存しました", 2000);
}
#endif

// 統合設定ダイアログを表示して変更を一度の確認と保存で反映する
void MainWindow::showSettingsDialog(int initialTab)
{
    QJsonObject root = loadMasterJson();
    if (masterLoadFailed) return;
    normalizeMasterJson(&root);

    SettingsDialog dialog(
        root,
        days,
        periods,
        !scheduleEditLocked,
        this);
    dialog.setCurrentTab(initialTab);

    if (dialog.exec() != QDialog::Accepted)
    {
        return;
    }

    QJsonObject updatedSettings = dialog.settings();
    normalizeMasterJson(&updatedSettings);

    const QStringList updatedDays = dialog.days();
    const QStringList updatedPeriods = dialog.periods();
    const bool scheduleStructureChanged =
        updatedDays != days ||
        updatedPeriods != periods ||
        updatedSettings.value("MaxStudentPerTeacher")
                .toInt(MaxStudentPerTeacher) != MaxStudentPerTeacher;
    const bool masterListsChanged =
        updatedSettings.value("grades") != root.value("grades") ||
        updatedSettings.value("genders") != root.value("genders") ||
        updatedSettings.value("subjects") != root.value("subjects");
    const bool jsonSettingsChanged = updatedSettings != root;

    if (!scheduleStructureChanged && !jsonSettingsChanged)
    {
        statusBar()->showMessage("設定に変更はありません", 2000);
        return;
    }

    if (scheduleStructureChanged && !ensureScheduleEditable("時間割の構成変更")) return;

    updateCell();

    if (masterListsChanged &&
        (!confirmStudentEditorChanges() || !confirmTeacherEditorChanges()))
    {
        return;
    }

    const int historyWarningEnabled =
        updatedSettings.value("scheduleEditConfirmOnHistoryClear").toInt(1);

    if (scheduleStructureChanged &&
        !confirmClearCellEditHistory(
            "時間割の構成変更",
            historyWarningEnabled))
    {
        return;
    }

    QVector<QVector<TeacherColumn>> migratedSchedule = schedule;
    if (scheduleStructureChanged)
    {
        if (!DataIntegrity::validScheduleDays(updatedDays))
        {
            QMessageBox::warning(this, "設定できません", "曜日は月〜日から1つ以上選択してください。");
            return;
        }
        if (updatedDays != days && !DataIntegrity::validScheduleDays(days))
        {
            QMessageBox::warning(this, "設定できません", "現在の曜日と日付の対応を確認できないため、曜日変更を中止しました。元の時間割を保持します。");
            return;
        }
        if (updatedPeriods.isEmpty())
        {
            QMessageBox::warning(this, "設定できません", "時限は1件以上必要です。");
            return;
        }
        const int capacity = updatedSettings.value("MaxStudentPerTeacher").toInt(MaxStudentPerTeacher);
        int removedLessons = 0;
        int removedTeachers = 0;
        for (int d = 0; d < schedule.size(); ++d)
            for (const TeacherColumn &teacher : schedule[d])
            {
                if (!updatedDays.contains(days.value(d)) && !teacher.teacherName.isEmpty()) ++removedTeachers;
                for (int p = 0; p < teacher.lessons.size(); ++p)
                    for (int i = 0; i < teacher.lessons[p].size(); ++i)
                        if ((!updatedDays.contains(days.value(d)) || !updatedPeriods.contains(periods.value(p)) || i >= capacity) &&
                            !lessonDataIsEmpty(teacher.lessons[p][i])) ++removedLessons;
            }
        if ((removedLessons > 0 || removedTeachers > 0) && QMessageBox::question(this, "授業データの削除確認",
                QString("構成変更により授業 %1 件、曜日から講師名 %2 件が削除されます。\n変更前の内容をバックアップして続けますか？")
                    .arg(removedLessons).arg(removedTeachers), QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes) return;
        if (!backupCurrentSchedule()) return;
        migratedSchedule.clear();
        for (int d = 0; d < updatedDays.size(); ++d)
        {
            const int oldDayIndex = days.indexOf(updatedDays[d]);
            // 列位置ではなく曜日名で照合し、途中の曜日を外しても授業の日付を保つ。
            QVector<TeacherColumn> columns = oldDayIndex >= 0 && oldDayIndex < schedule.size()
                ? schedule[oldDayIndex] : QVector<TeacherColumn>{TeacherColumn()};
            for (TeacherColumn &teacher : columns)
            {
                const auto oldLessons = teacher.lessons;
                teacher.lessons.clear();
                for (const QString &period : updatedPeriods)
                {
                    const int oldIndex = periods.indexOf(period);
                    QVector<LessonData> lessons = oldIndex >= 0 && oldIndex < oldLessons.size()
                        ? oldLessons[oldIndex] : QVector<LessonData>();
                    lessons.resize(capacity);
                    teacher.lessons.append(lessons);
                }
            }
            migratedSchedule.append(columns);
        }
    }
    // インデックス保存の性別を別の意味へ変えてしまう変更を防ぐ。
    const QJsonArray oldGenders = root.value("genders").toArray();
    const QJsonArray newGenders = updatedSettings.value("genders").toArray();
    for (const GradeStudents &group : allStudents)
        for (const StudentData &student : group.students)
            if (student.gender > 0 && (student.gender > newGenders.size() || student.gender > oldGenders.size() ||
                newGenders.at(student.gender - 1) != oldGenders.at(student.gender - 1)))
            {
                QMessageBox::warning(this, "設定できません", "登録済み生徒の性別が変わるため、使用中の性別の削除・並べ替え・名前変更はできません。");
                return;
            }

    if (jsonSettingsChanged && !saveMasterJson(updatedSettings))
    {
        return;
    }

    const auto sentEntriesBefore = scheduleStructureChanged ? sentStudentScheduleEntries() : QVector<LessonRecord>();
    schedule = migratedSchedule;
    days = updatedDays;
    periods = updatedPeriods;
    if (scheduleStructureChanged) clearChangedStudentSchedules(sentEntriesBefore);
    refreshAfterMasterDataChanged(
        scheduleStructureChanged,
        masterListsChanged);
    applyManualStyle();
    statusBar()->showMessage("設定を保存しました", 2000);
}

// 旧メニューから統合設定画面の基本データタブを開く
void MainWindow::editMasterListValues(const QString &key, const QString &label)
{
    Q_UNUSED(key);
    Q_UNUSED(label);
    showSettingsDialog(SettingsDialog::BasicDataTab);
}

// 旧設定メニューから統合設定画面を開く
void MainWindow::showMasterDataDialog()
{
    showSettingsDialog(SettingsDialog::BasicDataTab);
}

// 旧色設定メニューから統合設定画面の時間割タブを開く
void MainWindow::showScheduleColorDialog()
{
    showSettingsDialog(SettingsDialog::ScheduleTab);
}

// 共通ボタンの表示を切り替え、各タブへモードを反映する。
void MainWindow::updateEditModeUi()
{
    if (scheduleEditLocked)
    {
        ui->scheduleEditModeButton->setText("🔒 閲覧モード");
        ui->scheduleEditModeButton->setToolTip("クリックして編集モードへ切り替えます");
        ui->scheduleEditModeButton->setStyleSheet(
            "QPushButton { background-color: #dbeafe; color: #1e3a8a; "
            "font-weight: bold; padding: 6px; }");
    }
    else
    {
        ui->scheduleEditModeButton->setText("🔓 編集モード");
        ui->scheduleEditModeButton->setToolTip("クリックして閲覧モードへ戻します");
        ui->scheduleEditModeButton->setStyleSheet(
            "QPushButton { background-color: #fef3c7; color: #78350f; "
            "font-weight: bold; padding: 6px; }");
    }

    updateScheduleEditModeUi();
    updateStudentEditorUi();
    updateTeacherEditorUi();
}

// メニューと全タブ共通のボタンを対応する処理へ接続する
void MainWindow::setupActions()
{
    connect(ui->scheduleEditModeButton, &QPushButton::clicked,
        this, &MainWindow::toggleScheduleEditMode);

    connect(ui->actionOpenBackups, &QAction::triggered, this, [this]()
    {
        const QString path = safeStorage.backupDirectory();
        if (!QDir().mkpath(path) || !QDesktopServices::openUrl(QUrl::fromLocalFile(path)))
            QMessageBox::warning(this, "バックアップ", "バックアップフォルダーを開けませんでした。\n" + path);
    });
    connect(ui->actionScheduleLoad, &QAction::triggered, this, &MainWindow::loadScheduleButton);
    connect(
        ui->actionScheduleSave,
        &QAction::triggered,
        this,
        [this]()
        {
            saveScheduleFromUi();
        });
    connect(ui->actionSchedulePrint, &QAction::triggered, this, &MainWindow::showSchedulePrintPreview);
    connect(ui->actionSchedulePdfOutput, &QAction::triggered, this, &MainWindow::exportSchedulePdf);
    connect(
        ui->actionStudentLoad,
        &QAction::triggered,
        this,
        &MainWindow::openStudentDataFileLocation);
    connect(
        ui->actionTeacherLoad,
        &QAction::triggered,
        this,
        &MainWindow::openTeacherDataFileLocation);

    connect(ui->actionCopyCell, &QAction::triggered, this, &MainWindow::copyCell);
    connect(ui->actionPasteCell, &QAction::triggered, this, &MainWindow::pasteCell);
    connect(ui->actionCutCell, &QAction::triggered, this, &MainWindow::cutCell);
    connect(ui->actionClearCell, &QAction::triggered, this, &MainWindow::clearCell);
    connect(
        ui->actionSelectedCellGuidanceReport,
        &QAction::triggered,
        this,
        &MainWindow::showSelectedCellGuidanceReportPrintPreview);
    connect(ui->actionUndo, &QAction::triggered, this, &MainWindow::undoCellEdit);
    connect(ui->actionRedo, &QAction::triggered, this, &MainWindow::redoCellEdit);

    connect(
        ui->actionEditMasterDays,
        &QAction::triggered,
        this,
        [this]()
        {
            editMasterListValues("days", "曜日");
        });
    connect(
        ui->actionEditMasterPeriods,
        &QAction::triggered,
        this,
        [this]()
        {
            editMasterListValues("periods", "時限");
        });
    connect(
        ui->actionEditMasterGrades,
        &QAction::triggered,
        this,
        [this]()
        {
            editMasterListValues("grades", "学年");
        });
    connect(
        ui->actionEditMasterGenders,
        &QAction::triggered,
        this,
        [this]()
        {
            editMasterListValues("genders", "性別");
        });
    connect(
        ui->actionEditMasterSubjects,
        &QAction::triggered,
        this,
        [this]()
        {
            editMasterListValues("subjects", "教科");
        });
    connect(
        ui->actionEditMasterData,
        &QAction::triggered,
        this,
        &MainWindow::showMasterDataDialog);
    connect(
        ui->actionEditScheduleColors,
        &QAction::triggered,
        this,
        &MainWindow::showScheduleColorDialog);
    connect(
        ui->actionSetGuidanceReportDirectory,
        &QAction::triggered,
        this,
        &MainWindow::selectGuidanceReportPdfDirectory);
    connect(
        ui->actionSetSeparatedGuidanceReportDirectory,
        &QAction::triggered,
        this,
        &MainWindow::selectGuidanceReportPdfOutputDirectory);
}


// バックアップ付き読込のエラーを画面に通知する。
bool MainWindow::readDataFile(const QString &path, QByteArray *bytes, bool updateBaseline) const
{
    QString error;
    if (safeStorage.read(path, bytes, &error, updateBaseline)) return true;
    if (QFile::exists(path)) QMessageBox::warning(const_cast<MainWindow *>(this), "読み込みエラー", error);
    return false;
}

// 書込みの完了を確認し、失敗時は元データを保持する。
bool MainWindow::writeDataFile(const QString &path, const QByteArray &bytes)
{
    QString error;
    if (safeStorage.write(path, bytes, &error)) return true;
    QMessageBox::warning(this, "保存エラー", error);
    return false;
}

// 外部ファイルを開いた場合も元の保存先を維持する。
QString MainWindow::currentSchedulePath() const
{
    return activeSchedulePath.isEmpty() ? scheduleFilePath(scheduleMonday) : activeSchedulePath;
}

// 構造変更直前の未保存内容もバックアップへ残す。
bool MainWindow::backupCurrentSchedule()
{
    QString error;
    if (safeStorage.snapshot(currentSchedulePath(), scheduleToJson().toUtf8(), &error)) return true;
    QMessageBox::warning(this, "バックアップエラー", error);
    return false;
}
