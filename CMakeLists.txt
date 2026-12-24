cmake_minimum_required(VERSION 3.16)

project(TimeTable VERSION 0.4.07 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# CIから指定したQtを優先し、従来のローカル環境もそのまま使えるようにする。
if(NOT DEFINED Qt6_DIR AND EXISTS "C:/Qt/6.11.0/mingw_64/lib/cmake/Qt6")
    set(Qt6_DIR "C:/Qt/6.11.0/mingw_64/lib/cmake/Qt6")
endif()

find_package(Qt6 6.5 REQUIRED COMPONENTS Core Widgets Network PrintSupport Pdf PdfWidgets)

qt_standard_project_setup()

set(TIMETABLE_WINDOW_SOURCES
    src/app/mainwindow.cpp
    src/app/editMode.cpp
    src/app/fileExplorer.cpp
    src/app/mainwindow.h
    src/app/mainwindow.ui
    src/settings/settingsdialog.cpp
    src/settings/settingsdialog.h
    src/settings/settingsdialog.ui
    src/settings/editpassword.cpp
    src/settings/editpassword.h
    src/settings/editidle.h
    src/settings/pdfoutputsettings.h
    src/schedule/scheduleTab.cpp
    src/schedule/scheduleData.cpp
    src/schedule/scheduleStorage.cpp
    src/schedule/scheduleWeek.cpp
    src/schedule/scheduleWeek.h
    src/schedule/scheduleWeekJson.cpp
    src/schedule/scheduleWeekJson.h
    src/shared/dataIntegrity.cpp
    src/shared/dataIntegrity.h
    src/storage/localdata.cpp
    src/storage/localdata.h
    src/storage/windowLocalData.cpp
    src/student/studentTab.cpp
    src/export/studentListPrint.cpp
    src/export/studentListPrint.h
    src/student/studentScheduleTab.cpp
    src/student/studentSchedule.cpp
    src/student/studentSchedule.h
    src/teacher/teacherTab.cpp
    src/export/exportTab.cpp
    src/export/printOutput.cpp
    src/export/printText.cpp
    src/export/printText.h
    src/export/teacherDailyReportPrint.cpp
    src/export/teacherDailyReportPrint.h
    src/export/guidanceReportPrint.cpp
    src/export/guidanceReportPrint.h
    src/export/salaryStatementTab.cpp
    src/export/salaryStatementPrint.cpp
    src/export/salaryStatementPrint.h
    src/export/salaryCalculation.cpp
    src/export/salaryCalculation.h
    src/export/guidanceReportPdfTab.cpp
    src/manual/manualTab.cpp
    src/manual/manualdocument.cpp
    src/manual/manualdocument.h
    src/schedule/undo.cpp
    src/schedule/scheduleOperations.cpp
)

qt_add_executable(TimeTable WIN32 MACOSX_BUNDLE src/app/main.cpp src/app/localLaunch.cpp src/shared/sharedSession.cpp ${TIMETABLE_WINDOW_SOURCES})
target_compile_definitions(TimeTable PRIVATE TIMETABLE_VERSION="${PROJECT_VERSION}")

# マニュアルの追加・削除をビルド時に検出し、差し替えた本文と画像はrccで再生成する。
set(TIMETABLE_MANUAL_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/src/manual/content")
file(GLOB_RECURSE TIMETABLE_MANUAL_FILES CONFIGURE_DEPENDS LIST_DIRECTORIES false
    "${TIMETABLE_MANUAL_ROOT}/*.md"
    "${TIMETABLE_MANUAL_ROOT}/images/*"
)
list(APPEND TIMETABLE_MANUAL_FILES "${TIMETABLE_MANUAL_ROOT}/index.json")

# 本体とMainWindowのテストは同じソース、ヘッダー、マニュアルを使う。
function(configure_timetable_window target)
    target_include_directories(${target} PRIVATE
        src/app src/settings src/student src/export src/manual src/storage src/shared
    )
    # 各タブの実装から参照されるUIを、配置先の機能フォルダーで検索する。
    set_property(TARGET ${target} PROPERTY AUTOUIC_SEARCH_PATHS
        "${CMAKE_CURRENT_SOURCE_DIR}/src/app;${CMAKE_CURRENT_SOURCE_DIR}/src/settings")
    qt_add_resources(${target} "${target}_manual"
        PREFIX "/manual" BASE "${TIMETABLE_MANUAL_ROOT}" FILES ${TIMETABLE_MANUAL_FILES})
    if(WIN32)
        target_link_libraries(${target} PRIVATE shell32 ole32)
    endif()
endfunction()
configure_timetable_window(TimeTable)

target_link_libraries(TimeTable
	PRIVATE
		Qt::Core
		Qt::Widgets
		Qt::Network
		Qt::PrintSupport
		Qt::Pdf
		Qt::PdfWidgets
)

qt_add_executable(TimeTableUpdater
    WIN32
    src/updater/updaterMain.cpp
    src/shared/sharedSession.cpp
    src/shared/dataIntegrity.cpp
)

# Updaterは置き換え対象のフォルダーにスクリプトを追加せず、直接配布と同じ処理を使う。
qt_add_resources(TimeTableUpdater "update_scripts"
    PREFIX "/update"
    BASE "scripts"
    FILES
        scripts/install-update.ps1
        scripts/production-files.ps1
        scripts/shared-status.ps1
        scripts/release-package.ps1
)

target_compile_definitions(TimeTableUpdater
    PRIVATE
        TIMETABLE_VERSION="${PROJECT_VERSION}"
)

if(WIN32)
    # RCの数値欄では先頭ゼロを除き、08・09も十進数として渡す。
    foreach(component MAJOR MINOR PATCH)
        string(REGEX REPLACE "^0+" "" TIMETABLE_RC_${component} "${PROJECT_VERSION_${component}}")
        if(TIMETABLE_RC_${component} STREQUAL "")
            set(TIMETABLE_RC_${component} 0)
        endif()
        if(TIMETABLE_RC_${component} GREATER 65535)
            message(FATAL_ERROR "Each project version component must be at most 65535.")
        endif()
    endforeach()
    # 起動せずに配布先のバージョンを確認できるよう、Windowsのファイル情報に記録する。
    enable_language(RC)
    configure_file(scripts/windows-version.rc.in windows-version.rc @ONLY)
    target_sources(TimeTable PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/windows-version.rc")
    target_sources(TimeTableUpdater PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/windows-version.rc")
endif()

target_include_directories(TimeTableUpdater PRIVATE src/shared)

target_link_libraries(TimeTableUpdater
    PRIVATE
        Qt::Core
        Qt::Widgets
        Qt::Network
)

install(TARGETS TimeTable TimeTableUpdater
    BUNDLE  DESTINATION .
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
)

qt_generate_deploy_app_script(
    TARGET TimeTable
    OUTPUT_SCRIPT deploy_script
    NO_UNSUPPORTED_PLATFORM_ERROR
)
install(SCRIPT ${deploy_script})

qt_generate_deploy_app_script(
    TARGET TimeTableUpdater
    OUTPUT_SCRIPT deploy_updater_script
    NO_UNSUPPORTED_PLATFORM_ERROR
)
install(SCRIPT ${deploy_updater_script})

# 実データや実画面を使わない回帰テスト。
include(CTest)
if(BUILD_TESTING AND CMAKE_BUILD_TYPE STREQUAL "Debug")
    add_executable(DataIntegrityTests tests/dataIntegrityTests.cpp src/shared/dataIntegrity.cpp)
    target_include_directories(DataIntegrityTests PRIVATE src/shared)
    target_link_libraries(DataIntegrityTests PRIVATE Qt::Core)
    add_test(NAME data-integrity COMMAND DataIntegrityTests)

    add_executable(EditPasswordTests
        tests/editPasswordTests.cpp src/settings/editpassword.cpp src/settings/settingsdialog.cpp src/settings/settingsdialog.h src/settings/settingsdialog.ui
        src/student/studentSchedule.cpp src/export/studentListPrint.cpp)
    target_include_directories(EditPasswordTests PRIVATE src/settings src/student src/export)
    target_link_libraries(EditPasswordTests PRIVATE Qt::Widgets Qt::PrintSupport)
    add_test(NAME edit-password COMMAND EditPasswordTests)
    set_tests_properties(edit-password PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 30)

    add_executable(StudentScheduleTests tests/studentScheduleTests.cpp src/student/studentSchedule.cpp)
    target_include_directories(StudentScheduleTests PRIVATE src/student)
    target_link_libraries(StudentScheduleTests PRIVATE Qt::Core)
    add_test(NAME student-schedule COMMAND StudentScheduleTests)

    add_executable(SalaryCalculationTests tests/salaryCalculationTests.cpp src/export/salaryCalculation.cpp)
    target_include_directories(SalaryCalculationTests PRIVATE src/export)
    target_link_libraries(SalaryCalculationTests PRIVATE Qt::Core)
    add_test(NAME salary-calculation COMMAND SalaryCalculationTests)

    add_executable(ScheduleWeekTests tests/scheduleWeekTests.cpp
        src/schedule/scheduleWeek.cpp src/schedule/scheduleWeekJson.cpp
        src/shared/dataIntegrity.cpp src/student/studentSchedule.cpp)
    target_include_directories(ScheduleWeekTests PRIVATE src/schedule)
    target_link_libraries(ScheduleWeekTests PRIVATE Qt::Core)
    add_test(NAME schedule-week COMMAND ScheduleWeekTests)

    # 一時フォルダーのデータを使い、時間割と生徒タブのメモ操作を検証する。
    qt_add_executable(LessonMemoTests tests/lessonMemoTests.cpp src/app/localLaunch.cpp src/shared/sharedSession.cpp ${TIMETABLE_WINDOW_SOURCES})
    configure_timetable_window(LessonMemoTests)
    target_link_libraries(LessonMemoTests PRIVATE Qt::Widgets Qt::Network Qt::PrintSupport Qt::Pdf Qt::PdfWidgets)
    qt_add_resources(LessonMemoTests "shared_status_cases" PREFIX "/fixtures" BASE "tests" FILES tests/sharedStatusCases.json)
    qt_add_resources(LessonMemoTests "manual_test_image"
        PREFIX "/manual/images" BASE "tests" FILES tests/manualTestImage.ppm)
    add_test(NAME schedule-operations COMMAND LessonMemoTests --schedule-operations)
    add_test(NAME lesson-memo COMMAND LessonMemoTests)
    add_test(NAME tab-navigation COMMAND LessonMemoTests --tab-navigation --diagnose-tabs)
    add_test(NAME settings COMMAND LessonMemoTests --settings)
    add_test(NAME edit-mode COMMAND LessonMemoTests --edit-mode)
    add_test(NAME student-schedule-sending COMMAND LessonMemoTests --student-schedule-sending)
    add_test(NAME salary COMMAND LessonMemoTests --salary)
    add_test(NAME report-output COMMAND LessonMemoTests --report-output)
    add_test(NAME week-storage COMMAND LessonMemoTests --week-storage)
    add_test(NAME student-list-print COMMAND LessonMemoTests --student-list-print)
    add_test(NAME pdf-export COMMAND LessonMemoTests --pdf-export)
    add_test(NAME guidance-report-pdf COMMAND LessonMemoTests --guidance-report-pdf)
    add_test(NAME local-data COMMAND LessonMemoTests --local-data)
    add_test(NAME manual COMMAND LessonMemoTests --manual)
    add_test(NAME shared-session COMMAND LessonMemoTests --shared-session)
    add_test(NAME local-launch COMMAND LessonMemoTests --local-launch)
    set_tests_properties(schedule-operations lesson-memo tab-navigation settings edit-mode student-schedule-sending salary report-output week-storage student-list-print pdf-export local-data shared-session manual
        local-launch guidance-report-pdf PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60)

    if(WIN32)
        # Windowsのoffscreenプラグインへシステムフォントの場所を渡す。
        set_property(TEST schedule-operations salary report-output student-list-print pdf-export guidance-report-pdf manual APPEND PROPERTY ENVIRONMENT "QT_QPA_FONTDIR=$ENV{SystemRoot}/Fonts")
        add_test(NAME updater-safety COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File "${CMAKE_CURRENT_SOURCE_DIR}/tests/updaterSafetyTests.ps1")
        add_test(NAME production-deploy COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File "${CMAKE_CURRENT_SOURCE_DIR}/tests/productionDeployTests.ps1")
    endif()
endif()
