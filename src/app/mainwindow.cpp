#include "mainwindow.h"
#include "editidle.h"
#include "editpassword.h"
#include "settingsdialog.h"
#include "ui_mainwindow.h"

#include <QAction>
#include <QApplication>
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
#include "pdfoutputsettings.h"
#include <QPushButton>
#include <QScrollArea>
#include <QScopedValueRollback>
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
MainWindow::MainWindow(const QString &startupScheduleFilePath, QWidget *parent, const QString &localDataRoot)
    : QMainWindow(parent),
      ui(new Ui::MainWindow),
      localData(QCoreApplication::applicationDirPath(), localDataRoot),
      startupScheduleFilePath(startupScheduleFilePath)
{
    ui->setupUi(this);

    setWindowTitle("塾時間割表");
    // resize(1500, 760);

    setupMainTabDiagnostics();
    loadMasterData(true);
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
    setupEditIdle();
}

// メインウィンドウのUIを破棄する
MainWindow::~MainWindow()
{
    qApp->removeEventFilter(this);
    delete ui;
}

// 未反映・未保存の内容を確認して終了可否を決める
void MainWindow::closeEvent(QCloseEvent *event)
{
    // 引き受けた起動要求と内部の読み込みを終えてから、終了時の保存確認に進む。
    if (closingWindow || handlingExternalLaunch || loadingScheduleFile || !pendingLaunchRequests.isEmpty())
    {
        event->ignore();
        emit closeCancelled();
        return;
    }
    QScopedValueRollback<bool> closing(closingWindow, true);

    if ((!guidanceReportPdfSourcePath.isEmpty() && !confirmDiscardGuidanceReportInput()) ||
        !confirmStudentEditorChanges(false) || !confirmTeacherEditorChanges(false) ||
        !confirmSaveScheduleChanges("時間割の保存") ||
        ((heldStudentInput || heldTeacherInput || heldScheduleInput) && !confirmDiscardHeldInput("終了し")))
    {
        event->ignore();
        emit closeCancelled();
        return;
    }

    saveApplicationState();
    closing.commit();
    event->accept();
}

// 保存済みの画面状態とマニュアルのリンクで使う従来の番号を解決する。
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
    openInFileExplorer(dataFilePath("students"), true, "students.json の場所を開けませんでした。");
}

// 講師データファイルの場所をエクスプローラーで開く
void MainWindow::openTeacherDataFileLocation()
{
    openInFileExplorer(dataFilePath("teachers"), true, "teachers.json の場所を開けませんでした。");
}

// マスターJSONを正規化して各設定をメンバーへ読み込む
void MainWindow::loadMasterData(bool initializeLocalSettings)
{
    QJsonObject root = loadMasterJson();
    if (initializeLocalSettings) loadLocalSettings(root);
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
    MaxStudentPerTeacher = qMax(ScheduleCapacity::Minimum, readInt(ScheduleCapacity::Key, ScheduleCapacity::Default));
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
    studentListPrintSettings = StudentListPrint::Settings::fromSettings(root);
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
    applyPdfDirectories(root);
    guidanceReportPdfRemoveSpacesFromAutoInput =
        qBound(0, readInt("guidanceReportPdfRemoveSpacesFromAutoInput", guidanceReportPdfRemoveSpacesFromAutoInput), 1);
    studentSelectionVisibleRowCount =
        qBound(1, readInt("studentSelectionVisibleRowCount", studentSelectionVisibleRowCount), 30);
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
    salaryDefaults = SalarySettings::fromSettings(root, salaryDefaults);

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
    normalizeInt(ScheduleCapacity::Key, MaxStudentPerTeacher, ScheduleCapacity::Minimum, ScheduleCapacity::Maximum);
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
    normalizeInt("guidanceReportPdfRemoveSpacesFromAutoInput", guidanceReportPdfRemoveSpacesFromAutoInput, 0, 1);
    normalizeInt("studentSelectionVisibleRowCount", studentSelectionVisibleRowCount, 1, 30);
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

    SalarySettings::writeSettings(*root, SalarySettings::fromSettings(*root, salaryDefaults));
    root->remove("salaryBusinessPay");
    root->remove("scheduleSelectedCellWhiteText");
}

