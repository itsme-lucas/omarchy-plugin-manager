cmake_minimum_required(VERSION 3.21)
project(omarchy-plugin-manager VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

find_package(Qt6 6.5 REQUIRED COMPONENTS Core Gui Network Qml Quick QuickControls2 Concurrent Test)
find_package(Python3 COMPONENTS Interpreter)

# ---------------------------------------------------------------------------
# Core library: shared by the CLI (omarchy-pm), the GUI and the tests.
# No widgets/QML/Quick types are used here, so the CLI needs no display.
# ---------------------------------------------------------------------------
set(OPM_CORE_SOURCES
  src/paths.h src/paths.cpp
  src/types.h
  src/jsonstore.h src/jsonstore.cpp
  src/commandrunner.h src/commandrunner.cpp
  src/lockguard.h src/lockguard.cpp
  src/catalog.h src/catalog.cpp
  src/localplugins.h src/localplugins.cpp
  src/origins.h src/origins.cpp
  src/history.h src/history.cpp
  src/backup.h src/backup.cpp
  src/engine.h src/engine_state.cpp src/engine_actions.cpp src/engine_restore.cpp
)
add_library(omarchy-pm-core STATIC ${OPM_CORE_SOURCES})
target_include_directories(omarchy-pm-core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(omarchy-pm-core PUBLIC Qt6::Core Qt6::Network)
target_compile_options(omarchy-pm-core PUBLIC -Wall -Wextra)

# ---------------------------------------------------------------------------
# CLI: the frontend (argument parsing, prompts, human output) lives in
# src/cli_main.cpp and src/cli*.cpp. Claude owns those files; the target is
# created automatically as soon as src/cli_main.cpp exists.
# ---------------------------------------------------------------------------
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/src/cli_main.cpp OR EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/src/cli/main.cpp)
  file(GLOB OPM_CLI_SOURCES CONFIGURE_DEPENDS
    src/cli_main.cpp src/cli_main.h src/cli*.cpp src/cli*.h src/cli/main.cpp src/cli/*.cpp src/cli/*.h)
  list(REMOVE_DUPLICATES OPM_CLI_SOURCES)
  add_executable(omarchy-pm ${OPM_CLI_SOURCES})
  target_link_libraries(omarchy-pm PRIVATE omarchy-pm-core)
  target_compile_options(omarchy-pm PRIVATE -Wall -Wextra)
  target_compile_definitions(omarchy-pm PRIVATE OMARCHY_PM_VERSION="${PROJECT_VERSION}"
                                                 OMARCHY_PM_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
endif()

# ---------------------------------------------------------------------------
# GUI: native Qt Quick (Controls.Basic) application.
# ---------------------------------------------------------------------------
set(OPM_GUI_SOURCES
  src/main.cpp
  src/backend.h src/backend.cpp
  src/theme.h src/theme.cpp
  src/resources.qrc
)
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/src/Main.qml)
  add_executable(omarchy-plugin-manager ${OPM_GUI_SOURCES})
  target_link_libraries(omarchy-plugin-manager PRIVATE omarchy-pm-core Qt6::Gui Qt6::Qml Qt6::Quick
                        Qt6::QuickControls2 Qt6::Concurrent)
  target_compile_options(omarchy-plugin-manager PRIVATE -Wall -Wextra)
endif()

# ---------------------------------------------------------------------------
# Tests
# ---------------------------------------------------------------------------
include(CTest)
if(BUILD_TESTING)
  enable_testing()
  if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/tests/core_tests.cpp)
    add_executable(opm-core-tests tests/core_tests.cpp)
    target_link_libraries(opm-core-tests PRIVATE omarchy-pm-core Qt6::Test)
    target_compile_options(opm-core-tests PRIVATE -Wall -Wextra)
    add_test(NAME core COMMAND opm-core-tests)
    set_tests_properties(core PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
  endif()
  if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/tests/gui_tests.cpp)
    add_executable(opm-gui-tests tests/gui_tests.cpp src/backend.h src/backend.cpp src/theme.h src/theme.cpp src/resources.qrc)
    target_include_directories(opm-gui-tests PRIVATE src)
    target_link_libraries(opm-gui-tests PRIVATE omarchy-pm-core Qt6::Gui Qt6::Qml Qt6::Quick
                          Qt6::QuickControls2 Qt6::Concurrent Qt6::Test Qt6::Network)
    target_compile_options(opm-gui-tests PRIVATE -Wall -Wextra)
    add_test(NAME gui COMMAND opm-gui-tests)
    set_tests_properties(gui PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
  endif()
  if(Python3_Interpreter_FOUND AND TARGET omarchy-pm)
    add_test(NAME cli
             COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/test_cli.py $<TARGET_FILE:omarchy-pm>)
    set_tests_properties(cli PROPERTIES TIMEOUT 300)
  endif()
endif()

# ---------------------------------------------------------------------------
# Install
# ---------------------------------------------------------------------------
include(GNUInstallDirs)
if(TARGET omarchy-plugin-manager)
  install(TARGETS omarchy-plugin-manager RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
endif()
if(TARGET omarchy-pm)
  install(TARGETS omarchy-pm RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
endif()
install(FILES share/omarchy-plugin-manager.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(FILES share/omarchy-plugin-manager.svg DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps)
install(FILES AGENT_GUIDE.md DESTINATION ${CMAKE_INSTALL_DATADIR}/doc/omarchy-plugin-manager)
install(FILES share/skills/omarchy-pm/SKILL.md
        DESTINATION ${CMAKE_INSTALL_DATADIR}/omarchy-plugin-manager/skills/omarchy-pm)
install(FILES LICENSE DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/omarchy-plugin-manager)
