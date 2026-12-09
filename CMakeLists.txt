cmake_minimum_required(VERSION 3.16)

project(TimeTable VERSION 0.3.50 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# CIから指定したQtを優先し、従来のローカル環境もそのまま使えるようにする。
if(NOT DEFINED Qt6_DIR AND EXISTS "C:/Qt/6.11.0/mingw_64/lib/cmake/Qt6")
    set(Qt6_DIR "C:/Qt/6.11.0/mingw_64/lib/cmake/Qt6")
endif()

find_package(Qt6 6.5 REQUIRED COMPONENTS Core Widgets Network PrintSupport Pdf PdfWidgets LinguistTools)

qt_standard_project_setup()

set(TIMETABLE_WINDOW_SOURCES
    mainwindow.cpp
    mainwindow.h
    mainwindow.ui
    settingsdialog.cpp
    settingsdialog.h
    settingsdialog.ui
    editpassword.cpp
    editpassword.h
    scheduleTab.cpp
    scheduleData.cpp
    scheduleStorage.cpp
    dataIntegrity.cpp
    dataIntegrity.h
    localdata.cpp
    localdata.h
    windowLocalData.cpp
    studentTab.cpp
    studentListPrint.cpp
    studentListPrint.h
    studentScheduleTab.cpp
    studentSchedule.cpp
    studentSchedule.h
    teacherTab.cpp
    exportTab.cpp
    guidanceReportPdfTab.cpp
    manualTab.cpp
    manualdocument.cpp
    manualdocument.h
    undo.cpp
)

qt_add_executable(TimeTable WIN32 MACOSX_BUNDLE main.cpp sharedSession.cpp ${TIMETABLE_WINDOW_SOURCES})
target_compile_definitions(TimeTable PRIVATE TIMETABLE_VERSION="${PROJECT_VERSION}")

qt_add_translations(
    TARGETS TimeTable
    TS_FILES TimeTable_ja_JP.ts
)

target_link_libraries(TimeTable
	PRIVATE
		Qt::Core
		Qt::Widgets
		Qt::PrintSupport
		Qt::Pdf
		Qt::PdfWidgets
)

if(WIN32)
    target_link_libraries(TimeTable
        PRIVATE
            shell32
    )
endif()

qt_add_executable(TimeTableUpdater
    WIN32
    updaterMain.cpp
    sharedSession.cpp
    dataIntegrity.cpp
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
    # 起動せずに配布先のバージョンを確認できるよう、Windowsのファイル情報に記録する。
    enable_language(RC)
    configure_file(scripts/windows-version.rc.in windows-version.rc @ONLY)
    target_sources(TimeTable PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/windows-version.rc")
    target_sources(TimeTableUpdater PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/windows-version.rc")
endif()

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

# 初期マニュアルは実行ファイルへ埋め込まず、配布用ファイルとして常に同期する。
add_custom_target(TimeTableManual ALL
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:TimeTable>/defaults"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/defaults/manual.md"
        "$<TARGET_FILE_DIR:TimeTable>/defaults/manual.md"
    VERBATIM
)
add_dependencies(TimeTable TimeTableManual)
install(FILES defaults/manual.md DESTINATION "${CMAKE_INSTALL_BINDIR}/defaults")

# 実データや実画面を使わない回帰テスト。
include(CTest)
if(BUILD_TESTING AND CMAKE_BUILD_TYPE STREQUAL "Debug")
    add_executable(DataIntegrityTests tests/dataIntegrityTests.cpp dataIntegrity.cpp)
    target_include_directories(DataIntegrityTests PRIVATE ".")
    target_link_libraries(DataIntegrityTests PRIVATE Qt::Core)
    add_test(NAME data-integrity COMMAND DataIntegrityTests)

    add_executable(EditPasswordTests
        tests/editPasswordTests.cpp editpassword.cpp settingsdialog.cpp settingsdialog.h settingsdialog.ui
        studentSchedule.cpp studentListPrint.cpp)
    target_include_directories(EditPasswordTests PRIVATE ".")
    target_link_libraries(EditPasswordTests PRIVATE Qt::Widgets Qt::PrintSupport)
    add_test(NAME edit-password COMMAND EditPasswordTests)
    set_tests_properties(edit-password PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 30)

    add_executable(StudentScheduleTests tests/studentScheduleTests.cpp studentSchedule.cpp)
    target_include_directories(StudentScheduleTests PRIVATE ".")
    target_link_libraries(StudentScheduleTests PRIVATE Qt::Core)
    add_test(NAME student-schedule COMMAND StudentScheduleTests)

    # 一時フォルダーのデータを使い、時間割と生徒タブのメモ操作を検証する。
    qt_add_executable(LessonMemoTests tests/lessonMemoTests.cpp sharedSession.cpp ${TIMETABLE_WINDOW_SOURCES})
    target_include_directories(LessonMemoTests PRIVATE ".")
    target_link_libraries(LessonMemoTests PRIVATE Qt::Widgets Qt::PrintSupport Qt::Pdf Qt::PdfWidgets)
    qt_add_resources(LessonMemoTests "shared_status_cases" PREFIX "/fixtures" BASE "tests" FILES tests/sharedStatusCases.json)
    if(WIN32)
        target_link_libraries(LessonMemoTests PRIVATE shell32)
    endif()
    add_test(NAME lesson-memo COMMAND LessonMemoTests)
    add_test(NAME tab-navigation COMMAND LessonMemoTests --tab-navigation --diagnose-tabs)
    add_test(NAME settings COMMAND LessonMemoTests --settings)
    add_test(NAME student-list-print COMMAND LessonMemoTests --student-list-print)
    add_test(NAME local-data COMMAND LessonMemoTests --local-data)
    add_test(NAME shared-session COMMAND LessonMemoTests --shared-session)
    set_tests_properties(lesson-memo tab-navigation settings student-list-print local-data shared-session
        PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60)

    if(WIN32)
        # Windowsのoffscreenプラグインへシステムフォントの場所を渡す。
        set_property(TEST student-list-print APPEND PROPERTY ENVIRONMENT "QT_QPA_FONTDIR=$ENV{SystemRoot}/Fonts")
        add_test(NAME updater-safety COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File "${CMAKE_CURRENT_SOURCE_DIR}/tests/updaterSafetyTests.ps1")
        add_test(NAME production-deploy COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File "${CMAKE_CURRENT_SOURCE_DIR}/tests/productionDeployTests.ps1")
    endif()
endif()