// マスターデータのJSONオブジェクトを保存する
bool MainWindow::saveMasterJson(const QJsonObject &root)
{
    QJsonObject normalizedRoot = root;
    normalizedRoot.remove("lessonMemoLookbackWeeks");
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
        currentWeek.columns.resize(currentWeek.days.size());

        for (QVector<TeacherColumn> &daySchedule : currentWeek.columns)
        {
            if (daySchedule.isEmpty())
            {
                TeacherColumn emptyColumn;
                daySchedule.append(emptyColumn);
            }

            for (TeacherColumn &teacher : daySchedule)
            {
                teacher.lessons.resize(currentWeek.periods.size());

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

        if (!ui->teacherListView->currentIndex().isValid() && !heldTeacherInput)
        {
            clearTeacherEntry();
        }
    }

    renderTable(!scheduleStructureChanged);

    if (scheduleStructureChanged)
    {
        clearCellEditHistory();
    }

    updateScheduleEditModeUi();
}


// 統合設定ダイアログを表示して変更を一度の確認と保存で反映する
void MainWindow::showSettingsDialog(int initialTab)
{
    QJsonObject root = loadMasterJson();
    if (masterLoadFailed) return;
    normalizeMasterJson(&root);
    QJsonObject shown = withPdfDirectories(root);
    shown[EditIdle::EnabledKey] = EditIdle::enabled(localSettings);
    shown[EditIdle::MinutesKey] = EditIdle::minutes(localSettings);
    for (const char *key : {PdfOutputSettings::OpenAfterExport, PdfOutputSettings::OpenAfterSplit})
        shown[key] = PdfOutputSettings::openAfterSave(localSettings, key);
    shown[PdfOutputSettings::SkipGuidanceReportDiscardConfirmation] =
        localSettings.value(PdfOutputSettings::SkipGuidanceReportDiscardConfirmation).toBool(false);

    SettingsDialog dialog(
        shown,
        currentWeek.days,
        currentWeek.periods,
        !scheduleEditLocked,
        this);
    dialog.setCurrentTab(initialTab);

    loadSchoolList();
    updateSchoolComboBox();
    dialog.setSchoolList(schools);
    // 学校候補は独立したファイルへ保存されるため、その場で学校一覧に反映する。
    connect(&dialog, &SettingsDialog::addSchoolRequested, this, [this, &dialog]()
    {
        if (addSchool(&dialog)) dialog.setSchoolList(schools);
    });
    connect(&dialog, &SettingsDialog::deleteSchoolRequested, this, [this, &dialog](const QString &school)
    {
        if (deleteSchool(school, &dialog)) dialog.setSchoolList(schools);
    });

    if (dialog.exec() != QDialog::Accepted)
    {
        return;
    }

    QJsonObject updatedSettings = dialog.settings();
    QJsonObject updatedLocal;
    if (!splitPdfDirectoryChanges(shown, root, &updatedSettings, &updatedLocal))
    {
        QMessageBox::warning(this, "保存先の設定", "PDFフォルダーは実行フォルダーからの相対パス、またはドライブ名を含む絶対パスで入力してください。");
        return;
    }
    // 端末にだけ保存する項目を共有設定の保存対象から外す。
    for (const char *key : {EditIdle::EnabledKey, EditIdle::MinutesKey,
                            PdfOutputSettings::OpenAfterExport, PdfOutputSettings::OpenAfterSplit,
                            PdfOutputSettings::SkipGuidanceReportDiscardConfirmation})
    {
        const QJsonValue value = updatedSettings.take(key);
        if (value != shown.value(key)) updatedLocal[key] = value;
    }
    normalizeMasterJson(&updatedSettings);

    const QStringList updatedDays = dialog.days();
    const QStringList updatedPeriods = dialog.periods();
    const bool scheduleStructureChanged =
        updatedDays != currentWeek.days ||
        updatedPeriods != currentWeek.periods ||
        updatedSettings.value(ScheduleCapacity::Key)
                .toInt(MaxStudentPerTeacher) != MaxStudentPerTeacher;
    const bool masterListsChanged =
        updatedSettings.value("grades") != root.value("grades") ||
        updatedSettings.value("genders") != root.value("genders") ||
        updatedSettings.value("subjects") != root.value("subjects");
    const bool jsonSettingsChanged = updatedSettings != root;
    const bool localSettingsChanged = updatedLocal != localSettings;
    const bool idleSettingsChanged = EditIdle::enabled(updatedLocal) != EditIdle::enabled(localSettings) ||
        EditIdle::minutes(updatedLocal) != EditIdle::minutes(localSettings);

    if (!scheduleStructureChanged && !jsonSettingsChanged && !localSettingsChanged)
    {
        statusBar()->showMessage("設定に変更はありません", 2000);
        return;
    }

    if (scheduleStructureChanged && !ensureScheduleEditable("時間割の構成変更")) return;

    if (scheduleStructureChanged && !updateCell()) return;

    if (masterListsChanged &&
        ((heldStudentInput && !confirmDiscardHeldInput("設定を反映し")) ||
         !confirmStudentEditorChanges(false) || (!scheduleEditLocked && !confirmTeacherEditorChanges())))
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

    QVector<QVector<TeacherColumn>> migratedSchedule = currentWeek.columns;
    if (scheduleStructureChanged)
    {
        if (!DataIntegrity::validScheduleDays(updatedDays))
        {
            QMessageBox::warning(this, "設定できません", "曜日は月〜日から1つ以上選択してください。");
            return;
        }
        if (updatedDays != currentWeek.days && !DataIntegrity::validScheduleDays(currentWeek.days))
        {
            QMessageBox::warning(this, "設定できません", "現在の曜日と日付の対応を確認できないため、曜日変更を中止しました。元の時間割を保持します。");
            return;
        }
        if (updatedPeriods.isEmpty())
        {
            QMessageBox::warning(this, "設定できません", "時限は1件以上必要です。");
            return;
        }
        const int capacity = updatedSettings.value(ScheduleCapacity::Key).toInt(MaxStudentPerTeacher);
        int removedLessons = 0;
        int removedTeachers = 0;
        for (int d = 0; d < currentWeek.columns.size(); ++d)
            for (const TeacherColumn &teacher : currentWeek.columns.at(d))
            {
                if (!updatedDays.contains(currentWeek.days.value(d)) && !teacher.teacherName.isEmpty()) ++removedTeachers;
                for (int p = 0; p < teacher.lessons.size(); ++p)
                    for (int i = 0; i < teacher.lessons[p].size(); ++i)
                        if ((!updatedDays.contains(currentWeek.days.value(d)) || !updatedPeriods.contains(currentWeek.periods.value(p)) || i >= capacity) &&
                            !lessonDataIsEmpty(teacher.lessons[p][i])) ++removedLessons;
            }
        if ((removedLessons > 0 || removedTeachers > 0) && QMessageBox::question(this, "授業データの削除確認",
                QString("構成変更により授業 %1 件、曜日から講師名 %2 件が削除されます。\n変更前の内容をバックアップして続けますか？")
                    .arg(removedLessons).arg(removedTeachers), QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes) return;
        if (!backupCurrentSchedule()) return;
        migratedSchedule.clear();
        for (int d = 0; d < updatedDays.size(); ++d)
        {
            const int oldDayIndex = currentWeek.days.indexOf(updatedDays[d]);
            // 列位置ではなく曜日名で照合し、途中の曜日を外しても授業の日付を保つ。
            QVector<TeacherColumn> columns = oldDayIndex >= 0 && oldDayIndex < currentWeek.columns.size()
                ? currentWeek.columns.at(oldDayIndex) : QVector<TeacherColumn>{TeacherColumn()};
            for (TeacherColumn &teacher : columns)
            {
                const auto oldLessons = teacher.lessons;
                teacher.lessons.clear();
                for (const QString &period : updatedPeriods)
                {
                    const int oldIndex = currentWeek.periods.indexOf(period);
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

    const bool localSaved = !localSettingsChanged || saveLocalSettings(updatedLocal);
    if (localSaved && idleSettingsChanged) resetEditIdleTimer();
    if (!jsonSettingsChanged && !scheduleStructureChanged)
    {
        if (localSaved)
        {
            applyPdfDirectories(root);
            statusBar()->showMessage("端末設定を保存しました", 2000);
        }
        return;
    }

    const auto sentEntriesBefore = scheduleStructureChanged ? sentStudentScheduleEntries() : QVector<LessonRecord>();
    currentWeek.columns = migratedSchedule;
    currentWeek.days = updatedDays;
    currentWeek.periods = updatedPeriods;
    if (scheduleStructureChanged) clearChangedStudentSchedules(sentEntriesBefore);
    refreshAfterMasterDataChanged(
        scheduleStructureChanged,
        masterListsChanged);
    applyManualStyle();
    statusBar()->showMessage(localSaved ? "設定を保存しました" : "共有設定を反映しました。端末設定は保存できませんでした", 3000);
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
    connect(ui->actionOpenLocalData, &QAction::triggered, this, &MainWindow::openLocalDataDirectory);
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

    connect(ui->actionSettings, &QAction::triggered, this, [this]() { showSettingsDialog(); });
    connect(ui->actionEditScheduleColors, &QAction::triggered, this,
        [this]() { showSettingsDialog(SettingsDialog::ScheduleTab); });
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
bool MainWindow::writeDataFile(const QString &path, const QByteArray &bytes, bool requireNew)
{
    QString error;
    if (safeStorage.write(path, bytes, &error, requireNew)) return true;
    QMessageBox::warning(this, "保存エラー", error);
    return false;
}

// 外部ファイルを開いた場合も元の保存先を維持する。
QString MainWindow::currentSchedulePath() const
{
    return activeSchedulePath.isEmpty() ? scheduleFilePath(currentWeek.monday) : activeSchedulePath;
}

// 構造変更直前の未保存内容もバックアップへ残す。
bool MainWindow::backupCurrentSchedule()
{
    QString error;
    if (safeStorage.snapshot(currentSchedulePath(), scheduleToJson().toUtf8(), &error)) return true;
    QMessageBox::warning(this, "バックアップエラー", error);
    return false;
}
