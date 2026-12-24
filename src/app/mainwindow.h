#ifndef MAINWINDOW_H
#define MAINWINDOW_H

#include "manualdocument.h"
#include "dataIntegrity.h"
#include "editorSaveResult.h"
#include "localdata.h"
#include "../schedule/scheduleWeek.h"
#include "studentListPrint.h"
#include "guidanceReportPrint.h"
#include "salaryCalculation.h"
#include "salarySettings.h"
#include "scheduleCapacity.h"
#include <QCoreApplication>

#include <QDate>
#include <QMainWindow>
#include <QPointer>
#include <QQueue>
#include <functional>
#include <optional>
#include <QObject>
#include <QPersistentModelIndex>
#include <QString>
#include <QStringList>
#include <QVector>

class QComboBox;
class QCloseEvent;
class QColor;
class QEvent;
class QJsonObject;
class QPainter;
class QPdfDocument;
class QPrintPreviewDialog;
class QPrinter;
class QRectF;
class QStandardItemModel;
class QTextEdit;
class QTimer;
class QWidget;

QT_BEGIN_NAMESPACE
namespace Ui
{
    class MainWindow;
}
QT_END_NAMESPACE

struct TeacherScheduleBlock
{
    QDate date;
    QString day;
    QString period;
    int teacherIndex = -1;
    int periodIndex = -1;
    QVector<LessonRecord> entries;
};

// 座標は各スナップショットの表内でのみ使用する（行、列の順）。
using ScheduleCell = QPair<int, int>;
using ScheduleCells = QVector<ScheduleCell>;

struct ScheduleSnapshot
{
    QStringList days, periods;
    decltype(ScheduleWeek::columns) columns;

    explicit ScheduleSnapshot(const ScheduleWeek &week)
        : days(week.days), periods(week.periods), columns(week.columns) {}

    bool matches(const ScheduleWeek &week) const
    {
        return days == week.days && periods == week.periods && columns == week.columns;
    }
};

struct ScheduleHistoryEntry
{
    ScheduleSnapshot state;
    ScheduleCells before, after;
    bool structural = false;
};

struct PendingScheduleCut
{
    QString token;
    ScheduleCells cells;
    QMap<StudentSchedule::Student, QStringList> notices;
};

struct StudentSubjectData
{
    QString subjectName;
    QStringList materials;
    QString lessonMemo; // この生徒・教科の授業で共通して使う指示
};

struct StudentData
{
    QString Name;
    int Grade;
    int gender;
    QString memo;
    QVector<StudentSubjectData> subjects;
    QString school;
};

struct GradeStudents
{
    QString Grade;
    QVector<StudentData> students;
};

struct TeacherData
{
    QString name;
    QString memo;
    int oneOnTwoRate = 0;
    int oneOnOneRate = 0;
    int transportPay = 0;
    int highSchoolAllowance = 0;
};

struct GuidanceReportPdfEntry
{
    QString studentName;
    QString subject;
};

struct GuidanceReportPdfPageEntry
{
    QString studentName;
    QString subject;
    int autoInputIndex = -1;
    bool assigned = false;
};

class MainWindow : public QMainWindow
{
    Q_OBJECT

protected:
    bool eventFilter(QObject *object, QEvent *event) override; // 入力欄や一覧のキー操作を共通処理するイベントフィルター
    void closeEvent(QCloseEvent *event) override; // 終了時に未保存の時間割を確認して保存する

public:
    explicit MainWindow(QWidget *parent = nullptr); // メイン画面を生成して各タブを初期化する
    explicit MainWindow(const QString &startupScheduleFilePath, QWidget *parent = nullptr, const QString &localDataRoot = {});
    ~MainWindow() override; // UIリソースを解放する
    static constexpr int MaxPendingLaunchRequests = 32;
    bool enqueueExternalLaunch(const QString &filePath);

signals:
    void closeCancelled(); // 保存確認などでウィンドウを閉じられなかったことを通知する

private:
    friend struct EditModeTest;
    friend struct ReportOutputTest;
    friend struct LocalLaunchTest;
    friend struct ScheduleOperationsTest;

    using EditorSaveResult = EditorSave::Result;

    Ui::MainWindow *ui;
    QQueue<QString> pendingLaunchRequests;
    bool handlingExternalLaunch = false;
    bool loadingScheduleFile = false;
    bool closingWindow = false;
    void processExternalLaunch();
    LocalData localData;
    QJsonObject localSettings;
    bool applicationStateReadable = true;
    bool localSettingsReadable = true;
    bool tabDiagnosticsEnabled = false;
    QString previousMainTab;

    ScheduleWeek currentWeek{{}, {"月", "火", "水", "木", "金", "土"}, {"1限目", "2限目", "3限目"}, {}, {}};
    // 表示中の曜日・時限と授業・送信状態を一組で持つ。

    // master data
    QStringList grades = {"小1", "小2", "小3", "小4", "小5", "小6", "中1", "中2", "中3", "高1", "高2", "高3", "既卒"};
    QStringList genders = {"男性", "女性", "その他"};
    QStringList subjects = {"英語", "数学", "算数", "国語", "理科", "社会"};

    QStringList schools;

