# CMake build integration for mod-twow-autobalance
#
# Sources under src/ are discovered automatically, conf/*.conf.dist is copied
# automatically, and Addmod_twow_autobalanceScripts() is invoked by the generated
# module loader in tortoise-wow/modules/CMakeLists.txt.
#
# This file is included twice by modules/CMakeLists.txt:
#   TORTOISE_MODULE_CMAKE_PHASE=DISCOVERY
#   TORTOISE_MODULE_CMAKE_PHASE=POST_TARGETS
#
# Uses TW_* conventions exclusively.

option(MOD_TWOW_AUTOBALANCE_BUILD_TESTS
  "Build standalone unit tests for mod-twow-autobalance (OFF by default)" OFF)
option(MOD_TWOW_AUTOBALANCE_INSTALL_ADDON
  "Install companion Turtle_AutoBalance 1.12.1 addon during CMake install" OFF)
set(MOD_TWOW_AUTOBALANCE_ADDON_DEST
  "modules/mod-twow-autobalance/addon"
  CACHE STRING "Install destination for the companion Turtle_AutoBalance addon")

set(_MOD_TWOW_AB_CONF_DIST
  "${CMAKE_CURRENT_LIST_DIR}/conf/mod-twow-autobalance.conf.dist")
set(_MOD_TWOW_AB_ADDON_DIR
  "${CMAKE_CURRENT_LIST_DIR}/addon/Turtle_AutoBalance")

if(TORTOISE_MODULE_CMAKE_PHASE STREQUAL "DISCOVERY")
  if(EXISTS "${_MOD_TWOW_AB_CONF_DIST}")
    message(STATUS "[mod-twow-autobalance] Found configuration template: ${_MOD_TWOW_AB_CONF_DIST}")
  else()
    message(WARNING "[mod-twow-autobalance] Missing configuration template: ${_MOD_TWOW_AB_CONF_DIST}")
  endif()
endif()

if(TORTOISE_MODULE_CMAKE_PHASE STREQUAL "POST_TARGETS")
  if(TORTOISE_CURRENT_MODULE_LINKAGE STREQUAL "dynamic")
    GetModuleProjectName("${TORTOISE_CURRENT_MODULE}" _MOD_TWOW_AB_TARGET)
  else()
    set(_MOD_TWOW_AB_TARGET modules)
  endif()

  if(NOT EXISTS "${_MOD_TWOW_AB_CONF_DIST}")
    message(WARNING "[mod-twow-autobalance] Missing conf/mod-twow-autobalance.conf.dist; server config copy skipped.")
  endif()

  if(TARGET "${_MOD_TWOW_AB_TARGET}")
    target_compile_features("${_MOD_TWOW_AB_TARGET}" PRIVATE cxx_std_17)
    message(STATUS "[mod-twow-autobalance] Configured target '${_MOD_TWOW_AB_TARGET}' (linkage=${TORTOISE_CURRENT_MODULE_LINKAGE}).")
  endif()

  if(MOD_TWOW_AUTOBALANCE_INSTALL_ADDON)
    if(IS_DIRECTORY "${_MOD_TWOW_AB_ADDON_DIR}")
      install(DIRECTORY "${_MOD_TWOW_AB_ADDON_DIR}"
        DESTINATION "${MOD_TWOW_AUTOBALANCE_ADDON_DEST}")
      message(STATUS "[mod-twow-autobalance] Addon install enabled -> ${MOD_TWOW_AUTOBALANCE_ADDON_DEST}/Turtle_AutoBalance")
    else()
      message(WARNING "[mod-twow-autobalance] MOD_TWOW_AUTOBALANCE_INSTALL_ADDON=ON but '${_MOD_TWOW_AB_ADDON_DIR}' does not exist.")
    endif()
  elseif(IS_DIRECTORY "${_MOD_TWOW_AB_ADDON_DIR}")
    message(STATUS "[mod-twow-autobalance] Companion addon available at addon/Turtle_AutoBalance (set -DMOD_TWOW_AUTOBALANCE_INSTALL_ADDON=ON to install).")
  endif()

  if(MOD_TWOW_AUTOBALANCE_BUILD_TESTS AND EXISTS "${CMAKE_CURRENT_LIST_DIR}/tests/CMakeLists.txt")
    add_subdirectory("${CMAKE_CURRENT_LIST_DIR}/tests" "${CMAKE_CURRENT_BINARY_DIR}/mod-twow-autobalance-tests")
  endif()
endif()
