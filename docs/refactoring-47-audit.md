# TimeTable #47 現状調査

2026-12-18 ／ [Issue #47](https://github.com/ROMEKANA/TimeTable/issues/47) ／ master `033a403`（v0.4.03）。[実装計画・引き継ぎ](refactoring-47-plan.md)の項目番号で参照する。以下のパスはリポジトリ直下基準。行番号は調査時点の目印で、再検索には関数名を使う。

**結論（評価）**　最初に守りたいのは、画面をまたぐ変更で消えやすい振る舞い。特に授業の変更から送信済み解除までの経路と、給与計算から印刷までの経路をテストで固定する。既に独立した値型と関数があるので、まず同じ方法でこの2経路を短くできる。

## 1　調査範囲と規模（事実）

Git追跡対象の構成を全件集計し、src 全機能、テスト、CMake、配布入口・スクリプト、CI、README、作業規約、既存報告、マニュアルを横断して定義・参照と代表経路を調査。生成物・実データは対象外。全分岐の動的検証、厳密な到達可能性解析、カバレッジ測定はしていない。

|対象|観測値と読み方|
|---|---|
|src|52ファイル。うち cpp 24本、物理15,928行（空行・コメント・無効部込み）。`git ls-files 'src/*.cpp'` の各ファイルを ReadAllLines で集計|
|src/app/mainwindow.h|649行。LessonData、LessonRecord、TeacherColumn、StudentData、TeacherData、帳票入力などクラス外の構造体12個と MainWindow。直接 include する src の cpp は main.cpp を含む15本|
|MainWindow|14本に定義が分散。行頭から戻り型等と `MainWindow::名前(` を拾い #if 0 を除くと262行に一致。デストラクター等を含む厳密な関数数ではない|
|src/export/exportTab.cpp|4,666行。関数開始から行頭の閉じ括弧までで renderGuidanceReportFormatForPrint 約438行、renderTeacherDailyReportForPrint 約414行、selectStudentSubject 約383行、renderSalaryStatementForPrint 約345行|
|その他|src/schedule/scheduleTab.cpp 1,986行、src/app/mainwindow.cpp 1,455行、src/student/studentTab.cpp 1,354行、src/export/guidanceReportPdfTab.cpp 912行。Designerの src/settings/settingsdialog.ui 2,515行と src/app/mainwindow.ui 1,365行は宣言的XMLなので同じ尺度で分割しない|

## 2　現行の境界と変更経路（事実）

### 起動・終了とQtの寿命（F、H）

- `src/app/main.cpp` の main が SharedSession::Running を開始し MainWindow を生成。monitor と closeCancelled を接続し、終了時に finish。ウィンドウの外側に実行セッションがある。
- `src/app/mainwindow.cpp:134` は setupUi → setupMainTabDiagnostics → loadMasterData(true) → loadApplicationState → setupActions → 時間割・生徒・生徒予定表・講師の setup → renderEntry・編集可否 → 出力・指導報告PDF・マニュアル → 初期セル → setupEditIdle。closeEvent はPDF入力、生徒、講師、週保存、保留破棄を順に確認。中止時は closeCancelled、成功時は saveApplicationState。
- `src/app/editMode.cpp` が qApp にイベントフィルターを設置、実装は scheduleTab.cpp の eventFilter、解除は ~MainWindow。編集タイマーと選択解除タイマーは親が this。IME対象には QPointer を使用。生徒・講師・時間割で singleShot(0, this, …) があり選択処理がイベントループをまたぐ。scheduleTab.cpp の選択復元に QSignalBlocker。単純に connect を別オブジェクトへ移すと寿命・再入の確認が要る。
- `src/student/studentTab.cpp` の saveStudentFromEditor と `src/teacher/teacherTab.cpp` の saveTeacherFromEditorForRow は EditorSaveResult を返す。編集終了時の InvalidInput による保留と Error を区別する。saveLessonMemo → saveStudentSubjectLessonMemo は学年・氏名・教科を使い data/students.json へ。週のUndoとメモの保存単位は異なる。

### 週・送信・保存（B、G）

- `src/student/studentScheduleTab.cpp` の toggleSelectedStudentSchedulesSent → MainWindow の sentStudents。型は `src/student/studentSchedule.h` の StudentSchedule::SentStudents（学年・氏名）。`src/schedule/scheduleStorage.cpp` の scheduleToJson は空なら sentStudents を省略、jsonToScheduleData → applyLoadedSchedule で復元。
- `src/schedule/scheduleTab.cpp:899,912`、`src/schedule/undo.cpp:44`、mainwindow.cpp の showSettingsDialog から `src/schedule/scheduleData.cpp:247` の clearChangedStudentSchedules に入る。変更前後の授業から **exportTab.cpp:2353 の studentScheduleLines** を作り、双方をソートして比較。日付・曜日・時限・教科の行が違う生徒だけ解除する。並びだけなら保持。出力側も studentScheduleTextForEntries → studentScheduleLines。cutCell・pasteCell は pendingSentStudentCutDepth と undoStack の深さも参照する。
- switchScheduleWeek は updateCell → 履歴確認 → confirmSaveScheduleChanges → 保留確認 → 読込または initializeTable。confirmSaveScheduleChanges も updateCell を呼び、保存を選ぶと saveScheduleToFile でも呼ぶ。writeScheduleToFile は writeDataFile 成功後に scheduleBaseline と切り取り状態を更新。copyCurrentWeekToNextWeek には保存失敗時の復元処理がある。
- undo.cpp の scheduleMatchesSavedFile はディスク上の文字列と scheduleToJson を比較し、開けないと false。initializeTable でも scheduleBaseline は設定されるが、確認時の一致による早期終了は heldScheduleInput 条件付き。これとは別に `src/shared/dataIntegrity.cpp` の DataIntegrity::SafeStorage がファイルの読書き・競合・バックアップを担当。validDocument の週版上限は ScheduleVersion = 5。アプリ版とは別。
- **推測・要再現**　空の新規週でもファイルがなければ保存確認へ進み得る。JSONの整形差にも敏感。確認の省略や updateCell の呼出し削減は、メモ保存や外部変更時の挙動を変え得る。今回の調査では不具合と断定しない。

### 出力・外部処理（C、D、H）

- setupActions と setupExportTab の両方が入口。exportTab.cpp の selectStudentSubject は教科必須・教材・空選択・期間・複数の出力先引数を兼用。予定表コピーと指導報告書で利用。選択セルからの直接印刷もある。
- salaryDailyPayDefaults（430付近）と renderSalaryStatementForPrint（3015付近）に講師単価設定と日別の oneOnTwoCount 等の集計がある。SalaryDaySummary は既に共通。editSalaryDailyPays と描画側で validateSalarySources を呼ぶ。既定値と利用者が調整した金額の差を保つ必要がある。
- execPrintPreview、renderPdfToFile、finishPdfExport はプレビュー・一時ファイル・PDF検証・置換を担当。showPdfOutputLocation → `src/app/fileExplorer.cpp` の openInFileExplorer は端末設定と出力件数に依存し、表示失敗と保存失敗は別。`src/export/studentListPrint.{h,cpp}` は Settings・Row と configurePrinter・render を分離済み。
- guidanceReportPdfTab.cpp は別の経路。loadGuidanceReportPdfFile は候補を検証し、親付き QPdfDocument は closeGuidanceReportPdf／recreateGuidanceReportPdfDocument で破棄・再生成する。ページ入力・命名と splitAndRenameGuidanceReportPdf の QProcess 呼出しが同居。qpdf12.3.2/bin/qpdf.exe の固定文字列は release-config.json の qpdfVersion、配布テスト、マニュアルと連動。

### 設定・互換・配布（E、H）

- 給与の例では defaultSalaryOneOnTwoRate = 2000（mainwindow.h）、loadMasterData・normalizeMasterJson（mainwindow.cpp）、SettingsDialog::loadSettings・collectSettings（`src/settings/settingsdialog.cpp`、読込にも2000）、同名SpinBox（settingsdialog.ui）に仕様が分散。showSettingsDialog は週構造変更時の送信判定も担う。学校候補は studentTab.cpp の saveSchoolList と data/school.json。講師個別値は data/teachers.json。
- `src/storage/localdata.cpp` は LocalData の端末別ファイル操作、windowLocalData.cpp は旧設定取込と復元。共有 master.json と端末の絶対パスを混ぜない。mainTabName の復元に失敗すると旧 mainTabIndex を legacyMainTab で解決。`src/manual/manualTab.cpp` のリンクも利用。manualdocument.cpp の loadManualPages・renderManualPage と content/index.json は独立している。
- `src/updater/updaterMain.cpp` の UpdaterDialog は補助スクリプトを準備し install-update.ps1 を起動。main は SharedSession::inspect を使用。直接配布の deploy-production.ps1 と更新側には scripts/shared-status.ps1、production-files.ps1、release-package.ps1 がある。C++の src/shared/sharedSession.cpp と PowerShell の判定は tests/sharedStatusCases.json で照合する。同期遅延下の完全排他は保証しない。

## 3　調査負荷と負債（評価）

|観測したこと|変更時の危険と判断|
|---|---|
|src のヘッダー間に直接の相互 include は見当たらない。一方で scheduleData → exportTab の行生成、exportTab → scheduleData の授業列挙がある|実装単位の双方向参照。実行時の無限再帰を示すものではない。同一クラスなのでアクセス制御で逆依存を防げない|
|mainwindow.cpp:684–1138、exportTab.cpp:674–830、3801–4102 は #if 0。内側を二重計上せず指令込み914行|同名の旧給与・指導報告描画が検索に混入。現在の入口を確認してから削除できる。docs/JOB_HUNTING_REPORT.md は過去の行数・構成を示す資料で現在の索引には使わない|
|columnCountOfDay、renderStudentEntry、renderTeacherEntry は追跡中の cpp・h・ui で宣言と定義だけが検索に一致|未使用候補。closeEvent も同じ条件に当たるため機械的な削除は禁止。override、moc、自動接続、文字列参照を個別確認。旧タブ番号・旧週読込・端末設定移行には利用経路がある|
|mainwindow、studentSchedule、dataIntegrity などファイル名の大文字規則が混在。関数コメントは多いが、状態更新の順序は複数箇所に分散|一括改名の利益は小さい。AGENTS.md は作業・配布規約を維持し、承認後に機能別の入口とテストの短い索引へのリンクだけを追加する案。READMEは操作・環境、同梱マニュアルは利用手順、順序の理由は実装とテストで管理|

## 4　検証の基準（事実と限界）

Qt 6.11.0／MinGW 13.1、既存 Debug の all は Ninja で再ビルド不要。CTest **14/14成功、59.61秒**（1回）。新規構成・Release・実機印刷・本番起動・同期は未検証。速度は比較用の参考値。

- data-integrity、edit-password、student-schedule は個別実行ファイル。StudentSchedule のテンプレート・送信集合を単体で扱える。edit-password は画面も使う。
- tests/lessonMemoTests.cpp は1,607行。lesson-memo、tab-navigation、settings、edit-mode、student-list-print、pdf-export、local-data、manual、shared-session の9入口。runIsolated と画面操作を共有。メモとUndo、設定保存、PDF読込・生徒一覧の描画などは既存の防波堤。shared-session は exerciseSharedSession で HeartbeatMs + 5000 の待機を設け、今回31.22秒。実タイマー確認は残す。
- updater-safety、production-deploy は隔離したPowerShell試験。tests/releaseWorkflowTests.ps1 は別枠で今回は未実行。.github/workflows/release.yml は workflow_dispatch。通常Pushで毎回検証される前提にはできない。
- CMakeLists.txt は Debug かつ BUILD_TESTING 時にテストを登録。TimeTable と LessonMemoTests が TIMETABLE_WINDOW_SOURCES をそれぞれコンパイルする。ヘッダー変更の再ビルド負荷は大きいと推測するが、クリーンビルド差は未計測。給与額、送信解除と切り貼りの組合せ、実際のqpdf分割の網羅性は既存の成功だけでは判断できない。