    QVector<GradeStudents> allStudents;
    QVector<TeacherData> teachers;


    QVector<ScheduleHistoryEntry> history;
    qsizetype historyIndex = -1;
    PendingScheduleCut pendingCut;
    ScheduleCells selection;
    ScheduleCell anchor{-1, -1};
    ScheduleCell dragStart{-1, -1};
    ScheduleCell selectionCursor{-1, -1};
    bool rejectedPress = false;
    bool editingRange = false;
    int clipboardCount = 0;
    void commitSchedule(const ScheduleWeek &candidate, const ScheduleCells &before, const ScheduleCells &after,
                        bool structural = false, bool replaceWeek = false);
    void applySnapshot(const ScheduleSnapshot &state, const ScheduleCells &cells, bool structural, bool replaceWeek);
    void moveHistory(int delta);
    void refreshScheduleCells(const ScheduleCells &cells);
    void selectSchedule(ScheduleCells cells, ScheduleCell current, bool reload = true);
    bool changeSelection(ScheduleCells cells, ScheduleCell current, bool extend = false);
    void loadScheduleEditor();
    bool scheduleInput(QObject *object, QEvent *event);
    enum class CellOperation { Copy, Cut, Paste, Clear };
    void editSelection(CellOperation operation);
    void refreshClipboard();
    int periodCapacity(const QVector<LessonData> &lessons) const;
    void removeColumn(int column);
    void renameColumn(int column, const QString &name);
    void copyScheduleFrom(const QString &fileName);
    const LessonData &lessonAt(const ScheduleWeek &week, ScheduleCell cell) const;
    LessonData &mutableLesson(ScheduleWeek &week, ScheduleCell cell) const;

    QDate startupScheduleMonday;
    QString startupScheduleFilePath;

    int MaxStudentPerTeacher = ScheduleCapacity::Default;
    float scrollSpeed = 0.01f;
    int cellSectionSize = 115;
    int scheduleDisplayFontPointSize = 12;
    int scheduleDisplayHeaderFontPointSize = 10;
    int scheduleDisplayCellHeight = 0;
    int scheduleDisplayHeaderHeight = 44;
    int scheduleDisplayTimeHeaderWidth = 64;
    QString scheduleOddRowColor = "#f4f4f4";
    QString scheduleEmptyCellColor = "#4a4a4a";
    QString scheduleOddRowEmptyCellColor = "#3f3f3f";
    QString scheduleOverCapacityCellColor = "#ff6b6b";
    QString scheduleSelectedCellColor = "#1e3a8a";
    QString scheduleSameStudentCellColor = "#FFC0CB";
    QString scheduleSelectedCellTextColor = "#ffffff";
    QString scheduleTextColor = "#000000";
    QString scheduleOddRowTextColor = "#000000";
    QString scheduleVerticalLineColor = "#7d7d7d";
    int scheduleVerticalLineWidth = 1;
    QString scheduleHorizontalLineColor = "#7d7d7d";
    int scheduleHorizontalLineWidth = 1;
    QString scheduleVerticalSectionLineColor = "#373737";
    int scheduleVerticalSectionLineWidth = 2;
    QString scheduleHorizontalSectionLineColor = "#373737";
    int scheduleHorizontalSectionLineWidth = 2;

    int schedulePrintDarknessPercent = 115;
    int schedulePrintLineWidthPercent = 100;
    int schedulePrintSizePercent = 96;
    int schedulePrintFontPointSize = 9;
    int schedulePrintHeaderFontPointSize = 11;
    int schedulePrintTimeColumnPadding = 100;
    int schedulePrintDayHeaderHeight = 100;
    int schedulePrintTeacherHeaderHeight = 100;
    int schedulePrintAutoShrinkText = 0;
    StudentListPrint::Settings studentListPrintSettings;

    int studentHonorificEnabled = 1;
    StudentSchedule::TextTemplate studentScheduleTemplate;
    QString studentScheduleSurnameColor = "#FFC0CB";
    QString studentHonorificDefaultSuffix = "さん";
    QString studentHonorificSpecialGender = "男性";
    QString studentHonorificSpecialSuffix = "くん";
    int teacherScheduleBlocksPerPage = 5;
    int teacherScheduleOneLessonPerLine = 1;
    int teacherScheduleFontPointSize = 9;
    int teacherScheduleIncludeEmptyStudentSlots = 1;
    int teacherScheduleIncludeEmptySlots = 0;
    QString schedulePdfOutputDir = "schedulePDF";
    QString guidanceReportPdfDir = "C:/SCAN";
    QString guidanceReportPdfOutputDir = "C:/SCAN/分割後";
    int guidanceReportPdfRemoveSpacesFromAutoInput = 1;
    int studentSelectionVisibleRowCount = 10;
    int scheduleEditConfirmOnUnlock = 1;
    int scheduleEditLockedOnStartup = 1;
    int scheduleEditPassword = 0;
    int scheduleEditConfirmOnHistoryClear = 1;
    
