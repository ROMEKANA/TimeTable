# #47 段階的リファクタリング計画と引き継ぎ

**未承認・実装未着手** ／ 基準 v0.4.03、master `033a403`。根拠と現行経路は[現状調査](refactoring-47-audit.md)。本書の型名・配置・工数・削減幅はすべて提案または見積もり。次の担当は本節、対象ID、末尾の検証・引き継ぎだけを先に読む。

**推奨する初回承認範囲は A → B → C まで。** A で検索の誤誘導を減らし、B で小さな抽出の効果を実測し、C で重複による金額の不一致を防ぐ。C 完了時に残りを再評価する。全項目の実施を前提にしない。

## 目標の構造

既存の機能フォルダーを維持する。下図の新規名は候補。小さな関数は既存の同責務ファイルに置き、独立して試験できる計算や複数利用者のある型に限りヘッダーを作る。

```text
src/
  app/       MainWindow（画面構築・操作順・確認・結果表示）、editMode
  schedule/  lesson.h（共有値型）、scheduleData、scheduleStorage、undo、scheduleTab
  student/   studentSchedule（文面・送信判定）、studentScheduleTab、studentTab
  teacher/   teacherTab（講師編集）
  export/    salaryCalculation、帳票別描画、studentListPrint、PDF保存、guidanceReportPdfTab
  settings/  給与既定値の変換、SettingsDialog、editpassword、pdfoutputsettings
  storage/   LocalData、windowLocalData（端末設定の適用）
  shared/    DataIntegrity、SharedSession
  manual/    manualdocument、manualTab、content/
  updater/   UpdaterDialog（別実行ファイル）
```

- 依存方向は UI → 機能処理 → 値型。UIが必要な週データを取得し、引数として計算に渡す。計算から MainWindow、ui、ファイル、QMessageBox を参照しない。描画には計算結果と QPrinter 等、保存には出力先と描画処理を渡す。純粋な処理に仮想基底クラスや共通サービス登録機構は導入しない。
- 週・送信集合・履歴の実体は当面 MainWindow が一組だけ所有。判定関数は変更対象を返し、呼出側が既存の順で適用。保存先・比較基準・入力保留は別概念として維持。画面部品は既存のQt親子関係、遅延処理は有効な context を保つ。新旧モデルの並行書込みはしない。
- 真の情報源を分ける。授業内容は週、授業メモは生徒の教科、給与既定値は共有マスター、個別単価は講師、端末パスは LocalData。計算結果は都度導出。JSONの版・キー・空項目の省略・並び・旧形式の扱いを変えない。

## 作業一覧

規模はテスト込みのレビュー単位数の目安。小は1、中は2〜3、大は4以上。難度は追う状態の多さ、リスクは退行時の影響。AI負荷は削減できる反復調査の見込みで、実測トークン数ではない。

|ID・優先度|先行|規模／難度／リスク|期待する成果とAI負荷の削減|
|---|---|---|---|
|A 最優先|承認|小／低／低|旧関数への誤編集防止。無効部914行を検索対象から除く|
|B 最優先|A|中／中／高|通知と解除の関係を一箇所で確認。書式変更の調査を大幅に短縮|
|C 高|Bの共有値型。A後に試験設計可|中／高／高|集計の修正先を2経路から1つに。金額確認に描画座標を読む必要を減らす|
|D 中|A、給与描画はC後|大／中／高|帳票別の変更で他帳票を読む量を削減。単独のファイル移動だけなら効果小|
|E 中|A、Cと同時変更しない|中／中／中|設定の既定値・範囲の探索を局所化。UI配線は残る|
|F 条件付き|B、対象操作の再現試験|大／高／高|選択や編集終了時の再入調査を短縮。頻度次第で延期|
|G 条件付き|B、Fと別の変更単位|大／高／高|週変換の試験からUIを除外。競合確認の調査は引き続き必要|
|H 保留|該当機能の変更時|各小〜中／中／中〜高|PDF依存・ビルド・配布の再調査を限定。計測や必要性に応じて採否決定|

### A　検索結果から旧実装を除く

調査§3の mainwindow.cpp と exportTab.cpp の外側3ブロックだけを対象に、現行の showSettingsDialog、showSalaryStatementPrintPreview、renderGuidanceReportFormatForPrint の呼出元を確認して除去。内側の #if 0 を別に消さない。未参照候補3件は別判断。確証がなければ残す。

**完了**　差分が無効領域に限定され、現行定義と接続が不変。settings、pdf-export、manual と全件が通る。復元元は基準コミット。削除だけでビルド高速化は見込まない。

### B　生徒予定表を最初の分離例にする

