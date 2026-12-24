# 機能別コード索引

変更する機能の入口から、値を作る箇所と対応する CTest をたどる。利用手順は [README](../README.md) と [内蔵マニュアル](../src/manual/content/index.json) にある。

| 機能 | 実装の入口と責務 | CTest |
|---|---|---|
| 起動・終了 | [main.cpp](../src/app/main.cpp) が [localLaunch.cpp](../src/app/localLaunch.cpp) で既存画面への転送を試み、必要に応じて共有セッションを開始。[mainwindow.cpp](../src/app/mainwindow.cpp) が初期化順と終了時の確認を管理 | `shared-session`, `local-launch`, `tab-navigation` |
| 時間割・セル編集 | [scheduleTab.cpp](../src/schedule/scheduleTab.cpp) が Qt の入力・選択・セル編集を扱う。[scheduleData.cpp](../src/schedule/scheduleData.cpp) はセルと講師列の対応、授業の表示、送信状態の反映。[undo.cpp](../src/schedule/undo.cpp) は週のスナップショット履歴・送信解除と保存確認。[scheduleOperations.cpp](../src/schedule/scheduleOperations.cpp) は範囲選択、クリップボード、一括検証、右クリックと人物移動 | `schedule-operations`, `lesson-memo`, `week-storage`, `edit-mode` |
| 週データ・保存 | [scheduleWeek.h](../src/schedule/scheduleWeek.h) の `ScheduleWeek` を MainWindow の `currentWeek` が所有する。曜日・時限・講師列・授業・送信済みが一組。[scheduleWeekJson.cpp](../src/schedule/scheduleWeekJson.cpp) は変換と旧形式、[scheduleStorage.cpp](../src/schedule/scheduleStorage.cpp) は読込、復元、適用、週切り替え | `schedule-week`, `week-storage`, `data-integrity` |
| 生徒・講師・メモ | [studentTab.cpp](../src/student/studentTab.cpp) と [teacherTab.cpp](../src/teacher/teacherTab.cpp) が編集とマスター保存を管理。授業メモは生徒の教科に属し、週と別に保存 | `lesson-memo`, `settings`, `edit-mode` |
| 生徒予定表・送信済み | [studentSchedule.cpp](../src/student/studentSchedule.cpp) が通知行・テンプレート・解除対象を計算。[studentScheduleTab.cpp](../src/student/studentScheduleTab.cpp) は一覧と送信操作。[exportTab.cpp](../src/export/exportTab.cpp) は予定表の期間指定・コピー入口 | `student-schedule`, `student-schedule-sending` |
| 給与 | [salaryStatementTab.cpp](../src/export/salaryStatementTab.cpp) が講師単価・週の検証と選択を担当。[salaryCalculation.cpp](../src/export/salaryCalculation.cpp) はコマ数・日別調整・控除。[salaryStatementPrint.cpp](../src/export/salaryStatementPrint.cpp) は描画 | `salary-calculation`, `salary` |
| 印刷・PDF | [exportTab.cpp](../src/export/exportTab.cpp) は帳票の入口と週の印刷。[teacherDailyReportPrint.cpp](../src/export/teacherDailyReportPrint.cpp)、[guidanceReportPrint.cpp](../src/export/guidanceReportPrint.cpp)、[studentListPrint.cpp](../src/export/studentListPrint.cpp) が各帳票を描画。[printOutput.cpp](../src/export/printOutput.cpp) はプレビュー・PDF検証・保存先表示。[guidanceReportPdfTab.cpp](../src/export/guidanceReportPdfTab.cpp) はスキャン済みPDFの読み込み・分割・命名 | `report-output`, `student-list-print`, `pdf-export`, `guidance-report-pdf` |
| 設定 | [settingsdialog.cpp](../src/settings/settingsdialog.cpp) は入力と保存値の受け渡し。[salarySettings.h](../src/settings/salarySettings.h) と [scheduleCapacity.h](../src/settings/scheduleCapacity.h) が給与既定値・生徒枠の定義。[windowLocalData.cpp](../src/storage/windowLocalData.cpp) は端末設定の移行と適用 | `settings`, `local-data`, `edit-password` |
| 編集・閲覧モード | [editMode.cpp](../src/app/editMode.cpp) がモード遷移と無操作タイマーを扱う。[editorSaveResult.h](../src/app/editorSaveResult.h) に保存結果から進行・保留・中止を決める判定がある。実際の保存と入力の復元は各タブ | `edit-mode`, `tab-navigation`, `lesson-memo` |
| マニュアル・更新 | [manualdocument.cpp](../src/manual/manualdocument.cpp) と [manualTab.cpp](../src/manual/manualTab.cpp) が内蔵マニュアルを扱う。[updaterMain.cpp](../src/updater/updaterMain.cpp) と [scripts](../scripts/) が更新を担当 | `manual`, `shared-session`, `updater-safety`, `production-deploy` |

- 週の保存基準 `scheduleBaseline`、ディスクとの比較、[SafeStorage](../src/shared/dataIntegrity.cpp) の競合判定は別の役割を持つ。表示中の週以外を帳票用に読むときは、保存時の競合判定に使う基準を更新しない。
- 生徒予定表の送信解除は通知行の内容と件数で判定する。表示順は出力時に決め、比較時だけ並べ替える。切り貼りと途中保存の状態はセル編集側が管理する。
- テストの登録と実行対象は [CMakeLists.txt](../CMakeLists.txt) にある。週JSON・給与・通知文の試験は [tests](../tests/) の個別実行ファイル、Qt ウィンドウを使う試験は [lessonMemoTests.cpp](../tests/lessonMemoTests.cpp) の隔離環境で動く。Debug ビルドと CTest の実行手順は [README](../README.md#debugビルド) を参照。