    int guidanceReportTitleFontPointSize = 15;
    int guidanceReportInfoFontPointSize = 18;
    int guidanceReportOuterLineWidth = 3;
    int guidanceReportLineWidth = 1;
    int guidanceReportGridLineWidth = 1;
    int guidanceReportBoldFontPointSize = 9;
    int guidanceReportTextFontPointSize = 9;
    QString guidanceReportTitleColor = "#000000";
    QString guidanceReportInfoColor = "#000000";
    QString guidanceReportOuterLineColor = "#000000";
    QString guidanceReportLineColor = "#000000";
    QString guidanceReportGridLineColor = "#cdcdcd";
    QString guidanceReportBoldTextColor = "#000000";
    QString guidanceReportTextColor = "#000000";

    TeacherPay::Rates salaryDefaults = SalarySettings::Defaults;

    // General
    QString dataFilePath(QString data); // dataフォルダ内のJSONファイルパスを作る
    void openStudentDataFileLocation(); // students.jsonを選択した状態でdataフォルダを開く
    void openTeacherDataFileLocation(); // teachers.jsonを選択した状態でdataフォルダを開く
    void loadMasterData(bool initializeLocalSettings = false); // マスターデータと各種設定を読み込む
    void showSettingsDialog(int initialTab = 0); // 統合設定ダイアログを表示する
    QJsonObject loadMasterJson(); // master.jsonを読み込んでJSONオブジェクトで返す
    QStringList masterListDefaultValues(const QString &key) const; // マスター項目の初期値一覧を返す
    void normalizeMasterJson(QJsonObject *root) const; // master.jsonの不足値や不正値を補正する
    bool saveMasterJson(const QJsonObject &root); // マスターデータをmaster.jsonへ保存する
    void refreshAfterMasterDataChanged(bool scheduleStructureChanged, bool masterListsChanged); // 設定変更後に必要な画面と時間割構造だけを更新する
    void setupActions(); // メニューと全タブ共通のボタンを接続する
    void updateEditModeUi(); // 共通ボタンと各タブにモードを反映する
    void loadApplicationState(); // 前回終了時の週やウィンドウ状態を復元する
    bool saveApplicationState(); // 現在の週やウィンドウ状態を保存する
    bool saveLocalData(const QString &name, const QJsonObject &object, bool notify = true);
    void loadLocalSettings(const QJsonObject &legacyMaster);
    bool saveLocalSettings(const QJsonObject &settings, bool notify = true);
    void applyPdfDirectories(const QJsonObject &master);
    QJsonObject withPdfDirectories(QJsonObject master) const;
    bool splitPdfDirectoryChanges(const QJsonObject &shown, const QJsonObject &original,
                                  QJsonObject *shared, QJsonObject *local) const;
    QString resolvedPdfDirectory(const QString &path) const;
    bool setLocalPdfDirectory(const QString &key, const QString &directory);
    QString lastDialogDirectory(const QString &key, const QString &fallback) const;
    void rememberDialogDirectory(const QString &key, const QString &filePath);
    void openLocalDataDirectory();
    void setupMainTabDiagnostics();
    void activateMainTab(QWidget *tab, const char *reason);
    void logTabEvent(const QString &event) const;
    void selectGuidanceReportPdfDirectory(); // 分割前の指導報告書PDFを検索するフォルダを選択して保存する
    void selectGuidanceReportPdfOutputDirectory(); // 分割後の指導報告書PDFを保存するフォルダを選択して保存する

    // manual Tab
    QVector<ManualPage> manualPages;
    QJsonObject manualStyleSettings;
    int manualRenderedPage = -1;
    void setupManualTab(); // マニュアルの読み込みと画面操作を接続する
    void loadManual(); // 内蔵マニュアルを読み込み、目次を作る
    void filterManualPages(); // メモリ上の本文を検索して目次を絞り込む
    void showManualPage(); // 選択されたページだけを描画する
    void applyManualStyle(); // 保存済み設定を表示中のマニュアルへ反映する

    // schedule Tab
    int selectedRow = -1;
    int selectedColumn = -1;
    QPersistentModelIndex scheduleReclickedCell;
    QTimer *scheduleDeselectTimer = nullptr;
    // 選択済みセルへの単クリックとダブルクリックを区別する。
    // int loadedStudentListRow = -1;
    QTimer *studentDeselectTimer = nullptr;
    // 再クリックによる選択解除をダブルクリックの判定後まで待つ。
    int loadedStudentGradeIndex = -1;
    int loadedStudentIndex = -1;
    QString loadedStudentGrade;
    StudentData loadedStudent{};
    bool heldStudentInput = false;
    bool switchingHeldStudent = false;
    std::optional<QString> heldStudentSubjects;
    std::optional<QString> heldStudentMemo;
    int loadedTeacherListRow = -1;
    TeacherData loadedTeacher{};
    bool heldTeacherInput = false;
    bool switchingHeldTeacher = false;
    bool isLoadingCell = false;
    bool scheduleEditorDirty = false;
    bool heldScheduleInput = false;
    bool invalidatedScheduleDraft = false;
    bool switchingScheduleCell = false;
    struct LessonMemoTarget
    {
        QString grade;
        QString name;
        QString subject;
    };
    LessonMemoTarget lessonMemoTarget; // コンボボックスの変更前に、入力中のメモを保存する対象
    QString displayedLessonMemo; // 表示直後の入力欄の文字列
    bool savingLessonMemo = false;
    bool scheduleEditLocked = true;
    bool changingEditMode = false;
    QTimer *editIdleTimer = nullptr;
    qint64 editIdleLastActivity = 0;
    QPointer<QObject> editIdleImeEditor;
    Qt::MouseButtons editIdlePressedButtons = Qt::NoButton;

