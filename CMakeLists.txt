cmake_minimum_required(VERSION 3.10)
# The port kit is a pinned submodule. Three of its components are in the
# app: the menu, the display and USB input. (Its log, crash report and audio
# are not: this app has its own, and two crash handlers do not link.)
set(EXTRA_COMPONENT_DIRS
    ${CMAKE_CURRENT_LIST_DIR}/port-kit/components/tpk_menu
    ${CMAKE_CURRENT_LIST_DIR}/port-kit/components/tpk_display
    ${CMAKE_CURRENT_LIST_DIR}/port-kit/components/tpk_badge_hid)
if(NOT EXISTS ${CMAKE_CURRENT_LIST_DIR}/port-kit/components/tpk_menu/CMakeLists.txt)
    message(FATAL_ERROR "The port kit submodule is missing. Run: git submodule update --init")
endif()
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
# make build RELEASE=1: leave out the debugging aids (see the Makefile)
if(SNES_RELEASE)
    idf_build_set_property(COMPILE_DEFINITIONS "SNES_RELEASE" APPEND)
endif()
# make build TEST=1: a test build beside the released app (see the Makefile)
if(SNES_TEST)
    idf_build_set_property(COMPILE_DEFINITIONS "SNES_TEST" APPEND)
endif()
project(application)