1. tests/studentScheduleTests.cpp の集合試験に加え、tests/lessonMemoTests.cpp の runIsolated を使う独立した操作試験を追加。送信済みにして保存 → 再読込 → 並べ替え／教科変更 → Undo・Redo、切り取り直後の貼り付けと途中保存、週コピー、曜日設定変更を比較。現行結果と期待が異なれば記録し、仕様判断を分離する。
2. src/app/mainwindow.h の LessonRecord と必要な型だけを src/schedule/lesson.h に移す。既存名・比較・初期値を維持。CMakeLists.txt で StudentScheduleTests からも利用可能にする。単独でビルド・レビューする。
3. exportTab.cpp の studentScheduleLines と scheduleData.cpp の clearChangedStudentSchedules の比較部分を src/student/studentSchedule.{h,cpp} に移す。候補APIは lines(授業列, 生徒, 教科) と changedRecipients(変更前, 変更後, 送信集合)。dayNameText の講師向け利用も確認。表示順は維持し、比較時だけソート、重複数も保持。送信集合の更新・切り取り深さは既存側に残す。

**完了**　student-schedule と新規操作試験で、同姓別学年、空教科指定、曜日接尾辞、同じ行の増減、無関係な生徒の保持、保存JSONと出力文字列が移動前後で一致。scheduleData が出力画面の関数を呼ばずに判定できる。

### C　給与の集計と帳票を分ける

1. src/export/exportTab.cpp の salaryDailyPayDefaults と renderSalaryStatementForPrint の両方を同じ架空の月で記録する。日付・講師列・時限での集約、1人／2人以上、不完全な授業、月跨ぎ、手当、交通費、日別の手修正、控除、欠損・破損週を含める。日別件数・調整前後・支給額を独立した手計算例とも照合。不一致は統合前に止める。
2. src/export/salaryCalculation.{h,cpp} に SalaryDaySummary と共通集計を移し、月・講師・授業列・単価から日別内訳を返す。データ読込と validateSalarySources は呼出側。まず既定値側を接続し、旧描画側と比較する。
3. 描画側も同じ計算を使い、編集済み日別値と控除を適用する段階を明示。プレビュー再描画時の再検証を勝手に省略しない。renderTeacherDailyReportForPrint の件数は同じ仕様と証明できるまで共通化しない。

**完了**　新しい給与単体テストはウィンドウ不要。既定値・編集後金額・印刷内容が両入口で一致し、不正な資料では既存PDFを置換しない。settings、pdf-export と合わせて確認する。

### D　帳票ごとに必要な入力を限定する

調査§2の出力を対象に、① selectStudentSubject の呼出条件とキャンセル時の出力を固定し、必要なら選択条件と戻り値を構造体化、② renderTeacherDailyReportForPrint、③ renderGuidanceReportFormatForPrint、④ 給与描画の順に各1単位。studentListPrint のように入力値と描画を分ける。プレビュー、直接印刷、PDF共通の execPrintPreview／renderPdfToFile／finishPdfExport は当初維持。固有のレイアウトまで共通化しない。

**完了**　各帳票で空・長文・改ページ・選択セル・キャンセルを比較。QPdfDocument でページ数、内容、主要領域を比較し、フォント差のある全バイト一致には頼らない。出力失敗で既存PDFが残り、成功時のExplorer表示条件が不変。実プリンターの余白は実機確認に残す。

### E　設定値の重複を一群ずつ解消する

調査§2の給与4項目から開始。① tests/lessonMemoTests.cpp の exerciseSettings で欠落・範囲外・既存値・未知キー・キャンセルを固定。② src/settings/ に給与既定値の読込・正規化・書戻しを集め、mainwindow.cpp と SettingsDialog が同じ定義を使う。SpinBox の範囲も照合。③ 必要時のみ他の設定群へ展開。StudentListPrint::Settings と StudentSchedule::TextTemplate は再利用し、全項目の汎用スキーマ化はしない。

**完了**　settings、local-data、edit-password、student-list-print で共有／端末の分離、既存キーと個別単価、学校候補削除時の生徒データを維持。既定値の変更に複数のリテラル修正が不要になる。

### F　編集状態とQtのイベント順を守る

① src/app/editMode.cpp と scheduleTab.cpp の eventFilter、studentTab.cpp・teacherTab.cpp の選択復元を対象に、入力中・保留・保存失敗・再選択・終了中止をイベントループ経由で再現。② 保留への遷移判断だけを結果値から導出。③ 生徒、④ 講師の順に必要な接続を setup 単位で整理。新しい QObject が必要なら親と connect の context を明示。モデル再構築前の QModelIndex や要素ポインターを遅延処理に残さない。

**完了**　edit-mode、lesson-memo、tab-navigation、shared-session で選択復元、IME中の自動終了、拒否時の入力保持、closeCancelled 通知を確認。1操作で二重保存しないことを観測。既存挙動と異なる場合は修正を別提案にする。

### G　週データと保存確認を別々に検証する

① 新規空週、旧形式、整形違い、外部更新、破損、書込拒否、週コピー失敗とキャンセルの現行結果を隔離記録。② src/schedule/scheduleStorage.cpp の多数の出力引数を週・見出し・授業・送信集合の値にまとめ、変換と applyLoadedSchedule を分離。③ scheduleToJson の出力と再読込を固定。④ undo.cpp の比較と scheduleTab.cpp の保存手順を整理するのは副作用を比較できる場合だけ。SafeStorage の競合検出を維持。