    QString scheduleBaseline; // 読み込んだ週または最後に保存した週の、画面と同じ形式の内容
    QString activeSchedulePath;
    bool lastScheduleLoadCreated = false;
    mutable SafeStorage safeStorage{QCoreApplication::applicationDirPath()};
    bool masterLoadFailed = false;
    bool readDataFile(const QString &path, QByteArray *bytes, bool updateBaseline = true) const; // バックアップと検証を行って読み込む
    bool writeDataFile(const QString &path, const QByteArray &bytes, bool requireNew = false); // 安全に保存し失敗理由を通知する
    QString currentSchedulePath() const; // 開いている時間割の保存先を返す
    bool validateSalarySources(const QString &teacherName, const QDate &month) const; // 給与集計前に破損週と不完全授業を検出する
    void openInFileExplorer(const QString &path, bool selectFile, const QString &failureMessage);
    bool showPdfOutputLocation(const QStringList &savedPaths, const QString &message, const char *settingKey);
    void execPrintPreview(QPrintPreviewDialog &preview, const std::function<void(QPrinter *)> &render);
    bool renderPdfToFile(QPrinter *printer, const QString &filePath, const std::function<bool(QPrinter *)> &render);
    bool finishPdfExport(const QString &temporaryPath, const QString &filePath, QPrinter *printer); // PDFを検証・退避して保存する
    bool backupCurrentSchedule(); // 未保存の時間割を構造変更前に退避する
    QDate studentScheduleRangeStartDate; // 期間指定出力で確定した開始日をアプリ終了まで保持する
    QDate studentScheduleRangeEndDate; // 期間指定出力で確定した終了日をアプリ終了まで保持する
    QDate studentScheduleListMonday;
    QString studentScheduleListPath;
    bool updatingStudentScheduleSelection = false;

    void setupScheduleTab(); // schedule tabの初期表示とデータ読み込みを行う
    void scheduleTabConnects(); // schedule tabのボタンや選択変更を接続する
    void setupEditIdle();
    void resetEditIdleTimer();
    void trackEditIdleEvent(QObject *object, QEvent *event);
    void checkEditIdle(qint64 now);
    void toggleScheduleEditMode(); // 閲覧モードと編集モードを切り替える
    bool enterViewMode(); // 手動と自動で同じ保存処理を通って閲覧モードへ切り替える
    void requestEditMode(); // 設定された確認または認証を経て編集モードへ切り替える
    bool confirmDiscardHeldInput(const QString &operation);
    void updateScheduleEditModeUi(); // 編集ロック状態を時間割タブの表示へ反映する
    void updateScheduleCellActions(); // 選択状態に合わせてセル編集欄と操作の有効状態を更新する
    bool ensureEditMode(const QString &operationName); // 閲覧モードなら案内し、切り替え後も元の操作を止める
    bool ensureScheduleEditable(const QString &operationName); // 編集モードと時間割の読み込み状態を確認する
    void saveScheduleFromUi(); // 編集モードを確認して時間割を保存する

    void renderTable(bool preserveSelection = false); // 時間割テーブル全体を再描画する

    void addTeacherColumn(); // 選択中の曜日に講師列を追加する
    void removeTeacherColumn(); // 選択中の講師列を削除する
    void renameTeacherColumn(); // 選択中の講師列の講師名を変更する

    bool isValidCellIndex(int row, int column); //schedule tabで使う、表示用のインデックスの正当性チェック

    void loadCell(int row, int column); // 選択セルの内容を編集欄へ読み込む
    void updateSameStudentHighlight(); // 選択中の生徒の授業セルを再計算する
    bool updateCell(); // 共通メモを保存し、残りの編集内容を選択セルへ反映する
    LessonData scheduleLessonFromEditor() const;
    const LessonData &selectedScheduleLesson() const; // 有効なセルを選択している場合だけ参照する
    EditorSaveResult applyScheduleEditor(bool validateInput = false);
    void refreshLessonMemo(); // 現在の学年・生徒・教科に合わせて授業メモ欄を更新する
    bool saveLessonMemo(); // 切り替え前の対象に入力中の授業メモを保存する
    void renderCell(int row, int column); // 指定セルの表示文字と背景色を更新する
    void clearCell(); // 選択セルの授業データを空にする
    void renderEntry(); // 選択セルの授業データを編集欄へ表示する

    void copyCell(); // 選択セルの授業データをクリップボードへコピーする
    void pasteCell(); // クリップボードの授業データを選択セルへ貼り付ける
    void cutCell(); // 選択セルの授業データを切り取る

    void updateScheduleGradeComboBox(const QString &currentGrade); // 登録済みの学年と、時間割側の現在の学年を表示する
    void updateStudentComboBox(QComboBox *comboBox, const QString &grade, bool preserveMissingCurrent = false); // 学年に応じた生徒候補を更新する
    void updateSubjectComboBoxForStudent(QComboBox *comboBox, const QString &grade, const QString &studentName, bool preserveMissingCurrent = false); // 生徒に登録された教科候補を更新する
    void refreshScheduleStudentChoices(); // 生徒データの変更後に時間割の選択肢とメモを更新する
    void updateTeacherComboBox(QComboBox *comboBox); // 講師候補のコンボボックスを更新する

    bool saveScheduleToFile(); // 現在の時間割を週別ファイルへ保存する
    bool writeScheduleToFile(); // セルの入力欄を変更せず、現在の時間割を保存する
    void loadScheduleButton(); // 読み込みボタンから指定週の時間割を読み込む

    void showLastWeek(); // 表示週を前週へ切り替える
    void showThisWeek(); // 表示週を今週へ切り替える
    void showNextWeek(); // 表示週を翌週へ切り替える
    void copyCurrentWeekToNextWeek(); // 現在表示中の週を来週としてコピー保存する
    void copySelectedWeekToCurrentWeek(); // 選択した週の内容を現在の週へコピーする

    // schedule data
    void initializeTeacherLessons(TeacherColumn &teacher); // 講師列の授業枠を現在の時限数と最大人数で初期化する
    void normalizeTeacherLessonMaxStudents(TeacherColumn &teacher); // 授業枠の最大人数設定を有効範囲に補正する
    void initializeTable(); // 空の時間割データを曜日ごとに作成する

    int tableRowCount() const; // 時間割テーブルの表示行数を返す
    int periodIndexFromTableRow(int tableRow) const; // 表示行から時限インデックスを求める
    int studentIndexFromTableRow(int tableRow) const; // 表示行から生徒枠インデックスを求める
    int tableRowOf(int periodIndex, int studentIndex) const; // 時限と生徒枠から表示行を求める
    int lessonMaxStudentsAt(int dayIndex, int teacherIndex, int periodIndex) const; // 指定コマの表示上の最大生徒枠数を返す

    int firstColumnOfDay(int dayIndex) const; // 曜日の先頭表示列を返す
    int columnCountOfDay(int dayIndex) const; // 指定曜日の講師列数を返す
    int dayIndexFromColumn(int column) const; // 表示列から曜日インデックスを求める
    int teacherIndexFromColumn(int column) const; // 表示列から講師インデックスを求める

    QString cellTextFromData(const LessonData &lesson) const; // 授業データからセル表示用テキストを作る
    QVector<LessonRecord> scheduleEntries() const; // 現在の時間割から空でない授業一覧を作る


    // schedule storage
    std::optional<ScheduleWeek> scheduleWeekFor(const QDate &monday) const; // 画面を切り替えず指定週のデータを取得する

    QString scheduleToJson() const; // 現在の時間割全体を保存用JSONへ変換する
    void applyLoadedSchedule(ScheduleWeek loaded, const QString &path); // 読み込んだ週と送信状態をまとめて適用する

    void loadLatestSchedule(); // 起動時に前回または今週の時間割を読み込む
    bool createNewScheduleAfterFailedLoad(const QString &filePath, const QDate &targetMonday); // 読み込めない時間割を退避して同じ週を新規表示する
    bool loadScheduleFromFile(const QDate &monday); // 指定週の時間割を画面へ読み込む
    bool loadScheduleFromFilePath(const QString &filePath); // 指定パスの時間割ファイルを画面へ読み込む
    bool confirmScheduleFileLoad();
    bool openScheduleFile(const QString &filePath);

    void switchScheduleWeek(const QDate &date); // 指定日の週へ時間割を切り替える

    QDate mondayOf(const QDate &date) const; // 指定日を含む週の月曜日を返す
    QString schedulesDirPath() const; // 時間割ファイル保存フォルダのパスを返す
    QString scheduleFilePath(const QDate &monday) const; // 指定週の時間割ファイルパスを作る

    void setupStudentScheduleTab(); // 生徒予定出力タブを初期化する
    void renderStudentScheduleList(); // 表示中の週と在籍生徒を一覧へ反映する
    void updateStudentScheduleSelectionUi(); // 選択に応じて操作ボタンと名字の強調を更新する
    void toggleSelectedStudentSchedulesSent(); // 選択した生徒の送信状態を切り替える
    QVector<LessonRecord> sentStudentScheduleEntries() const; // 送信済み生徒がいるときだけ変更前の授業一覧を取得する
    void clearChangedStudentSchedules(const QVector<LessonRecord> &before); // 通知内容が変わった生徒を未送信に戻す
    QWidget *legacyMainTab(int index) const; // 従来のタブ番号を保存状態とマニュアル用に解決する

    // undo
    void undoCellEdit(); // セル編集を1つ元に戻す
    void redoCellEdit(); // 元に戻したセル編集をやり直す

    bool setLessonAtCell(int row, int column, const LessonData &lesson); // 指定セルへ授業データを直接設定する


    void clearCellEditHistory(); // undoとredoの履歴を消す
    bool confirmClearCellEditHistory(const QString &operationName, int warningEnabled = -1); // 設定に応じて履歴が消える操作の確認を取る
    void updateUndoRedoButtons(); // undoとredoボタンの有効状態を更新する