**完了**　data-integrity、lesson-memo、Bの試験と新規の週変換試験で、保存文字列、確認回数、履歴、保留、バックアップ、失敗後の再試行結果を比較。画面の基準とディスクの検査を一つの dirty フラグに置換しない。

### H　費用対効果を再評価する候補（互いに独立）

- **PDF分割**　guidanceReportPdfTab.cpp の sanitizeGuidanceReportPdfFileName・uniqueGuidanceReportPdfPath を命名候補生成と存在確認に分ける。qpdf更新時に release-config.json と実行時パスの一致試験を追加。禁止文字・同名・空欄・ページ上限・途中失敗を一時領域で確認し、元PDFと既存出力を保護。指導報告書の印刷とスキャン後の分割・命名・送付の流れを維持。
- **ビルド**　CMakeLists.txt で本体と LessonMemoTests の同一 cpp のコンパイル時間を計測。頻繁な変更で支配的なら共通ターゲット化を試す。AUTOMOC／AUTOUIC、マニュアル、試験用リソース、Releaseの差を確認し、同条件の複数回計測で改善しなければ採用しない。
- **起動・更新**　現状維持。変更時は調査§2の3経路で sharedStatusCases.json を拡張し、shared-session、updater-safety、production-deploy と隔離した releaseWorkflowTests.ps1 を確認。ロック・状態ファイル除外、復旧、v0.4.00未満拒否を維持。配布手順は README.md を参照。

## 調査量の評価方法

同じ質問で、変更前後に初見の担当が根拠を示すまでに開いた実装ファイル、実際に読んだ行、再検索回数、利用可能なら入力トークンを記録する。テストと規約は別集計。以下は現行の代表経路と設計目標であり、最低数や削減保証ではない。

|質問|現行の調査例|移行後の目標|
|---|---|---|
|予定表の1行を変えると誰が未送信になるか|exportTab.cpp、scheduleData.cpp、studentSchedule.cpp、mainwindow.h の4本|B後は studentSchedule.cpp と lesson.h の2本。切り貼りや保存自体の変更なら呼出側も追う|
|給与の人数区分が既定値と印刷で同じか|同じ巨大ファイル内の離れた集計2箇所と共通構造体|C後は集計1箇所と表形式の試験。ファイル数が増えても重複読解を減らす|
|給与の初期値と上限は何か|mainwindow.h、mainwindow.cpp、settingsdialog.cpp、settingsdialog.ui|E後は定義とフォームの2箇所。保存互換は別途試験|

B・C後にレビューの見落とし、再調査、試験時間を比較。短縮が見られず呼出段数だけ増える分割は以後見送る。

## 各単位の検証・引き継ぎ

1. **Sol・高（承認後）**　masterの差分とAGENTS.mdを再確認。対象IDの現行入口から追い、失敗ケースを含む試験を先に追加して変更前に通す。実データを使わない。既存失敗は記録し、期待値の書換えで吸収しない。
2. リポジトリ直下の PowerShell で既存 Debug を利用。以下は今回確認した環境での全件検証。反復中は対象の CTest 名に絞り、各単位の完了時は全件実行する。

```powershell
$env:PATH='C:\Qt\Tools\mingw1310_64\bin;C:\Qt\6.11.0\mingw_64\bin;C:\Qt\Tools\CMake_64\bin;'+$env:PATH; $b='build/Desktop_Qt_6_11_0_MinGW_64_bit-Debug'; cmake --build $b --target all --parallel 4; if ($LASTEXITCODE -eq 0) { ctest --test-dir $b --output-on-failure }
```

3. **Astra・軽（独立レビュー）**　基準コミットと対象差分から入口・別経路・失敗時の状態・テストの検出力を確認。新しい依存の逆流、旧関数の残存、保存形式・操作順・Qt寿命の差を調べる。git diff --check、技術検証、実機未確認を区別。配布物に影響する場合は AGENTS.md の版管理に従う。
4. 不一致時は次の抽出を止め、再現試験を残して該当単位だけを修正または取り消す。共有履歴や実データを巻き戻さない。次の担当には「ID／基準と完了コミット／変えた入口と不変条件／試験結果／未確認・次のID」を短く渡す。詳細な履歴はGitに任せる。

## ユーザー判断

- **今必要**　初回範囲 A〜C を承認するか、Bで一度評価するか。承認まで実装を開始しない。
- **再現後のみ**　空週の保存確認や給与の既存差異を変更するか。既定は現状維持。旧データ対応の打切りや保存形式変更は本計画の範囲外。
- **後で判断**　D以降の対象を実際の改修頻度と初回の効果から選ぶ。実機確認は対象版と起動先を確定後、印刷余白・IME・Explorer表示・複数PC同期など該当部分だけを依頼する。今回の資料作成では実機操作、配布、Issue終了はいずれも不要。