    bool scheduleMatchesSavedFile(); // 現在の時間割が保存済みファイルと一致するか確認する
    bool confirmSaveScheduleChanges(const QString &operationName); // 未保存の時間割を保存するか確認する

    // student Tab
    void setupStudentTab(); // student tabの初期表示と接続を行う
    void renderStudentList(); // 生徒一覧を再描画する
    void sortStudentList(QVector<GradeStudents> &students) const; // 設定の学年順と氏名順に揃える
    void populateStudentList(QStandardItemModel &model) const; // 共通の学年順と氏名で生徒一覧を作る
    void loadStudent(int index); // 生徒一覧の指定行を編集欄へ読み込む
    void restoreStudentSelection();
    void renderStudentEntry(); // 選択中の生徒を編集欄へ再表示する
    void clearStudentEntry(); // 生徒編集欄を空に戻す
    void updateStudentEditorUi(); // モードと編集対象に合わせて入力欄と保存ボタンを更新する
    void restoreStudentEditor(); // 未反映の入力を読み込み時の内容へ戻す
    void removeStudent(); // 選択中の生徒を削除する
    StudentData studentFromEditor() const; // 生徒編集欄の内容をデータへ変換する
    bool studentEditorHasChanges() const; // 選択中の生徒を読み込んだ時点から編集欄が変わったか確認する
    bool confirmStudentEditorChanges(bool includeHeldInput = true);
    void holdStudentInput();
    bool resumeStudentInput();
    EditorSaveResult saveStudentFromEditor(bool forViewMode = false);
    void saveStudent(); // 生徒編集欄の内容を追加または更新する
    void loadStudent(); // 生徒データファイルを読み込む
    bool saveStudentsToFile(const QVector<GradeStudents> &allStudents); // 生徒データをファイルへ保存する
    const StudentSubjectData *studentSubjectFor(const QString &grade, const QString &studentName, const QString &subjectName) const; // 生徒に登録された最初の同名教科を参照する
    bool saveStudentSubjectLessonMemo(const QString &grade, const QString &studentName, const QString &subjectName, const QString &memo); // ファイル保存が成功したときだけ教科別メモを更新する
    QStringList subjectNamesForStudent(const QString &grade, const QString &studentName) const; // 生徒に登録された教科名一覧を返す
    QStringList materialNamesForStudentSubject(const QString &grade, const QString &studentName, const QString &subjectName) const; // 生徒と教科に登録された教材名一覧を返す
    void copySelectedStudentScheduleToClipboard(); // 生徒一覧で選択中の生徒予定表をコピーする

    void updateSchoolComboBox(); // 学校名コンボボックスを最新の一覧で更新する
    bool addSchool(QWidget *parent); // 入力した学校を選択候補に追加する
    bool deleteSchool(const QString &school, QWidget *parent); // 選択した学校を候補から削除する
    bool saveSchoolList(); // 学校一覧をファイルへ保存する
    void loadSchoolList(); // 学校一覧をファイルから読み込む

    // teacher Tab
    void setupTeacherTab(); // teacher tabの初期表示と接続を行う
    void renderTeacherList(); // 講師一覧を再描画する
    void loadTeacher(int index); // 講師一覧の指定行を編集欄へ読み込む
    void restoreTeacherSelection();
    void renderTeacherEntry(); // 選択中の講師を編集欄へ再表示する
    void clearTeacherEntry(); // 講師編集欄を初期値へ戻す
    void updateTeacherEditorUi(); // モードに合わせて講師編集欄の有効状態と金額表示を更新する
    void removeTeacher(); // 選択中の講師を削除する
    TeacherData teacherFromEditor() const; // 講師編集欄の内容をデータへ変換する
    bool teacherEditorHasChanges() const; // 講師を読み込んだ時点から編集欄が変わったか確認する
    bool confirmTeacherEditorChanges(bool includeHeldInput = true);
    EditorSaveResult saveTeacherFromEditorForRow(int row, bool forViewMode = false);
    void saveTeacher(); // 講師編集欄の内容を追加または更新する
    void loadTeacher(); // 講師データファイルを読み込む
    bool saveTeachersToFile(); // 講師データをファイルへ保存する
    void copySelectedTeacherScheduleToClipboard(); // 講師一覧で選択中の講師予定表をコピーする

    // guidance report PDF Tab
    QPdfDocument *guidanceReportPdfDocument = nullptr;
    QVector<GuidanceReportPdfEntry> guidanceReportPdfAutoInputEntries;
    QVector<GuidanceReportPdfPageEntry> guidanceReportPdfEntries;
    int guidanceReportPdfAutoInputIndex = -1;
    int guidanceReportPdfCurrentPage = -1;
    QString guidanceReportPdfSourcePath;
    QDate guidanceReportInputDate;
    QString guidanceReportInputTeacher;
    bool confirmDiscardGuidanceReportInput(); // PDFの名前・教科を捨てる前に確認する

    void setupGuidanceReportPdfTab(); // 指導報告書PDFタブを初期化して操作を接続する
    void closeGuidanceReportPdf(); // PDFビューから開いたPDFを切り離してファイルハンドルを解放する
    void recreateGuidanceReportPdfDocument(); // PDFビューの文書を作り直して元PDFのファイルハンドルを解放する
    void activateGuidanceReportPdfTab(); // 指導報告書PDFタブを開いた時に時間割と教師一覧を最新化する
    void refreshGuidanceReportTeacherList(); // 選択日の授業がある講師だけを一覧へ表示する
    QVector<LessonRecord> guidanceReportLessonsForDate(const QDate &date) const; // 指定日の授業をメモリまたは週ファイルから取得する
    QString normalizeGuidanceReportPdfAutoInputText(const QString &text) const; // 設定に従ってPDF自動入力文字列から半角・全角空白を除く
    void showGuidanceReportPdfAutoInputEntry(); // 現在位置の自動入力候補を名前・教科欄へ表示する
    void updateGuidanceReportPdfAutoInputControls(); // 自動入力候補の位置表示と前後ボタンを更新する
    void showPreviousGuidanceReportPdfAutoInputEntry(); // PDFページを変えずに前の自動入力候補を表示する
    void showNextGuidanceReportPdfAutoInputEntry(); // PDFページを変えずに次の自動入力候補を表示する
    void loadGuidanceReportEntriesForSelectedTeacher(); // 選択講師の授業から敬称付き生徒名と教科の一覧を作る
    void loadLatestGuidanceReportPdf(); // 設定フォルダ内で更新日時が最新のPDFを読み込む
    void selectGuidanceReportPdf(); // ファイル選択ダイアログからPDFを読み込む
    void loadGuidanceReportPdfFile(const QString &filePath); // PDFを読み込んで先頭ページを表示する
    void showGuidanceReportPdfPage(int pageIndex); // 指定ページを表示して対応する名前と教科を入力欄へ反映する
    void saveGuidanceReportPdfEditor(); // 現在ページの名前と教科を一覧へ反映する
    void showPreviousGuidanceReportPdfPage(); // 編集内容を保持して前ページへ移動する
    void advanceGuidanceReportPdfPage(); // 入力を確認して次ページへ進み、最終ページなら分割する
    QStringList splitAndRenameGuidanceReportPdf(); // 全ページの保存に成功した場合に出力パスを返す
    QString uniqueGuidanceReportPdfPath(const QString &baseName) const; // 同名PDFを避ける連番付き保存先を返す
    QString sanitizeGuidanceReportPdfFileName(const QString &fileName) const; // Windowsで使えないファイル名文字を下線へ置換する
    void resetGuidanceReportPdfWork(); // 完了後に教師選択、入力欄、PDF作業状態を初期化する

    // export Tab
    void setupExportTab(); // export tabのボタンと出力処理を接続する
    void showSchedulePrintPreview(); // 時間割表の印刷プレビューを表示する
    void showStudentListPrintPreview(); // 登録済みの生徒一覧をプレビューし、印刷する
    void exportSchedulePdf(); // 時間割表をPDFファイルへ出力する
    void showTeacherDailyPrintPreview(); // 講師向け授業一覧の印刷プレビューを表示する
    void showSalaryStatementPrintPreview(); // 給与支払明細書の印刷プレビューを表示する
    void exportSalaryStatementPdf(); // 給与支払明細書をPDFファイルへ出力する
    void showGuidanceReportPrintPreview(); // 指導報告書の印刷プレビューを表示する
    void showSelectedCellGuidanceReportPrintPreview(); // 選択セルの内容で指導報告書を表示する
    void showCellMenu(const QPoint &position);
    void showTeacherMenu(int column, const QPoint &position);
    int personRow(const QString &name, const QString &grade = {}) const;
    void showPerson(const QString &name, const QString &grade = {});
    void printTeacherColumn(int column, bool preview);
    QVector<GuidanceReportPrint::Input> selectedReports() const;
    GuidanceReportPrint::Style guidanceStyle() const;
    void outputReports(bool preview);
    // 実機に送信せず、印刷ダイアログの取消と選択した出力先を試験できるようにする。
    std::function<bool(QPrinter &)> selectPrinter;
    void outputSelection(const QString &title, bool preview, const std::function<bool(QPrinter *)> &render);
    void execCheckedPreview(QPrintPreviewDialog &preview, const std::function<bool(QPrinter *)> &render);
    void printSelectedCellGuidanceReport(); // 選択セルの指導報告書を印刷ダイアログから印刷する
    TeacherPay::Rates salaryRatesFor(const QString &teacherName) const;
    std::optional<SalaryCalculation::Days> salaryDaySummaries(const QString &teacherName, const QDate &month) const;
    QVector<TeacherDailyPayData> salaryDailyPayDefaults(const QString &teacherName, const QDate &month) const; // 給与明細用の日別支給初期値を作る
    bool editSalaryDailyPays(const QString &teacherName, const QDate &month, QVector<TeacherDailyPayData> *dailyPays); // 日別の業務給や交通費を編集する
    bool selectSalaryStatementData(QString *teacherName, QDate *month, QVector<int> *deductions, QVector<TeacherDailyPayData> *dailyPays); // 給与明細の講師・対象月・控除・日別支給額を入力する
    void showStudentScheduleOutput(const QString &text, QTextEdit *output = nullptr); // 生徒予定表をクリップボードと出力欄へ反映する
    void copyStudentScheduleToClipboard(); // 生徒予定表を選択してクリップボードへコピーする
    void copyStudentScheduleForDateRangeToClipboard(); // 期間を指定した生徒予定表をコピーする
    void renderScheduleForPrint(QPrinter *printer); // 時間割表をプリンタへ描画する
    bool renderTeacherDailyReportForPrint(QPrinter *printer, const QString &teacherName, const QDate &date); // 講師向け授業一覧をプリンタへ描画する
    void renderSalaryStatementForPrint(QPrinter *printer, const QString &teacherName, const QDate &month, const QVector<int> &deductions, const QVector<TeacherDailyPayData> &dailyPays); // 給与支払明細書をプリンタへ描画する
    bool renderGuidanceReportFormatForPrint(QPrinter *printer, const QString &grade, const QString &studentName, const QString &subjectName, const QStringList &materialNames); // 指導報告書フォーマットをプリンタへ描画する
    bool findStudentData(const QString &grade, const QString &studentName, StudentData *student) const; // 学年と名前から生徒データを探す
    bool findTeacherData(const QString &teacherName, TeacherData *teacher) const; // 名前から講師データを探す
    QString studentNameWithHonorific(const QString &grade, const QString &studentName, bool insertSpace) const; // 設定に従って生徒名に敬称を付ける
    bool selectTeacherScheduleOptions(QString *teacherName, QDate *date, const QString &title, const QString &defaultTeacherName = QString()); // 講師向け出力の講師と日付を選択する
    QString teacherScheduleText(const QString &teacherName, const QDate &date) const; // 講師予定表のコピー用テキストを作る
    QVector<TeacherScheduleBlock> teacherScheduleBlocks(const QString &teacherName, const QDate &date, bool includeEmptySlots) const; // 講師向け授業一覧の時限ブロックを作る
    enum class StudentSelectionPurpose { Schedule, DateRange, GuidanceReport };
    struct StudentSubjectSelection
    {
        QString grade;
        QString studentName;
        QString subjectName;
        QStringList materialNames;
        QDate startDate;
        QDate endDate;
    };
    std::optional<StudentSubjectSelection> selectStudentSubject(StudentSelectionPurpose purpose);
    bool findNextLessonForStudent(const LessonRecord &baseLesson, LessonRecord *nextLesson) const; // 指定授業の次にある同じ生徒の授業を探す
    QVector<LessonRecord> nextLessonsForStudentOnNextDate(const LessonRecord &baseLesson) const; // 同じ生徒の最初の次回日にある授業をすべて返す
    bool findNextLessonForStudentSubject(const LessonRecord &baseLesson, LessonRecord *nextLesson) const; // 同じ生徒・教科の次の授業を探す
    QString studentScheduleText(const QString &grade, const QString &studentName, const QString &subjectName) const; // 生徒予定表のコピー用テキストを作る
    QString studentScheduleText(const QString &grade, const QString &studentName, const QString &subjectName, const QDate &startDate, const QDate &endDate) const; // 指定期間の生徒予定表のコピー用テキストを作る
    QString studentScheduleTextForEntries(QVector<LessonRecord> entries, const QString &grade, const QString &studentName, const QString &subjectName, const QDate &startDate, const QDate &endDate) const; // 授業一覧と対象期間からテンプレートを適用した生徒予定表を作る
    QString studentScheduleTextForEntries(QVector<LessonRecord> entries, const QList<StudentSchedule::Student> &students, const QString &subjectName, const QDate &startDate, const QDate &endDate) const; // 複数の生徒を1通の予定表へまとめる
    int totalScheduleTeacherColumns() const; // 全曜日の講師列数合計を返す
    QRectF schedulePrintContentRect(QPrinter *printer) const; // 時間割印刷の描画範囲を計算する
    qreal schedulePrintLineWidth(QPainter *painter, int width) const; // 印刷設定に合わせた線幅を計算する
    QColor schedulePrintColor(const QString &colorName) const; // 印刷用に補正した色を返す
    void drawSchedulePrintText(QPainter *painter, const QRectF &rect, const QString &text, int alignment, bool bold = false) const; // 時間割印刷用の文字を描画する
    void fillSchedulePrintCellBackground(QPainter *painter, const QRectF &rect, int tableRow, int dayIndex, int teacherIndex, int periodIndex, int studentIndex, const LessonData *lesson) const; // 時間割印刷セルの背景色を塗る
    void drawSchedulePrintLines(QPainter *painter, const QRectF &rect, bool drawRightSection, bool drawBottomSection) const; // 時間割印刷セルの罫線を描く
    void drawSchedulePrintHeader(QPainter *painter, const QRectF &area, qreal timeColumnWidth, qreal teacherColumnWidth, qreal dayHeaderHeight, qreal teacherHeaderHeight) const; // 時間割印刷の曜日と講師ヘッダーを描く
    void drawSchedulePrintBody(QPainter *painter, const QRectF &area, qreal timeColumnWidth, qreal teacherColumnWidth, qreal headerHeight, qreal studentRowHeight) const; // 時間割印刷の時限と授業セルを描く
};

#endif // MAINWINDOW_H
