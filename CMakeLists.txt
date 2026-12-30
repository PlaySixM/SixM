cmake_minimum_required(VERSION 3.23)
project(SixM VERSION 0.2 LANGUAGES CXX)
# Windows x64 with MSVC builds everything (clients, SynthApp consumers, server, directory).
# Linux x64 (A010; Ubuntu 24.04, GCC 13) builds the dedicated server, the directory and the
# command-line client for deployment on a Linux host.
if(WIN32)
  if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8 OR NOT MSVC OR NOT MSVC_CXX_ARCHITECTURE_ID STREQUAL "x64")
    message(FATAL_ERROR "SixM on Windows requires x64 and MSVC")
  endif()
elseif(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux" OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
  message(FATAL_ERROR "SixM requires Windows x64 (MSVC) or Linux x64")
endif()
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
include(cmake/service.cmake)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
option(SIXM_WITH_MSIX "Enable the installed MSix 0.3.1 transport in addition to TCP" OFF)
if(SIXM_WITH_MSIX)
  find_package(msix 0.3.1 EXACT CONFIG REQUIRED)
  set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
endif()
# A008: persistent sessions, characters and Lua resources from the installed MSix scripting,
# server and gameplay packages (one prefix per configuration; see docs/ASSIGNMENT_A008.md).
option(SIXM_WITH_GAMEPLAY "Integrate the installed MSix gameplay 0.2, server 0.1 and scripting 0.2 packages" OFF)
if(SIXM_WITH_GAMEPLAY)
  # C009: gameplay 0.3 adds vitals, world state and vehicles (server/capabilities.cpp). C011:
  # gameplay 0.4 adds character appearance schema 2 (detected by its header). C013: gameplay 0.5
  # adds the vehicle transform, damage, cleanup and entitlements (detected by its header). An
  # installed 0.2 still builds, without any of them.
  # One unversioned search: a failed versioned probe would clear msix_gameplay_DIR.
  find_package(msix_gameplay CONFIG REQUIRED)
  if(msix_gameplay_VERSION VERSION_GREATER_EQUAL 0.3 AND msix_gameplay_VERSION VERSION_LESS 0.6)
    set(SIXM_GAMEPLAY_CAPABILITIES ON)
  elseif(msix_gameplay_VERSION VERSION_GREATER_EQUAL 0.2 AND msix_gameplay_VERSION VERSION_LESS 0.3)
    set(SIXM_GAMEPLAY_CAPABILITIES OFF)
  else()
    message(FATAL_ERROR "msix_gameplay ${msix_gameplay_VERSION} found; SixM needs 0.2.x to 0.5.x")
  endif()
  message(STATUS "SixM gameplay: msix_gameplay ${msix_gameplay_VERSION}, capabilities ${SIXM_GAMEPLAY_CAPABILITIES}")
  find_package(msix_server 0.1 CONFIG REQUIRED)
  # The resource API (server/resource_api.cpp, docs/RESOURCE_API.md) builds on msix_scripting 0.2.0:
  # UI methods are then served by resource commands. Export handlers need 0.2.1 (call_export) and
  # msix.json.array needs 0.2.2; the code checks MSIX_SCRIPTING_VERSION_* itself.
  find_package(msix_scripting 0.2 CONFIG REQUIRED)
  message(STATUS "SixM resource API: msix_scripting ${msix_scripting_VERSION}")
  set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
endif()
# A011: TLS 1.3 connections, HTTPS and join-token signatures (Ed25519) on OpenSSL 3. Linux uses
# the system libssl (libssl-dev to build, libssl3t64 to run); Windows uses the static OpenSSL of
# MSix's vcpkg build (dynamic CRT, so TLS builds use /MD like the gameplay builds). The SixM
# account login needs it, so gameplay builds always have TLS.
option(SIXM_WITH_TLS "TLS connections and SixM account logins (OpenSSL 3)" ${SIXM_WITH_GAMEPLAY})
if(SIXM_WITH_GAMEPLAY AND NOT SIXM_WITH_TLS)
  message(FATAL_ERROR "SIXM_WITH_GAMEPLAY needs SIXM_WITH_TLS (SixM account join tokens)")
endif()
if(SIXM_WITH_TLS)
  if(WIN32)
    set(SIXM_OPENSSL_ROOT "" CACHE PATH "OpenSSL 3 prefix (static, /MD): BUILDING.md builds it with vcpkg")
    if(SIXM_OPENSSL_ROOT AND NOT OPENSSL_ROOT_DIR)
      set(OPENSSL_ROOT_DIR "${SIXM_OPENSSL_ROOT}")
    endif()
    set(OPENSSL_USE_STATIC_LIBS TRUE)
    set(OPENSSL_MSVC_STATIC_RT FALSE)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
  endif()
  find_package(OpenSSL 3.0 REQUIRED COMPONENTS SSL Crypto)
  add_library(sixm_openssl INTERFACE)
  target_link_libraries(sixm_openssl INTERFACE OpenSSL::SSL OpenSSL::Crypto)
  target_compile_definitions(sixm_openssl INTERFACE SIXM_WITH_TLS)
  if(WIN32)
    target_link_libraries(sixm_openssl INTERFACE crypt32 ws2_32 advapi32 user32)
  endif()
endif()
if(MSVC)
  add_compile_options(/W4 /permissive- /EHsc)
  add_compile_definitions(WIN32_LEAN_AND_MEAN NOMINMAX)
else()
  # Designated initializers that leave fields at their defaults are intended.
  add_compile_options(-Wall -Wextra -Wno-missing-field-initializers)
  find_package(Threads REQUIRED)
  link_libraries(Threads::Threads)
  # The MSix libraries are copied next to the executables (as on Windows) and found there.
  set(CMAKE_BUILD_RPATH_USE_ORIGIN ON)
  set(CMAKE_BUILD_RPATH "$ORIGIN")
  set(CMAKE_INSTALL_RPATH "$ORIGIN")
endif()
add_library(domain INTERFACE)
target_include_directories(domain INTERFACE ${CMAKE_CURRENT_SOURCE_DIR})
add_library(protocol protocol/codec.cpp)
target_link_libraries(protocol PUBLIC domain)
add_library(transport networking/tcp.cpp networking/endpoint.cpp)
target_link_libraries(transport PUBLIC domain)
if(SIXM_WITH_TLS)
  target_sources(transport PRIVATE shared/tls.cpp)
  target_link_libraries(transport PUBLIC sixm_openssl)
endif()
if(WIN32)
  target_link_libraries(transport PRIVATE ws2_32)
endif()
add_library(world server/world.cpp server/vehicle_world.cpp server/voice_relay.cpp)
target_link_libraries(world PUBLIC protocol)
add_library(presentation client/replicas.cpp client/vehicle_replicas.cpp adapters/mock/marker.cpp)
target_link_libraries(presentation PUBLIC protocol)
add_executable(sixm-server server/main.cpp server/diagnostics.cpp)
# Server crash reports (server/crash_report.hpp): a helper faults on purpose and must leave a report.
add_executable(sixm-crash-report-test tests/crash_report.cpp)
target_include_directories(sixm-crash-report-test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
if(WIN32)
  add_test(NAME crash-report COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File ${CMAKE_CURRENT_SOURCE_DIR}/tests/crash_report.ps1 $<TARGET_FILE:sixm-crash-report-test>)
endif()
target_link_libraries(sixm-server PRIVATE world transport)
# 0.2.41.1: synthetic players that measure what the server sends (rates, jitter, TLS bytes); tools/netbench.
add_executable(sixm-netbench tools/netbench/netbench.cpp)
target_link_libraries(sixm-netbench PRIVATE protocol transport)
# Synthetic players spread over the map, for the server's tick with a full shared world.
add_executable(sixm-worldload tools/netbench/worldload.cpp)
target_link_libraries(sixm-worldload PRIVATE protocol transport)
add_executable(sixm-client client/main.cpp)
# Discord Rich Presence (client/discord_presence.hpp): this distribution's own Discord application (service.json; 17-20 digits, public;
# https://discord.com/developers/applications, picture "sixm_logo"). Empty: the client never talks to Discord.
set(SIXM_DISCORD_APP_ID "${SIXM_SERVICE_discord_app}" CACHE STRING "Discord application id for Rich Presence (empty: off)")
if(SIXM_DISCORD_APP_ID)
  if(NOT SIXM_DISCORD_APP_ID MATCHES "^[0-9][0-9][0-9][0-9][0-9][0-9][0-9][0-9][0-9][0-9][0-9][0-9][0-9][0-9][0-9][0-9][0-9][0-9]?[0-9]?[0-9]?$")
    message(FATAL_ERROR "SIXM_DISCORD_APP_ID must be a Discord application id (17-20 digits)")
  endif()
  target_compile_definitions(sixm-client PRIVATE "SIXM_DISCORD_APP_ID=\"${SIXM_DISCORD_APP_ID}\"")
endif()
target_link_libraries(sixm-client PRIVATE presentation transport)
if(MSVC)  # starts where Windows' page container or composition is missing (client/missing_functions.cpp)
  target_sources(sixm-client PRIVATE client/missing_functions.cpp)
  target_link_libraries(sixm-client PRIVATE delayimp)
  target_link_options(sixm-client PRIVATE /DELAYLOAD:userenv.dll /DELAYLOAD:dcomp.dll /IGNORE:4199)
endif()
# Proximity voice in the client (docs/VOICE.md): Opus 1.5.2 (BSD-3-Clause, Xiph.Org; notice in
# third_party/opus/COPYING) built from the official release archive, checked by SHA-256, and
# WASAPI. The server relays opaque frames and needs neither. SIXM_OPUS_ARCHIVE may name a local
# copy of the same archive for offline builds.
option(SIXM_WITH_VOICE "Proximity voice in the client (Opus and Windows audio)" ${WIN32})
if(SIXM_WITH_VOICE)
  set(SIXM_OPUS_ARCHIVE "https://downloads.xiph.org/releases/opus/opus-1.5.2.tar.gz" CACHE STRING
      "Opus 1.5.2 release archive: URL or local path (checked by SHA-256)")
  include(FetchContent)
  foreach(off IN ITEMS OPUS_BUILD_SHARED_LIBRARY OPUS_BUILD_TESTING OPUS_BUILD_PROGRAMS OPUS_INSTALL_PKG_CONFIG_MODULE
                       OPUS_INSTALL_CMAKE_CONFIG_MODULE OPUS_DRED OPUS_OSCE OPUS_CUSTOM_MODES)
    set(${off} OFF CACHE BOOL "" FORCE)
  endforeach()
  # Opus sets its own MSVC runtime: match the rest of the link graph.
  if(CMAKE_MSVC_RUNTIME_LIBRARY MATCHES "DLL")
    set(OPUS_STATIC_RUNTIME OFF CACHE BOOL "" FORCE)
  else()
    set(OPUS_STATIC_RUNTIME ON CACHE BOOL "" FORCE)
  endif()
  FetchContent_Declare(opus URL "${SIXM_OPUS_ARCHIVE}"
    URL_HASH SHA256=65c1d2f78b9f2fb20082c38cbe47c951ad5839345876e46941612ee87f9a7ce1
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE EXCLUDE_FROM_ALL)
  set(_sixm_testing ${BUILD_TESTING})
  set(BUILD_TESTING OFF)  # Opus's own test programs are not part of SixM's suite
  FetchContent_MakeAvailable(opus)
  set(BUILD_TESTING ${_sixm_testing})
  if(MSVC)
    target_compile_options(opus PRIVATE /W0)
  endif()
  add_library(sixm-voice STATIC client/voice/engine.cpp client/voice/sounds.cpp)
  target_link_libraries(sixm-voice PUBLIC protocol PRIVATE opus)
  target_compile_definitions(sixm-voice PUBLIC SIXM_WITH_VOICE)
  if(WIN32)
    target_sources(sixm-voice PRIVATE adapters/wasapi/audio.cpp)
    target_link_libraries(sixm-voice PUBLIC xinput hid setupapi PRIVATE ole32 avrt)  # hid, setupapi: the DualSense mic button
  endif()
  target_link_libraries(sixm-client PRIVATE sixm-voice)
endif()
if(SIXM_WITH_MSIX)
  target_sources(transport PRIVATE networking/msix.cpp)
  target_compile_definitions(transport PRIVATE SIXM_WITH_MSIX)
  target_link_libraries(transport PRIVATE msix::transport)
  foreach(role IN ITEMS server client)
    msix_copy_runtime_dlls(sixm-${role})
    if(role STREQUAL "server")
      set(component dedicated)
    else()
      set(component mock)
    endif()
    install(FILES $<TARGET_FILE:msix::transport> "${MSIX_RUNTIME_DIR}/msquic.dll"
      DESTINATION ${role} COMPONENT ${component})
    install(FILES "${MSIX_RUNTIME_DIR}/../LICENSE.txt" "${MSIX_RUNTIME_DIR}/../share/msix/doc/THIRD_PARTY_NOTICES.md"
      DESTINATION ${role}/licenses COMPONENT ${component})
    install(DIRECTORY "${MSIX_RUNTIME_DIR}/../share/msix/licenses"
      DESTINATION ${role} COMPONENT ${component})
  endforeach()
endif()
if(SIXM_WITH_GAMEPLAY)
  target_sources(sixm-server PRIVATE server/gameplay.cpp server/auth.cpp server/ui_pages.cpp server/resource_commands.cpp server/operators.cpp server/resource_api.cpp server/menu_policy.cpp
    server/arena_service.cpp server/dev_tools.cpp server/modes.cpp server/stock_resources.cpp server/client_content.cpp server/stream_content.cpp shared/http.cpp
    server/http_api.cpp server/http_client.cpp server/http_policy.cpp server/upnp.cpp)
  target_compile_definitions(sixm-server PRIVATE SIXM_WITH_GAMEPLAY)
  # sixm-server --test-resource runs sdk/lua/sixm_test.lua, compiled into the server so a server
  # package needs no extra file. The header is regenerated whenever the Lua file changes.
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/sdk/lua/sixm_test.lua)
  file(READ ${CMAKE_CURRENT_SOURCE_DIR}/sdk/lua/sixm_test.lua SIXM_TEST_LUA)
  string(LENGTH "${SIXM_TEST_LUA}" SIXM_TEST_LUA_LENGTH)
  set(SIXM_TEST_LUA_CPP "// Generated from sdk/lua/sixm_test.lua by CMakeLists.txt. Do not edit.\n#pragma once\ninline constexpr const char *kSixmTestLua =\n")
  set(SIXM_TEST_LUA_AT 0)
  while(SIXM_TEST_LUA_AT LESS SIXM_TEST_LUA_LENGTH)
    string(SUBSTRING "${SIXM_TEST_LUA}" ${SIXM_TEST_LUA_AT} 4000 SIXM_TEST_LUA_PIECE)
    string(APPEND SIXM_TEST_LUA_CPP "R\"sixmlua(${SIXM_TEST_LUA_PIECE})sixmlua\"\n")
    math(EXPR SIXM_TEST_LUA_AT "${SIXM_TEST_LUA_AT} + 4000")
  endwhile()
  string(APPEND SIXM_TEST_LUA_CPP ";\n")
  file(CONFIGURE OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/generated/sixm_test_lua.hpp CONTENT "${SIXM_TEST_LUA_CPP}" @ONLY)
  # Built-in server modes (server/modes/*.toml, docs/developers/SERVER_MODES.md), compiled in the same way.
  file(GLOB SIXM_MODE_FILES ${CMAKE_CURRENT_SOURCE_DIR}/server/modes/*.toml)
  list(SORT SIXM_MODE_FILES)
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${SIXM_MODE_FILES} ${CMAKE_CURRENT_SOURCE_DIR}/server/modes)
  set(SIXM_MODES_CPP "// Generated from server/modes/*.toml by CMakeLists.txt. Do not edit.\n#pragma once\nstruct SixmBuiltInMode { const char *name; const char *text; };\ninline constexpr SixmBuiltInMode kBuiltInModes[] = {\n")
  foreach(SIXM_MODE_FILE ${SIXM_MODE_FILES})
    get_filename_component(SIXM_MODE_NAME ${SIXM_MODE_FILE} NAME_WE)
    file(READ ${SIXM_MODE_FILE} SIXM_MODE_TEXT)
    string(LENGTH "${SIXM_MODE_TEXT}" SIXM_MODE_LENGTH)
    string(APPEND SIXM_MODES_CPP "  {\"${SIXM_MODE_NAME}\",\n")
    set(SIXM_MODE_AT 0)
    while(SIXM_MODE_AT LESS SIXM_MODE_LENGTH)
      string(SUBSTRING "${SIXM_MODE_TEXT}" ${SIXM_MODE_AT} 4000 SIXM_MODE_PIECE)
      string(APPEND SIXM_MODES_CPP "R\"sixmmode(${SIXM_MODE_PIECE})sixmmode\"\n")
      math(EXPR SIXM_MODE_AT "${SIXM_MODE_AT} + 4000")
    endwhile()
    string(APPEND SIXM_MODES_CPP "  },\n")
  endforeach()
  string(APPEND SIXM_MODES_CPP "};\n")
  # The gameplay.toml files owners are given, without their comments: what in a file is still SixM's own (server/modes.cpp).
  set(SIXM_GIVEN_FILES ${CMAKE_CURRENT_SOURCE_DIR}/server/data/gameplay.toml ${CMAKE_CURRENT_SOURCE_DIR}/server/presets/online/gameplay.toml
    ${CMAKE_CURRENT_SOURCE_DIR}/server/presets/private-freeroam/gameplay.toml)
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${SIXM_GIVEN_FILES})
  string(APPEND SIXM_MODES_CPP "inline constexpr const char *kGivenFiles[] = {\n")
  foreach(SIXM_GIVEN_FILE ${SIXM_GIVEN_FILES})
    if(NOT EXISTS ${SIXM_GIVEN_FILE})  # the settings of our own servers are not in every tree
      continue()
    endif()
    file(READ ${SIXM_GIVEN_FILE} SIXM_MODE_TEXT)
    string(REGEX REPLACE "\n[ \t]*#[^\n]*" "" SIXM_MODE_TEXT "\n${SIXM_MODE_TEXT}")
    string(LENGTH "${SIXM_MODE_TEXT}" SIXM_MODE_LENGTH)
    set(SIXM_MODE_AT 0)
    while(SIXM_MODE_AT LESS SIXM_MODE_LENGTH)
      string(SUBSTRING "${SIXM_MODE_TEXT}" ${SIXM_MODE_AT} 4000 SIXM_MODE_PIECE)
      string(APPEND SIXM_MODES_CPP "R\"sixmmode(${SIXM_MODE_PIECE})sixmmode\"\n")
      math(EXPR SIXM_MODE_AT "${SIXM_MODE_AT} + 4000")
    endwhile()
    string(APPEND SIXM_MODES_CPP "  ,\n")
  endforeach()
  string(APPEND SIXM_MODES_CPP "};\n")
  file(CONFIGURE OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/generated/sixm_modes.hpp CONTENT "${SIXM_MODES_CPP}" @ONLY)
  target_include_directories(sixm-server PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/generated)
  if(SIXM_GAMEPLAY_CAPABILITIES)
    target_sources(sixm-server PRIVATE server/capabilities.cpp server/combat.cpp server/arena_host.cpp)
    target_compile_definitions(sixm-server PRIVATE SIXM_GAMEPLAY_CAPABILITIES)
  endif()
  target_link_libraries(sixm-server PRIVATE msix::gameplay msix::server)
  msix_gameplay_copy_runtime_dlls(sixm-server)
  msix_scripting_copy_runtime_dlls(sixm-server)
  msix_server_copy_runtime_dlls(sixm-server)
  # The sample server data (configuration and resources) next to the executable. A state
  # directory created at run time (database, logs) is never overwritten.
  add_custom_command(TARGET sixm-server POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_CURRENT_SOURCE_DIR}/server/data $<TARGET_FILE_DIR:sixm-server>/data
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${CMAKE_CURRENT_SOURCE_DIR}/server/presets/online/vehicle-catalogue.json
      $<TARGET_FILE_DIR:sixm-server>/data/vehicle-catalogue.json)  # every mode but roleplay reads it
  install(FILES $<TARGET_FILE:msix::gameplay> $<TARGET_FILE:msix::scripting> $<TARGET_FILE:msix::server>
    DESTINATION server COMPONENT dedicated)
  install(DIRECTORY server/data/ DESTINATION server/data COMPONENT dedicated)
  install(FILES server/presets/online/vehicle-catalogue.json DESTINATION server/data COMPONENT dedicated)
  # A009: the central server directory (HTTP JSON; production behind TLS).
  add_executable(sixm-directory directory/main.cpp)
  target_link_libraries(sixm-directory PRIVATE domain msix::server)
  msix_server_copy_runtime_dlls(sixm-directory)
  install(TARGETS sixm-directory DESTINATION directory COMPONENT directory)
  install(FILES $<TARGET_FILE:msix::server> DESTINATION directory COMPONENT directory)
endif()
install(TARGETS sixm-server DESTINATION server COMPONENT dedicated)
install(TARGETS sixm-client DESTINATION client COMPONENT mock)
include(CTest)
if(BUILD_TESTING)
  find_package(Python3 COMPONENTS Interpreter QUIET)
  if(Python3_Interpreter_FOUND)
    add_test(NAME service-places COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/tests/service_places.py")
  endif()
endif()
set(SIXM_RUNTIME_ROOT "" CACHE PATH "C003 runtime SDK source root for the optional SynthApp consumer")
if(BUILD_TESTING AND WIN32)
  # 0.2.43 install audit (item 10): the UI host folder's container grants stay one per installation, and the ACEs
  # per-process container names left behind are removed (a temporary folder; no UI host or game runs).
  add_executable(sixm-ui-container-acl-test tests/ui_container_acl.cpp adapters/ui/container_acl.cpp)
  target_include_directories(sixm-ui-container-acl-test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
  target_compile_definitions(sixm-ui-container-acl-test PRIVATE UNICODE _UNICODE)
  add_test(NAME install-ui-container-acl COMMAND sixm-ui-container-acl-test)
  # A014/A015: compatibility host profiles on fixture folders (no host or game runs).
  add_test(NAME host-profiles COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/host-profiles.ps1)
  # Port support: Prepare-FreeroamHost.ps1 on fixture LarpCity 1.3.1 and VODKA 0.7.3 release ZIPs (nothing runs).
  add_test(NAME host-preparation COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/host-preparation.ps1)
  set_tests_properties(host-preparation PROPERTIES TIMEOUT 600)
  # The shipped pause_menu_main screen: its pins, the rows Edit-NativeOnlineRows.ps1 keeps, the build script and the
  # packager's check (a fixture screen; the full rebuild needs SIXM_PAUSE_STOCK_XML and SIXM_OPENRAGE_CLI).
  add_test(NAME pause-screen COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/pause-screen.ps1)
  # The pause map's Online section: map-legend.json against shared/map_legend.hpp, Edit-MapLegend.ps1 on a fixture
  # (the full rebuild needs SIXM_DATA_RPF, SIXM_GAME_EXE and SIXM_OPENRAGE_CLI).
  add_test(NAME map-legend COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/map-legend.ps1)
  # ...and its delivery (0.2.41): Install-GameContent serves the pinned map controller from SixM's overlay only.
  add_test(NAME map-legend-install COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/map-legend-install.ps1)
  # The SixM phone app (off by default): the pinned screens' names against the module, and its delivery on fixture data.
  add_test(NAME phone-screen COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/phone-screen.ps1)
  # The launcher's join controller with a stand-in client (no host, game or network).
  add_test(NAME freeroam-join COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File
    ${CMAKE_CURRENT_SOURCE_DIR}/tools/larp-check/Test-FreeroamJoin.ps1)
  set_tests_properties(freeroam-join PROPERTIES TIMEOUT 240)
  add_test(NAME host-runtime-backup COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/host-runtime-backup.ps1)
  # Gameplay evidence ledger: levels, named evidence and cited tests stay consistent.
  add_test(NAME gameplay-evidence COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File
    ${CMAKE_CURRENT_SOURCE_DIR}/tools/qualification/Test-GameplayEvidence.ps1)
endif()
# C010: type check of the SixM game API for UI resources (sdk/ui/sixm-game.d.ts) against the UI library's SDK.
set(SIXM_UI_SDK_DIR "" CACHE PATH "msix_ui SDK folder with node_modules (optional UI type check)")
if(BUILD_TESTING AND SIXM_UI_SDK_DIR AND WIN32)
  add_test(NAME ui-types COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/ui-types.ps1 "${SIXM_UI_SDK_DIR}")
endif()
# Server content (docs/developers/CLIENT_CONTENT.md): the client downloads and verifies the pages a
# server sends (--content-cache). It reads the server's JSON with the runtime SDK's header-only
# parser, so it is built where that checkout is (the Windows game client and its test builds).
if(EXISTS "${SIXM_RUNTIME_ROOT}/src/runtime/include/msix/runtime/sdk/json.hpp")
  target_include_directories(sixm-client PRIVATE "${SIXM_RUNTIME_ROOT}/src/runtime/include")
  target_compile_definitions(sixm-client PRIVATE SIXM_CLIENT_CONTENT)
  find_package(OpenSSL REQUIRED)
  target_link_libraries(sixm-client PRIVATE OpenSSL::Crypto)
endif()
# sixm-compile (tools/content-compiler, Rust): builds game files from a server's checked stream sources on the player's PC
# (docs/developers/STREAM_CONTENT.md). Built with cargo, offline, from OpenRAGE's or-io (MIT) in the pinned checkout
# SIXM_OPENRAGE_ROOT (BUILDING.md: a checkout of the commit third_party/openrage/README.md names). Off when cargo or the checkout is missing.
find_program(SIXM_CARGO cargo)
set(SIXM_OPENRAGE_ROOT "" CACHE PATH "OpenRAGE checkout for sixm-compile")
if(SIXM_CARGO AND EXISTS "${SIXM_OPENRAGE_ROOT}/crates/io/or-io/Cargo.toml" AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tools/content-compiler/Cargo.toml")
  set(_cc_target "${CMAKE_CURRENT_BINARY_DIR}/content-compiler")
  file(TO_CMAKE_PATH "${SIXM_OPENRAGE_ROOT}" _cc_root)
  set(_cc_openrage --config "patch.'https://github.com/ragetools/openrage'.or-io.path='${_cc_root}/crates/io/or-io'")
  add_custom_target(sixm-compile ALL
    COMMAND "${SIXM_CARGO}" build --release --offline --manifest-path "${CMAKE_CURRENT_SOURCE_DIR}/tools/content-compiler/Cargo.toml"
            --target-dir "${_cc_target}" ${_cc_openrage}
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${_cc_target}/release/sixm-compile${CMAKE_EXECUTABLE_SUFFIX}"
            "$<TARGET_FILE_DIR:sixm-client>/sixm-compile${CMAKE_EXECUTABLE_SUFFIX}"
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/tools/content-compiler"
    COMMENT "sixm-compile (cargo, offline)" VERBATIM)
  if(BUILD_TESTING)
    add_test(NAME content-compiler-units COMMAND "${SIXM_CARGO}" test --release --offline
      --manifest-path "${CMAKE_CURRENT_SOURCE_DIR}/tools/content-compiler/Cargo.toml" --target-dir "${_cc_target}" ${_cc_openrage})
    set_tests_properties(content-compiler-units PROPERTIES TIMEOUT 900)
  endif()
endif()
option(SIXM_LARP_EXTENSION "Build the Windows Larp extension and client lifecycle check" OFF)
if(SIXM_LARP_EXTENSION)
  if(NOT WIN32 OR NOT EXISTS "${SIXM_RUNTIME_ROOT}/src/runtime/include/msix/runtime/sdk/provider_kit.hpp")
    message(FATAL_ERROR "The Larp extension requires Windows x64 and SIXM_RUNTIME_ROOT")
  endif()
  add_library(sixm-larp SHARED adapters/larp/extension.cpp)
  target_sources(sixm-client PRIVATE adapters/larp/client_check.cpp)
  # The phone's market page (service.json phone_market): its page belongs to that service, and so do these files.
  if(SIXM_SERVICE_phone_market AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/client/phone_market.cpp")
    target_sources(sixm-client PRIVATE client/phone_market.cpp)
    target_compile_definitions(sixm-client PRIVATE SIXM_PHONE_MARKET)
  endif()
  target_link_libraries(sixm-client PRIVATE winhttp)
  target_compile_definitions(sixm-client PRIVATE SIXM_LARP_EXTENSION)
  foreach(t IN ITEMS sixm-client sixm-larp)
    target_include_directories(${t} PRIVATE "${SIXM_RUNTIME_ROOT}/src/runtime/include")
  endforeach()
  add_dependencies(sixm-client sixm-larp)
  set(SIXM_VICEHOOK_SDK "" CACHE PATH "Optional checked ViceHook source tree for the offline callback test")
  set(SIXM_VICEHOOK_IMPORT_LIB "" CACHE FILEPATH "Matching checked ViceHook x64 import library")
  if(SIXM_VICEHOOK_SDK)
    if(NOT EXISTS "${SIXM_VICEHOOK_IMPORT_LIB}")
      message(FATAL_ERROR "The callback test requires the checked ViceHook import library")
    endif()
    add_library(sixm-larp-callback MODULE adapters/larp/extension.cpp adapters/larp/vicehook_callback.cpp
      adapters/larp/native_frontend.cpp adapters/larp/stream_seam.cpp)
    # 0.2.45 shipped a ViceHook from a branch without remotePedHandle: cars given to a game could not drive and small corrections
    # of other players did nothing, with only a log line to say so. Such a build stops here.
    file(STRINGS "${SIXM_VICEHOOK_IMPORT_LIB}" sixm_vicehook_handle REGEX "remotePedHandle" LIMIT_COUNT 1)
    if(NOT sixm_vicehook_handle)
      message(FATAL_ERROR "This ViceHook has no remotePedHandle (it needs a newer ViceHook, one whose import library exports remotePedHandle)")
    endif()
    target_link_libraries(sixm-larp-callback PRIVATE bcrypt)
    option(SIXM_SNOW_PROBE "Test builds: sixm-snow.txt beside the module switches the snow on the ground" OFF)
    if(SIXM_SNOW_PROBE)
      target_compile_definitions(sixm-larp-callback PRIVATE SIXM_SNOW_PROBE)
    endif()
    target_compile_definitions(sixm-larp-callback PRIVATE SIXM_VICEHOOK_CALLBACK)
    if(MSVC AND NOT CMAKE_GENERATOR MATCHES "Visual Studio")
      target_compile_options(sixm-larp-callback PRIVATE /bigobj)  # Ninja's flags give this file more sections
    endif()
    target_include_directories(sixm-larp-callback PRIVATE "${SIXM_VICEHOOK_SDK}/sdk/inc"
      "${SIXM_RUNTIME_ROOT}/src/runtime/include" "${CMAKE_CURRENT_SOURCE_DIR}")
    if(EXISTS "${SIXM_RUNTIME_ROOT}/src/runtime/ui_bridge/include/msix/runtime/ui_bridge/host_input_link.hpp")
      target_include_directories(sixm-larp-callback PRIVATE "${SIXM_RUNTIME_ROOT}/src/runtime/ui_bridge/include")
      target_compile_definitions(sixm-larp-callback PRIVATE SIXM_HOST_UI_LINK)
    endif()
    target_link_libraries(sixm-larp-callback PRIVATE "${SIXM_VICEHOOK_IMPORT_LIB}" dwrite)  # dwrite: SixM Online text layout
    set_target_properties(sixm-larp-callback PROPERTIES SUFFIX ".asi")
    option(SIXM_ANIM_TEST "Test builds: sixm-anim-test.txt (clips on the player's own character) and sixm-power-test.txt beside the module" OFF)
    if(SIXM_ANIM_TEST)
      target_compile_definitions(sixm-larp-callback PRIVATE SIXM_ANIM_TEST)
    endif()
    # SixM Menu (F8): Kerosene's in-game menu (MIT), forked for SixM, as its own plugin SixMMenu.asi beside the
    # SixM module. The fork is an external input pinned in third_party/kerosene/README.md
    # (tools/menu/Prepare-KeroseneFork.ps1 makes it); SixM's own part is adapters/menu.
    set(SIXM_MENU_SOURCE "" CACHE PATH "Prepared Kerosene fork for SixMMenu.asi (tools/menu/Prepare-KeroseneFork.ps1)")
    if(SIXM_MENU_SOURCE)
      if(NOT EXISTS "${SIXM_MENU_SOURCE}/src/kerosene.h" OR NOT EXISTS "${SIXM_MENU_SOURCE}/src/version.h")
        message(FATAL_ERROR "SIXM_MENU_SOURCE is not a prepared Kerosene fork: ${SIXM_MENU_SOURCE}")
      endif()
      file(STRINGS "${SIXM_MENU_SOURCE}/src/version.h" _menu_version REGEX "SIXM_MENU_BASE")
      if(NOT _menu_version)
        message(FATAL_ERROR "SIXM_MENU_SOURCE is upstream Kerosene, not the SixM fork: run tools/menu/Prepare-KeroseneFork.ps1")
      endif()
      file(GLOB _menu_sources CONFIGURE_DEPENDS "${SIXM_MENU_SOURCE}/src/*.cpp")
      add_library(sixm-menu MODULE ${_menu_sources} "${SIXM_MENU_SOURCE}/src/Kerosene.rc" adapters/menu/sixm_menu.cpp)
      # shared: text_wrap.hpp, the wrapping the fork's notifications use (src/notices.cpp, SixM 0.2.41).
      target_include_directories(sixm-menu PRIVATE "${SIXM_MENU_SOURCE}/src" "${SIXM_VICEHOOK_SDK}/sdk/inc"
        "${CMAKE_CURRENT_SOURCE_DIR}/adapters/menu" "${CMAKE_CURRENT_SOURCE_DIR}/shared")
      # Kerosene's own build: C++17, /W3, no lab (src/lab.cpp builds its stub without KEROSENE_LAB).
      set_target_properties(sixm-menu PROPERTIES OUTPUT_NAME SixMMenu SUFFIX ".asi" CXX_STANDARD 17
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
      target_compile_definitions(sixm-menu PRIVATE _CRT_SECURE_NO_WARNINGS)
      target_compile_options(sixm-menu PRIVATE /W3 /utf-8 /bigobj /permissive)
      target_link_libraries(sixm-menu PRIVATE "${SIXM_VICEHOOK_IMPORT_LIB}" user32 gdi32)
      target_link_options(sixm-menu PRIVATE /Brepro)
      if(BUILD_TESTING)
        # The menu drawn off screen (tools/menu-preview): the menu's own sources against a stand-in for ViceHook, no game and
        # no window. PNGs for design review; the test measures every text: in the middle of its row, badge or bar by its
        # capitals (at most 1 pixel between above and below) and inside its box.
        add_executable(menu-preview ${_menu_sources} adapters/menu/sixm_menu.cpp tools/menu-preview/menu_preview.cpp)
        target_include_directories(menu-preview PRIVATE "${SIXM_MENU_SOURCE}/src" "${SIXM_VICEHOOK_SDK}/sdk/inc"
          "${CMAKE_CURRENT_SOURCE_DIR}/adapters/menu" "${CMAKE_CURRENT_SOURCE_DIR}/shared")
        set_target_properties(menu-preview PROPERTIES CXX_STANDARD 17
          MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
        target_compile_definitions(menu-preview PRIVATE _CRT_SECURE_NO_WARNINGS UNICODE _UNICODE NOMINMAX VICEHOOK_BUILDING)
        target_compile_options(menu-preview PRIVATE /W3 /utf-8 /bigobj /permissive
          "/FI${CMAKE_CURRENT_SOURCE_DIR}/tools/menu-preview/menu_preview_shim.hpp")
        target_link_libraries(menu-preview PRIVATE user32 gdi32 d2d1 dwrite windowscodecs ole32 advapi32 shell32)
        add_test(NAME menu-centring COMMAND menu-preview "${CMAKE_CURRENT_BINARY_DIR}/menu-preview" --data "${SIXM_MENU_SOURCE}/data"
          --check --sizes 1280x720,1920x1080,2560x1440 --widths 0.20)
        set_tests_properties(menu-centring PROPERTIES TIMEOUT 300)
      endif()
    endif()
  endif()
  if(BUILD_TESTING)
    add_test(NAME pair-wardrobe COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/pair-wardrobe.ps1)
    add_test(NAME landmark-survey COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/landmark-survey.ps1)
    add_test(NAME larp-recording COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/larp-recording.ps1 $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client>
      $<TARGET_FILE:sixm-larp> ${CMAKE_CURRENT_SOURCE_DIR}/tools/larp-check/check-replication.ps1)
    add_test(NAME larp-spatial-recording COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/larp-recording.ps1 $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client>
      $<TARGET_FILE:sixm-larp> ${CMAKE_CURRENT_SOURCE_DIR}/tools/larp-check/check-replication.ps1 -Spatial)
    if(SIXM_WITH_GAMEPLAY AND msix_gameplay_VERSION VERSION_GREATER_EQUAL 0.4)
      add_test(NAME larp-model-recording COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/larp-recording.ps1 $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client>
        $<TARGET_FILE:sixm-larp> ${CMAKE_CURRENT_SOURCE_DIR}/tools/larp-check/check-replication.ps1 -Spatial -Gameplay -Appearance)
      add_test(NAME larp-session-admission COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/larp-recording.ps1 $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client>
        $<TARGET_FILE:sixm-larp> ${CMAKE_CURRENT_SOURCE_DIR}/tools/larp-check/check-replication.ps1 -Spatial -Gameplay -Appearance -Admission)
      add_test(NAME shared-spawn-readback COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/larp-recording.ps1 $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client>
        $<TARGET_FILE:sixm-larp> ${CMAKE_CURRENT_SOURCE_DIR}/tools/larp-check/check-replication.ps1 -Spatial -Gameplay -Appearance -Admission -Spawn)
      # SixM Online: entering at the character's home from any distance (online.set_spawn, far placement).
      add_test(NAME roleplay-downed-recording COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/larp-recording.ps1 $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client>
        $<TARGET_FILE:sixm-larp> ${CMAKE_CURRENT_SOURCE_DIR}/tools/larp-check/check-replication.ps1 -Spatial -Gameplay -Appearance -Admission -Spawn -Downed)
      add_test(NAME roleplay-downed-fallback COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/larp-recording.ps1 $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client>
        $<TARGET_FILE:sixm-larp> ${CMAKE_CURRENT_SOURCE_DIR}/tools/larp-check/check-replication.ps1 -Spatial -Gameplay -Appearance -Admission -Spawn -Downed -DownedFallback)
      add_test(NAME far-home-spawn COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/larp-recording.ps1 $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client>
        $<TARGET_FILE:sixm-larp> ${CMAKE_CURRENT_SOURCE_DIR}/tools/larp-check/check-replication.ps1 -Spatial -Gameplay -Appearance -Admission -Spawn -FarSpawn)
      # SixM Online: entering where the character stands (--admission-radius), without the spawn walk.
      add_test(NAME current-location-admission COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/larp-recording.ps1 $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client>
        $<TARGET_FILE:sixm-larp> ${CMAKE_CURRENT_SOURCE_DIR}/tools/larp-check/check-replication.ps1 -Spatial -Gameplay -Appearance -Admission -Spawn -CurrentAdmission)
      # 0.2.42.1: the catalogue etag the online preset announces (client_catalogue_etag) still admits this client.
      add_test(NAME client-catalogue-etag-admission COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/larp-recording.ps1 $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client>
        $<TARGET_FILE:sixm-larp> ${CMAKE_CURRENT_SOURCE_DIR}/tools/larp-check/check-replication.ps1 -Spatial -Gameplay -Appearance -Admission -ClientEtag)
    endif()
    add_test(NAME larp-extension COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/larp-extension.ps1 $<TARGET_FILE:sixm-client> $<TARGET_FILE:sixm-larp>)
  endif()
endif()
if(SIXM_RUNTIME_ROOT AND WIN32)
  add_library(sixm-synth-consumer SHARED adapters/synthapp/consumer.cpp)
  target_include_directories(sixm-synth-consumer PRIVATE "${SIXM_RUNTIME_ROOT}/src/runtime/include")
  target_link_libraries(sixm-synth-consumer PRIVATE presentation transport)
  if(SIXM_WITH_MSIX)
    msix_copy_runtime_dlls(sixm-synth-consumer)
  endif()
  # A009: SynthApp + the real CEF UI host (C003 UI bridge) + SixM gameplay.
  set(SIXM_UI_HOST_DIR "" CACHE PATH "Folder with msix_cef_ui_host.exe (copied into this build, never run in place)")
  if(SIXM_UI_HOST_DIR)
    set(_uib "${SIXM_RUNTIME_ROOT}/src/runtime/ui_bridge")
    # The bridge is compiled from SIXM_RUNTIME_ROOT, which must have the UI overlay with its resource policy and the
    # serialised AppContainer folder grants (without which the second of two clients started together cannot load its UI host).
    file(STRINGS "${_uib}/src/sandbox.cpp" _rt_marker REGEX "msix\\.rt\\.ui\\.acl-grant")
    if(NOT _rt_marker OR NOT EXISTS "${_uib}/include/msix/runtime/ui_bridge/resource_policy.hpp")
      message(FATAL_ERROR "SIXM_RUNTIME_ROOT (${SIXM_RUNTIME_ROOT}) is too old: it has no UI overlay or no shared folder grants")
    endif()
    add_library(sixm-ui-bridge STATIC ${_uib}/src/sandbox.cpp ${_uib}/src/protocol.cpp ${_uib}/src/bridge.cpp ${_uib}/src/overlay.cpp)
    target_include_directories(sixm-ui-bridge PUBLIC "${_uib}/include" "${SIXM_RUNTIME_ROOT}/src/runtime/include")
    target_compile_definitions(sixm-ui-bridge PUBLIC UNICODE _UNICODE)
    target_compile_options(sixm-ui-bridge PRIVATE /utf-8 /W3)
    add_library(sixm-cef-gameplay SHARED adapters/synthapp/cef_gameplay.cpp adapters/ui/game_ui.cpp adapters/ui/container_acl.cpp)
    target_link_libraries(sixm-cef-gameplay PRIVATE sixm-ui-bridge presentation transport)
    target_compile_options(sixm-cef-gameplay PRIVATE /utf-8)
    # C010: the same UI (adapters/ui/game_ui) in an overlay over a windowed game host, driven by the client's
    # own session: sixm-client --login <credential> --ui-overlay <game pid>.
    target_sources(sixm-client PRIVATE client/ui_overlay.cpp adapters/ui/game_ui.cpp adapters/ui/container_acl.cpp)
    target_link_libraries(sixm-client PRIVATE sixm-ui-bridge)
    target_compile_definitions(sixm-client PRIVATE SIXM_UI_OVERLAY)
    if(SIXM_LARP_EXTENSION AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/client/phone_panel.cpp")
      set(SIXM_WEBVIEW2_SDK "$ENV{SIXM_WEBVIEW2_SDK}" CACHE PATH "Extracted Microsoft.Web.WebView2 NuGet package")
      if(NOT EXISTS "${SIXM_WEBVIEW2_SDK}/build/native/include/WebView2.h")
        include(FetchContent)
        FetchContent_Declare(sixm_webview
          URL https://api.nuget.org/v3-flatcontainer/microsoft.web.webview2/1.0.4370.26/microsoft.web.webview2.1.0.4370.26.nupkg
          URL_HASH SHA256=1C0DACAC84B70109B3FD42F90C53A0BA942ABC3A87590D7A4E0CCD86E4A06CF4
          TLS_VERIFY ON)
        FetchContent_MakeAvailable(sixm_webview)
        set(SIXM_WEBVIEW2_SDK "${sixm_webview_SOURCE_DIR}")
      endif()
      add_library(sixm-phone-panel STATIC client/phone_panel.cpp)
      target_include_directories(sixm-phone-panel PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}" "${SIXM_RUNTIME_ROOT}/src/runtime/ui_bridge/include"
        "${SIXM_WEBVIEW2_SDK}/build/native/include" "${SIXM_RUNTIME_ROOT}/src/runtime/include")
      target_compile_definitions(sixm-phone-panel PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX UNICODE _UNICODE)
      target_link_libraries(sixm-phone-panel PUBLIC "${SIXM_WEBVIEW2_SDK}/build/native/x64/WebView2LoaderStatic.lib" ole32 version shlwapi shell32 xinput9_1_0 windowscodecs)
      option(SIXM_HANDSET_LAB "Private VODKA texture probe (requires paired host and lab UI)" OFF)
      if(SIXM_HANDSET_LAB)
        target_sources(sixm-client PRIVATE client/handset_lab.cpp)
        target_link_libraries(sixm-client PRIVATE sixm-phone-panel)
        target_compile_definitions(sixm-client PRIVATE SIXM_HANDSET_LAB)
        target_compile_definitions(sixm-larp-callback PRIVATE SIXM_HANDSET_LAB)
        add_executable(phone-live-check EXCLUDE_FROM_ALL tests/phone_live.cpp)
        target_compile_definitions(phone-live-check PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX UNICODE _UNICODE)
        target_link_libraries(phone-live-check PRIVATE sixm-phone-panel)
        add_executable(phone-texture-check EXCLUDE_FROM_ALL tests/phone_texture.cpp)
        target_link_libraries(phone-texture-check PRIVATE d3d12 d3dcompiler dxgi)
      endif()
      add_executable(phone-panel-check tests/phone_panel.cpp)
      target_include_directories(phone-panel-check PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
      target_link_libraries(phone-panel-check PRIVATE sixm-phone-panel)
      add_test(NAME phone-panel COMMAND phone-panel-check)
      # Local-only browser test. The developer machine needs the WebView2 runtime.
      add_executable(phone-panel-browser-check EXCLUDE_FROM_ALL tests/phone_panel_browser.cpp)
      target_compile_definitions(phone-panel-browser-check PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX UNICODE _UNICODE)
      target_link_libraries(phone-panel-browser-check PRIVATE sixm-phone-panel)
      set(SIXM_LAUNCHER_SOURCE "" CACHE PATH "Optional paired launcher checkout for the phone grant integration test")
      if(SIXM_LAUNCHER_SOURCE)
        add_executable(phone-grant-check tests/phone_grant.cpp)
        target_include_directories(phone-grant-check PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" "${SIXM_LAUNCHER_SOURCE}/examples/ui/launcher")
        target_compile_definitions(phone-grant-check PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX UNICODE _UNICODE)
        add_test(NAME phone-grant COMMAND phone-grant-check)
      endif()
    endif()
    set_source_files_properties(client/ui_overlay.cpp adapters/ui/game_ui.cpp PROPERTIES COMPILE_OPTIONS /utf-8)
    # Server content: the pages a server sends, in UI hosts of their own (tests/client-ui-pages.py).
    add_executable(sixm-ui-pages-check tests/ui_pages_check.cpp adapters/ui/game_ui.cpp adapters/ui/container_acl.cpp)
    target_include_directories(sixm-ui-pages-check PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(sixm-ui-pages-check PRIVATE sixm-ui-bridge)
    target_compile_options(sixm-ui-pages-check PRIVATE /utf-8)
    add_test(NAME ui-page-never-loads COMMAND sixm-ui-pages-check --no-load "${CMAKE_CURRENT_BINARY_DIR}/page-never-loads")
    # A page's folder that Windows does not let its UI host read. With MSix's synthetic_ui_peer.exe as SIXM_UI_PEER, that process
    # reads the page inside a real AppContainer (no CEF, no window).
    add_executable(sixm-ui-page-folders-test tests/ui_page_folders.cpp adapters/ui/game_ui.cpp adapters/ui/container_acl.cpp)
    target_include_directories(sixm-ui-page-folders-test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(sixm-ui-page-folders-test PRIVATE sixm-ui-bridge transport)
    target_compile_options(sixm-ui-page-folders-test PRIVATE /utf-8)
    set(SIXM_UI_PEER "" CACHE FILEPATH "synthetic_ui_peer.exe of the MSix runtime for ui-page-folders")
    add_test(NAME ui-page-folders COMMAND sixm-ui-page-folders-test "${CMAKE_CURRENT_BINARY_DIR}/page-folders" ${SIXM_UI_PEER})
    if(SIXM_WITH_GAMEPLAY AND msix_gameplay_VERSION VERSION_GREATER_EQUAL 0.4)
      set(SIXM_CREATOR_RESOURCE_DIR "" CACHE PATH "B010 examples/ui/resources/character for a host packaged with legacy UI")
      set(_creator_source_args)
      set(_online_menu_copy)
      if(SIXM_CREATOR_RESOURCE_DIR)
        list(APPEND _creator_source_args -CharacterResource "${SIXM_CREATOR_RESOURCE_DIR}")
        get_filename_component(_ui_resources "${SIXM_CREATOR_RESOURCE_DIR}" DIRECTORY)
        if(EXISTS "${_ui_resources}/online/api.json")
          set(_online_menu_copy
            COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:sixm-cef-gameplay>/ui_host/ui/online"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different)
          foreach(file IN ITEMS api.json manifest.json menu.js index.html online.css online-state.js)
            list(APPEND _online_menu_copy "${_ui_resources}/online/${file}")
          endforeach()
          list(APPEND _online_menu_copy "$<TARGET_FILE_DIR:sixm-cef-gameplay>/ui_host/ui/online/")
        endif()
        # SixM Online overlay: the lobby chat and the session HUD and notices, from the same UI checkout. The F8
        # menu is the in-game SixM Menu now (SixMMenu.asi): the old overlay page (freeroam) is no longer staged.
        # The UI host and the client forward only methods listed in this table.
        if(EXISTS "${_ui_resources}/../demo_api.json")
          list(APPEND _online_menu_copy COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_ui_resources}/../demo_api.json" "$<TARGET_FILE_DIR:sixm-cef-gameplay>/ui_host/ui/demo_api.json")
        endif()
        foreach(_page IN ITEMS chat hud notifications players)
          if(EXISTS "${_ui_resources}/${_page}/manifest.json")
            list(APPEND _online_menu_copy COMMAND ${CMAKE_COMMAND} -E copy_directory "${_ui_resources}/${_page}" "$<TARGET_FILE_DIR:sixm-cef-gameplay>/ui_host/ui/${_page}")
          endif()
        endforeach()
        if(BUILD_TESTING)
          add_test(NAME creator-package COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/creator-package.ps1" -UiRoot "$<TARGET_FILE_DIR:sixm-cef-gameplay>/ui_host/ui" ${_creator_source_args})
        endif()
      endif()
      # Both the plugin-only and full client builds must finish with the reviewed creator.
      # Stage the CEF resources and bind the character API in one ordered operation.
      add_custom_target(sixm-creator-binding
        COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different "${SIXM_UI_HOST_DIR}" "$<TARGET_FILE_DIR:sixm-cef-gameplay>/ui_host"
        ${_online_menu_copy}
        COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File "${CMAKE_CURRENT_SOURCE_DIR}/sdk/ui/character/Install-CreatorBinding.ps1"
                -UiRoot "$<TARGET_FILE_DIR:sixm-cef-gameplay>/ui_host/ui" ${_creator_source_args}
        VERBATIM)
      add_dependencies(sixm-cef-gameplay sixm-creator-binding)
      add_dependencies(sixm-client sixm-cef-gameplay)
    else()
      add_custom_command(TARGET sixm-cef-gameplay POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different "${SIXM_UI_HOST_DIR}" "$<TARGET_FILE_DIR:sixm-cef-gameplay>/ui_host" VERBATIM)
    endif()
    add_dependencies(sixm-client sixm-cef-gameplay) # its build step copies ui_host beside the client
    if(BUILD_TESTING AND SIXM_WITH_GAMEPLAY)
      add_test(NAME cef-gameplay COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/cef-gameplay.ps1 $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client>
        $<TARGET_FILE:sixm-cef-gameplay> "${SIXM_SYNTH_BIN}/$<CONFIG>")
      set_tests_properties(cef-gameplay PROPERTIES TIMEOUT 600 LABELS "cef;gpu")
      # C005: two combined clients (A011 remote players + A009 CEF gameplay) on one server.
      add_test(NAME c005-two-clients COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/c005-two-clients.ps1 $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client>
        $<TARGET_FILE:sixm-cef-gameplay> "${SIXM_SYNTH_BIN}/$<CONFIG>")
      set_tests_properties(c005-two-clients PROPERTIES TIMEOUT 900 LABELS "cef;gpu")
      # C010: the in-game UI in an overlay over a windowed game host, through the client's own session.
      add_test(NAME c010-ingame-ui COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/c010-ingame-ui.ps1 $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client>
        "${SIXM_SYNTH_BIN}/$<CONFIG>")
      # Other fixtures open processes that can change foreground ownership before controller input arrives.
      set_tests_properties(c010-ingame-ui PROPERTIES TIMEOUT 600 LABELS "cef;gpu;desktop" RUN_SERIAL TRUE)
    endif()
  endif()
  if(BUILD_TESTING)
    set(SIXM_SYNTH_BIN "${SIXM_RUNTIME_ROOT}/build/runtime/bin" CACHE PATH "SynthApp bin directory with per-configuration folders")
    add_test(NAME synthapp-two-clients COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/synthapp.ps1 $<TARGET_FILE:sixm-server>
      $<TARGET_FILE:sixm-synth-consumer> "${SIXM_SYNTH_BIN}/$<CONFIG>")
    add_test(NAME synthapp-interrupted-lifecycle COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/synthapp.ps1 $<TARGET_FILE:sixm-server>
      $<TARGET_FILE:sixm-synth-consumer> "${SIXM_SYNTH_BIN}/$<CONFIG>" -Interruptions)
    set_tests_properties(synthapp-two-clients PROPERTIES TIMEOUT 35)
  endif()
endif()
if(BUILD_TESTING)
  add_executable(adapter-validation tests/adapter_validation.cpp adapters/mock/marker.cpp client/replicas.cpp)
  target_link_libraries(adapter-validation PRIVATE domain)
  foreach(profile IN ITEMS marker limited synthetic-host local-observation world-reload)
    add_test(NAME adapter-validation-${profile} COMMAND adapter-validation ${profile})
  endforeach()
  if(SIXM_WITH_GAMEPLAY)
    # A011: join-token verification and a development token issuer for the end-to-end tests.
    foreach(target IN ITEMS auth-tests sixm-auth-dev)
      if(target STREQUAL "auth-tests")
        add_executable(${target} tests/auth_tests.cpp server/auth.cpp shared/http.cpp)
      else()
        add_executable(${target} tools/auth-dev/main.cpp server/auth.cpp shared/http.cpp)
      endif()
      target_link_libraries(${target} PRIVATE domain transport msix::server)
      msix_server_copy_runtime_dlls(${target})
    endforeach()
    add_test(NAME auth-tokens COMMAND auth-tests ${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/better-auth)
    if(WIN32)
      add_test(NAME auth-e2e COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/auth-e2e.ps1 $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client>
        $<TARGET_FILE:sixm-auth-dev> $<TARGET_FILE:sixm-directory>)
      set_tests_properties(auth-e2e PROPERTIES TIMEOUT 180)
      set(SIXM_WSL_SERVER "" CACHE STRING "Linux path of a sixm-server built in WSL2 (enables linux-interop and auth-interop)")
      if(SIXM_WSL_SERVER)
        add_test(NAME auth-interop COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File
          ${CMAKE_CURRENT_SOURCE_DIR}/tests/auth-interop.ps1 $<TARGET_FILE:sixm-client> ${SIXM_WSL_SERVER})
        set_tests_properties(auth-interop PROPERTIES TIMEOUT 180 LABELS wsl RUN_SERIAL TRUE)
      endif()
    endif()
  endif()
  add_executable(core-tests tests/core.cpp tests/voice_relay_tests.cpp)
  target_link_libraries(core-tests PRIVATE world presentation transport)
  add_executable(flight-sync-tests tests/flight_sync.cpp)
  target_link_libraries(flight-sync-tests PRIVATE world presentation)
  add_test(NAME flight-sync COMMAND flight-sync-tests)
  add_executable(hoverbike-tests tests/hoverbike.cpp)  # Skyhook: the pure flight model (shared/hoverbike.hpp)
  target_include_directories(hoverbike-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
  add_test(NAME hoverbike COMMAND hoverbike-tests)
  add_executable(hoverbike-sync-tests tests/hoverbike_sync.cpp)  # Skyhook over the wire, 32 riders and 64 players
  target_link_libraries(hoverbike-sync-tests PRIVATE world presentation)
  add_test(NAME hoverbike-sync COMMAND hoverbike-sync-tests)
  add_test(NAME visibility-watch COMMAND core-tests visibility-watch)  # nothing the game module shows stays hidden
  add_test(NAME link-deadline COMMAND core-tests link-deadline)  # a slow client start never counts against the server
  add_test(NAME resume-plan COMMAND core-tests resume-plan)  # a refused resume never sends the player to the spawn first
  add_test(NAME early-hello COMMAND core-tests early-hello)  # 0.2.43: the hello leaves before the client's slow start
  add_test(NAME server-notices COMMAND core-tests server-notices)  # 0.2.41.1: update required, restart notices, closing reason
  add_test(NAME discord-presence COMMAND core-tests discord-presence)  # Discord Rich Presence and gameplay.toml [presence]
  add_test(NAME open-places COMMAND core-tests open-places)  # [world] open_places: the same open places for every player
  if(SIXM_WITH_VOICE)  # the Opus engine with synthetic audio (no device)
    target_sources(core-tests PRIVATE tests/voice_engine_tests.cpp)
    target_link_libraries(core-tests PRIVATE sixm-voice)
    add_test(NAME voice-engine COMMAND core-tests voice-engine)
  endif()
  if(SIXM_LARP_EXTENSION)
    target_sources(core-tests PRIVATE adapters/larp/native_frontend.cpp tests/native_frontend.cpp
      tests/native_session_client.cpp tests/native_pause_page.cpp tests/live_pause.cpp tests/body_shape.cpp
      tests/model_looks.cpp tests/home_door.cpp tests/native_phone.cpp tests/car_parts.cpp)
    target_link_libraries(core-tests PRIVATE bcrypt)
    target_include_directories(core-tests PRIVATE "${SIXM_RUNTIME_ROOT}/src/runtime/include")
    target_compile_definitions(core-tests PRIVATE SIXM_TEST_LARP_CHANNEL)
    target_include_directories(flight-sync-tests PRIVATE "${SIXM_RUNTIME_ROOT}/src/runtime/include")
    target_compile_definitions(flight-sync-tests PRIVATE SIXM_TEST_LARP_CHANNEL)
    add_test(NAME larp-mailbox COMMAND core-tests larp-mailbox)
    add_test(NAME vehicle-exit-watch COMMAND core-tests vehicle-exit-watch)  # 0.2.41: get out when the game lost the car
    add_test(NAME vehicle-seat-claim COMMAND core-tests vehicle-seat-claim)  # 0.2.41: riding together (claims, held riders)
    add_test(NAME vehicle-follow COMMAND core-tests vehicle-follow)  # 0.2.41.1: remote cars every frame, held mailboxes
    add_test(NAME vehicle-follow-air COMMAND core-tests vehicle-follow-air)  # smooth sync C: aircraft mode
    add_test(NAME native-frontend-contract COMMAND core-tests native-frontend-contract)
    add_test(NAME native-pause-page COMMAND core-tests native-pause-page)  # values of the native Current Session page
    add_test(NAME native-phone COMMAND core-tests native-phone)  # the SixM app on the game's phone: model, relay, records
    add_test(NAME live-pause COMMAND core-tests live-pause)  # the pause menu leaves the world running (live_pause.hpp)
    add_test(NAME home-door COMMAND core-tests home-door)  # apartment doors: safe interior load, server moves, fallback
    add_test(NAME body-shape COMMAND core-tests body-shape)  # Body Fat and Muscle: gate, store chain, formulas, keeper
    add_test(NAME ped-personality COMMAND core-tests ped-personality)  # 0.2.42: creator bodies get the lead's personality
    add_test(NAME car-parts COMMAND core-tests car-parts)  # 0.2.47: parts changed on a car nobody sees never crash the game
    add_test(NAME model-looks COMMAND core-tests model-looks)  # outfits: gate, look choice, dressing, wardrobe, catalogue
    add_test(NAME session-status COMMAND core-tests session-status)  # C016
    add_test(NAME presentation COMMAND core-tests presentation)  # SixM Online native-first presentation
    add_test(NAME vehicle-look-client COMMAND core-tests vehicle-look-client)  # 0.2.43: car looks between server, client and game
    # 0.2.47: the client's own check of a placement (LiveAdapter, sixm-larp.dll) against a stand-in for the game in the same
    # process, over the real mailboxes and with the game module's order of steps (FarSteps).
    add_executable(placement-tests tests/placement_tests.cpp adapters/larp/client_check.cpp)
    target_include_directories(placement-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} "${SIXM_RUNTIME_ROOT}/src/runtime/include")
    target_link_libraries(placement-tests PRIVATE presentation transport bcrypt)
    add_dependencies(placement-tests sixm-larp)
    add_test(NAME placement-answer COMMAND placement-tests $<TARGET_FILE:sixm-larp>)
    # SixM Heroes: the cape cloth (a prototype, shared/hero_cape.hpp).
    add_executable(hero-cape-tests tests/hero_cape.cpp)
    target_include_directories(hero-cape-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    add_test(NAME hero-cape COMMAND hero-cape-tests)
    # SixM Menu (F8, SixMMenu.asi): the menu <-> client records, the client's relay, Settings > Voice's record and the
    # Vehicle Spawner's list against the server's catalogue.
    add_executable(menu-tests tests/menu_tests.cpp)
    target_include_directories(menu-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} "${SIXM_RUNTIME_ROOT}/src/runtime/include")
    target_link_libraries(menu-tests PRIVATE transport)
    foreach(suite IN ITEMS wire relay voice online homes keys create creator creator-detail creator-pieces creator-leave creator-autosave look-join social missions heroes race races pages first-person quit players join-off policy)
      add_test(NAME menu-${suite} COMMAND menu-tests ${suite})
    endforeach()
    # SixM Online minigolf: the server's events into the game module's record, the putt report and its command, the
    # client's relay over the real records, the putt's game-free parts and the F8 menu's minigolf requests.
    add_executable(golf-tests tests/golf_tests.cpp)
    target_include_directories(golf-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} "${SIXM_RUNTIME_ROOT}/src/runtime/include")
    target_link_libraries(golf-tests PRIVATE transport)
    foreach(suite IN ITEMS events command relay putt menu)
      add_test(NAME golf-${suite} COMMAND golf-tests ${suite})
    endforeach()
    # SixM Online pool (online.pool): the records, the table frame and angles every game computes alike, the shot
    # watch, the client's commands, the server's match event and the client's relay.
    add_executable(pool-tests tests/pool_tests.cpp)
    target_include_directories(pool-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} "${SIXM_RUNTIME_ROOT}/src/runtime/include")
    target_link_libraries(pool-tests PRIVATE transport)
    foreach(suite IN ITEMS records frame angles pocketed watch commands events relay near prompt)
      add_test(NAME pool-${suite} COMMAND pool-tests ${suite})
    endforeach()
    # SixM Online furniture (online.furniture): the records, the editor's maths (the cursor's ray, piece boxes, the home's
    # zone, the fly camera, what to create, move and delete), the layout's parts, the H request and the page's input.
    add_executable(furniture-tests tests/furniture_tests.cpp)
    target_include_directories(furniture-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} "${SIXM_RUNTIME_ROOT}/src/runtime/include")
    target_link_libraries(furniture-tests PRIVATE transport)
    foreach(suite IN ITEMS records angles ray boxes zone camera plan events assemble relay page)
      add_test(NAME furniture-${suite} COMMAND furniture-tests ${suite})
    endforeach()
    # SixM Builder (online.builder): the house document (canonical text, rooms, issues, the count) against the fixtures the page and the
    # server use too, and the pieces a house is made of.
    add_executable(house-plan-tests tests/house_plan_tests.cpp)
    target_include_directories(house-plan-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} "${SIXM_RUNTIME_ROOT}/src/runtime/include")
    target_link_libraries(house-plan-tests PRIVATE transport)
    foreach(suite IN ITEMS fixtures hostile angles kit walls openings floors porch doors count)
      add_test(NAME house-plan-${suite} COMMAND house-plan-tests ${suite} ${CMAKE_CURRENT_SOURCE_DIR}/tests/data/house_plans)
    endforeach()
    # What crosses between the server, the client, the game and the builder's page, and where things are on the screen.
    add_executable(house-relay-tests tests/house_relay_tests.cpp)
    target_include_directories(house-relay-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} "${SIXM_RUNTIME_ROOT}/src/runtime/include")
    target_link_libraries(house-relay-tests PRIVATE transport)
    foreach(suite IN ITEMS places eye wall lines ground keep clear events texts doors page answer)
      add_test(NAME house-relay-${suite} COMMAND house-relay-tests ${suite})
    endforeach()
    # SixM Arcade, the game's side: the stage as objects, the player on every way in and out (adapters/larp/arena_*.hpp).
    add_executable(arena-game-tests tests/arena_game_tests.cpp)
    target_include_directories(arena-game-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} "${SIXM_RUNTIME_ROOT}/src/runtime/include")
    target_link_libraries(arena-game-tests PRIVATE transport)
    add_test(NAME arena-game COMMAND arena-game-tests)
    # What a test player does by itself in an arena (--arena-bot, client/arena_brain.hpp).
    add_executable(arena-brain-tests tests/arena_brain_tests.cpp)
    target_include_directories(arena-brain-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(arena-brain-tests PRIVATE transport)
    add_test(NAME arena-brain COMMAND arena-brain-tests)
    # SixM Online's game-drawn HUD: panel, session card, key hint, microphone images, failure reasons, key bindings,
    # the minimap keeper.
    add_executable(hud-tests tests/hud_tests.cpp)
    target_include_directories(hud-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} "${SIXM_RUNTIME_ROOT}/src/runtime/include")
    target_link_libraries(hud-tests PRIVATE transport)
    add_test(NAME hud-words COMMAND hud-tests words ${CMAKE_CURRENT_SOURCE_DIR})  # online.texts: a server's own words
    foreach(suite IN ITEMS panel card icons failure bindings link tags minimap stuck)
      add_test(NAME hud-${suite} COMMAND hud-tests ${suite})
    endforeach()
    # The race chevrons (presenter_text.hpp, after 0.2.42.3): steady, small, placed and sized from each frame's projection.
    add_executable(race-arrows-tests tests/race_arrows_tests.cpp)
    target_include_directories(race-arrows-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} "${SIXM_RUNTIME_ROOT}/src/runtime/include")
    target_link_libraries(race-arrows-tests PRIVATE transport dwrite)
    foreach(suite IN ITEMS steady size smooth overlap frame budget circle flicker grid checkpoint gate)
      add_test(NAME race-arrows-${suite} COMMAND race-arrows-tests ${suite})
    endforeach()
    # SixM Online name tags and emotes (online.social): records, the client's parsing of the server's events, the game
    # module's name tag reach and replica holds, the record's channel.
    add_executable(social-tests tests/social_tests.cpp)
    target_include_directories(social-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} "${SIXM_RUNTIME_ROOT}/src/runtime/include")
    target_link_libraries(social-tests PRIVATE transport)
    foreach(suite IN ITEMS records client gate channel cancel lookup)
      add_test(NAME social-${suite} COMMAND social-tests ${suite})
    endforeach()
    # The HUD preview (tools/hud-preview): renders the game-drawn UI to PNG headless, for design review; the test
    # renders every state once at 720p.
    add_executable(hud-preview tools/hud-preview/hud_preview.cpp)
    target_include_directories(hud-preview PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} "${SIXM_RUNTIME_ROOT}/src/runtime/include")
    target_link_libraries(hud-preview PRIVATE transport d2d1 dwrite windowscodecs ole32)
    # states() holds a whole PresentationRecord per picture: past the default 1 MB since the record has 256 map blips.
    if(MSVC)
        target_link_options(hud-preview PRIVATE /STACK:8388608)
    endif()
    add_test(NAME hud-preview COMMAND hud-preview ${CMAKE_CURRENT_BINARY_DIR}/hud-preview --sizes 1280x720)
    # Words in the middle of their boxes, measured in drawn pixels at every screen size (hud_check.hpp).
    add_test(NAME hud-boxes COMMAND hud-preview ${CMAKE_CURRENT_BINARY_DIR}/hud-boxes --check
             --sizes 1280x720,1366x768,1920x1080,1920x1200,2560x1440,3840x2160,3440x1440,5120x1440)
    add_test(NAME menu-catalogue COMMAND menu-tests catalogue ${CMAKE_CURRENT_SOURCE_DIR})
    # SixM Online character creator: the generated people against the server config and the appearance catalogue.
    add_test(NAME menu-creator-catalogue COMMAND menu-tests creator-catalogue ${CMAKE_CURRENT_SOURCE_DIR})
    # The SixM Menu's emotes are all in online.social's config.toml.
    add_test(NAME menu-social-config COMMAND menu-tests social-config ${CMAKE_CURRENT_SOURCE_DIR})
  endif()
  if(WIN32 AND SIXM_LARP_EXTENSION)
    # Game module performance (adapters/larp): the per-subsystem frame timer, cached HUD text widths, the heat
    # search budget and the cost of each host call, measured headlessly (docs/PERFORMANCE.md).
    add_executable(perf-tests tests/perf_tests.cpp)
    target_include_directories(perf-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} "${SIXM_RUNTIME_ROOT}/src/runtime/include")
    target_link_libraries(perf-tests PRIVATE dwrite)
    foreach(suite IN ITEMS frame-cost deferred-log hud-width heat-budget host-calls xinput draw-tally)
      add_test(NAME perf-${suite} COMMAND perf-tests ${suite})
    endforeach()
  endif()
  # SixM Online crime and combat: shared wanted level, hit rules, regeneration, respawn points and items
  # (server/combat_rules.hpp), and the game module's side of it (adapters/larp/combat_*.hpp, shared/presentation.hpp).
  add_executable(combat-tests tests/combat_tests.cpp)
  target_include_directories(combat-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
  set(SIXM_COMBAT_SUITES wanted wanted-grief wanted-rate wanted-late wanted-raise hits hit-validation melee teleport player-shield spawn-protection regen respawn items loot wallet-mirror pocket-limit wallet-seed wallet-sync wallet-spends pvp-protection pvp-guard crime-witness melee-gate pvp-fight rise-routing npc-rate npc-hit-forward)
  if(SIXM_LARP_EXTENSION)
    target_include_directories(combat-tests PRIVATE "${SIXM_RUNTIME_ROOT}/src/runtime/include")
    target_compile_definitions(combat-tests PRIVATE SIXM_TEST_LARP_CHANNEL)
    list(APPEND SIXM_COMBAT_SUITES presentation client-reports loot-reports wallet-reports robbery-reports)
  endif()
  foreach(suite IN LISTS SIXM_COMBAT_SUITES)
    add_test(NAME combat-${suite} COMMAND combat-tests ${suite})
  endforeach()
  # 0.2.43 r4: the pocket limit's record reader and its diagnostics over a fake item manager (adapters/larp/native_cash.hpp).
  if(WIN32)
    add_executable(pocket-record-tests tests/pocket_record_tests.cpp)
    target_include_directories(pocket-record-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    add_test(NAME combat-pocket-record COMMAND pocket-record-tests pocket-record)
  endif()
  # 0.2.43 r3 review: limits on connections before login (server/prelogin_limits.hpp; the server's side in loopback).
  add_executable(prelogin-tests tests/prelogin_tests.cpp)
  target_include_directories(prelogin-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
  foreach(suite IN ITEMS address-limit silent-eviction held-inputs)
    add_test(NAME prelogin-${suite} COMMAND prelogin-tests ${suite})
  endforeach()
  # Which logins the account service is asked about, and how often (server/login_checks.hpp).
  add_executable(login-checks-tests tests/login_checks_tests.cpp)
  target_include_directories(login-checks-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
  foreach(suite IN ITEMS allowance addresses answers standing)
    add_test(NAME login-checks-${suite} COMMAND login-checks-tests ${suite})
  endforeach()
  # Contact between players (0.2.43 fix): only punches and kicks between players, nobody pushed over, the victim's flinch
  # (adapters/larp/player_contact.hpp; the client's side in shared/presentation.hpp).
  add_executable(player-contact-tests tests/player_contact_tests.cpp)
  target_include_directories(player-contact-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
  set(SIXM_CONTACT_SUITES rules replica-book local-guard paired struck)
  if(SIXM_LARP_EXTENSION)
    target_include_directories(player-contact-tests PRIVATE "${SIXM_RUNTIME_ROOT}/src/runtime/include")
    target_compile_definitions(player-contact-tests PRIVATE SIXM_TEST_LARP_CHANNEL)
    list(APPEND SIXM_CONTACT_SUITES presentation)
  endif()
  foreach(suite IN LISTS SIXM_CONTACT_SUITES)
    add_test(NAME player-contact-${suite} COMMAND player-contact-tests ${suite})
  endforeach()
  # SixM Online lobby chat, the client's side (0.2.41): the session's history for the chat page, text cleaning, the chat
  # log on the player's PC, the keys an open chat keeps, and the text wrapping of every SixM-drawn box
  # (shared/chat_history.hpp, shared/chat_log.hpp, shared/text_wrap.hpp).
  if(EXISTS "${SIXM_RUNTIME_ROOT}/src/runtime/include/msix/runtime/sdk/json.hpp")
    add_executable(chat-tests tests/chat_tests.cpp)
    target_include_directories(chat-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} "${SIXM_RUNTIME_ROOT}/src/runtime/include")
    target_compile_options(chat-tests PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)
    foreach(suite IN ITEMS clean parse history log-lines log-files keys wrap feed box-edit box-recall box-keys box-records page-input host-echo input-hold page-open command-keys talk-key)
      add_test(NAME chat-${suite} COMMAND chat-tests ${suite})
    endforeach()
  endif()
  # Weapon sync (0.2.43): tag 12 and weaponCapability, the server's checks and
  # forwarding (server/weapon_rules.hpp), the client's readers and the viewer's planner and damage guard
  # (adapters/larp/weapon_observation.hpp, remote_weapons.hpp); pure logic, every platform.
  add_executable(weapon-tests tests/weapon_tests.cpp)
  target_link_libraries(weapon-tests PRIVATE world presentation)
  foreach(suite IN ITEMS codec quantise counters rules forwarding cross-check reports replicas planner damage-guard)
    add_test(NAME weapon-${suite} COMMAND weapon-tests ${suite})
  endforeach()
  # SixM Online player list: the client's ping report and the server's book (server/player_status.hpp).
  add_executable(player-status-tests tests/player_status_tests.cpp)
  target_include_directories(player-status-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
  add_test(NAME player-status COMMAND player-status-tests)
  # Smooth sync (0.2.43): the game module's per-frame follow of remote players (adapters/larp/ped_follow.hpp) against a
  # simulated network, client and ped at 60/45/144 fps; pure logic, every platform.
  # Shared world (0.2.43): the server entity registry, interest and send scheduling (server/entity_registry.hpp).
  # SixM Arcade: the arena rules the server and every game share (shared/arena.hpp).
  add_executable(arena-tests tests/arena_tests.cpp)
  target_include_directories(arena-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
  add_test(NAME arena COMMAND arena-tests)
  # ...and what the server and a game say to each other about it (shared/arena_wire.hpp, shared/arena_stage.hpp).
  add_executable(arena-wire-tests tests/arena_wire_tests.cpp)
  target_include_directories(arena-wire-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
  add_test(NAME arena-wire COMMAND arena-wire-tests)
  # ...and one arena as the server runs it: falls, steps, shoves, crashes, walls of light (server/arena.hpp).
  add_executable(arena-server-tests tests/arena_server_tests.cpp)
  target_include_directories(arena-server-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
  add_test(NAME arena-server COMMAND arena-server-tests)
  # ...and how an AI player stands, walks, jumps, is thrown and drives on it (server/arena_ai_body.hpp).
  add_executable(arena-ai-tests tests/arena_ai_tests.cpp)
  target_include_directories(arena-ai-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
  add_test(NAME arena-ai COMMAND arena-ai-tests)
  add_executable(entity-registry-tests tests/entity_registry.cpp)
  target_include_directories(entity-registry-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
  target_link_libraries(entity-registry-tests PRIVATE protocol)
  foreach(suite IN ITEMS spawn samples claims migration driver caps interest scheduler population codec wire parked-policy traffic traffic-codec traffic-wire traffic-paint winter standing open-world world-sync world-sync-wire churn traffic-zero prewarm landing dead-zone persistence marina crowded busy-square crossing nearby motion-shares road-ahead street-stays motion-lanes keep-out)
    add_test(NAME entity-registry-${suite} COMMAND entity-registry-tests ${suite})
  endforeach()
  add_executable(traffic-street-tests tests/traffic_street.cpp)
  target_include_directories(traffic-street-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
  add_test(NAME traffic-street COMMAND traffic-street-tests)
  # Shared police and NPC sites (0.2.43): server/police.hpp, server/population_sites.hpp, tag 15, the npcs.* API.
  add_executable(police-sites-tests tests/police_sites.cpp)
  target_include_directories(police-sites-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
  target_link_libraries(police-sites-tests PRIVATE protocol)
  foreach(suite IN ITEMS sticky police_spawn police_scale sites zones behaviour codec wire police_arrest ped_budget police_slots)
    add_test(NAME police-sites-${suite} COMMAND police-sites-tests ${suite})
  endforeach()
  # People who drive for a script: server/npc_drivers.hpp, tag 27, PopulationWorld without a street, the module's rules.
  add_executable(npc-drivers-tests tests/npc_drivers.cpp)
  target_include_directories(npc-drivers-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
  target_link_libraries(npc-drivers-tests PRIVATE protocol)
  foreach(suite IN ITEMS codec orders world taken limits module)
    add_test(NAME npc-drivers-${suite} COMMAND npc-drivers-tests ${suite})
  endforeach()
  # Shared world v1 (feature/shared-world-v1): NPC combat, in-place hand-over (tag 254), adopted robbery clerks, crew
  # dispatch; server, client relay and the game module's rules (tests/shared_world_v1.cpp).
  add_executable(shared-world-v1-tests tests/shared_world_v1.cpp)
  target_include_directories(shared-world-v1-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
  target_link_libraries(shared-world-v1-tests PRIVATE protocol)
  foreach(suite IN ITEMS registry combat combat-wire placed handover clerk crew client game merge review order grace crossing-driver)
    add_test(NAME shared-world-v1-${suite} COMMAND shared-world-v1-tests ${suite})
  endforeach()
  # Smooth sync steps 5-10 (DESIGN-SMOOTH-SYNC 3B-3F): tag 11 and pose batches, the server's player samples, interest and
  # send rates, the viewer's curve through velocities, the game's per-frame velocity, and a 32-player bandwidth bench.
  # Player states (0.2.44, shared/player_state.hpp): tag 19 and playerStateCapability, the server's checks and forwarding
  # (server/player_states.hpp), the carry agreement and the sender's cadence, the client's replicas, held markers through
  # a body change or a respawn (World::hold/resume), and the viewer's replica state machine (adapters/larp/replica_states.hpp).
  add_executable(player-states-tests tests/player_states.cpp)
  target_include_directories(player-states-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
  target_link_libraries(player-states-tests PRIVATE world presentation)
  foreach(suite IN ITEMS codec rules pairs held replicas machine channel tags)
    add_test(NAME player-states-${suite} COMMAND player-states-tests ${suite})
  endforeach()
  # 0.2.43 shared robbery world state (shared/robbery_world.hpp, server/robbery_world.hpp, robberyWorldCapability): the wire
  # texts, the server's checks, first wins, interest and late joiners, resets, charges; with the Larp extension the client's
  # notices, parts, game frame and the game module's ring (adapters/larp/robbery_world_channel.hpp).
  add_executable(robbery-world-tests tests/robbery_world.cpp)
  target_include_directories(robbery-world-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
  target_link_libraries(robbery-world-tests PRIVATE protocol)
  set(SIXM_ROBBERY_WORLD_SUITES codec rules interest reset charges five)
  if(SIXM_LARP_EXTENSION)
    target_include_directories(robbery-world-tests PRIVATE "${SIXM_RUNTIME_ROOT}/src/runtime/include")
    target_compile_definitions(robbery-world-tests PRIVATE SIXM_TEST_LARP_CHANNEL)
    list(APPEND SIXM_ROBBERY_WORLD_SUITES client charge-fx)
  endif()
  foreach(suite IN LISTS SIXM_ROBBERY_WORLD_SUITES)
    add_test(NAME robbery-world-${suite} COMMAND robbery-world-tests ${suite})
  endforeach()
  add_executable(smooth-sync-tests tests/smooth_sync.cpp)
  target_include_directories(smooth-sync-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
  target_link_libraries(smooth-sync-tests PRIVATE world presentation)
  foreach(suite IN ITEMS codec world-sample observe-options scheduler replicas motion-estimate bench)
    add_test(NAME smooth-sync-${suite} COMMAND smooth-sync-tests ${suite})
  endforeach()
  # Player sync end to end (tests/sync_chain.cpp): one player's movement through the real code of every hop (the game's
  # velocity estimate, the client's sample cadence, World::sample/step, the rate scheduler, RenderClock, Replicas,
  # PedFollow) against the ground truth: late and held passes, position and speed error, freezes, glide. "gate" fails
  # when the chain falls back to the 0.2.45 numbers; "baseline", "fixed" and "matrix" print the tables.
  add_executable(sync-chain-tests tests/sync_chain.cpp)
  target_include_directories(sync-chain-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
  target_link_libraries(sync-chain-tests PRIVATE world presentation)
  foreach(suite IN ITEMS gate stalls timing together alone flight)
    add_test(NAME sync-chain-${suite} COMMAND sync-chain-tests ${suite})
  endforeach()
  # The server's people and cars end to end (tests/world_chain.cpp): the owner game's report cadence, the owner client's
  # poll, the server's record limit and relay time, the viewer's pose time and the smoothers, against the ground truth.
  # "gate" fails when the chain falls back to the 0.2.46 numbers; "table", "ablate" and "rest" print the tables.
  add_executable(world-chain-tests tests/world_chain.cpp)
  target_include_directories(world-chain-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
  target_link_libraries(world-chain-tests PRIVATE protocol)
  foreach(suite IN ITEMS units records cost mixed-versions gate late-ticks stall-events handovers)
    add_test(NAME world-chain-${suite} COMMAND world-chain-tests ${suite})
  endforeach()
  add_executable(ped-follow-tests tests/ped_follow.cpp)
  target_include_directories(ped-follow-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
  foreach(suite IN ITEMS steady stops turn circle mixed snap fast retarget world-walk)
    add_test(NAME ped-follow-${suite} COMMAND ped-follow-tests ${suite})
  endforeach()
  # One of the game's animation clips on a ped (adapters/larp/scripted_anim.hpp): the parameter blocks, loading, playing,
  # every way it can fail, and the lines of the in-game test file.
  add_executable(scripted-anim-tests tests/scripted_anim.cpp)
  target_include_directories(scripted-anim-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
  foreach(suite IN ITEMS block player script clips pose)
    add_test(NAME scripted-anim-${suite} COMMAND scripted-anim-tests ${suite})
  endforeach()
  # SixM Heroes: our own body poses on the game's skeleton (adapters/larp/hero_skeleton.hpp, hero_pose_game.hpp): the fit to
  # rigs made in different ways, blending, refusals, the animation frame, the table the game's threads read, and all of it on a
  # made-up game image.
  add_executable(hero-pose-engine-tests tests/hero_pose_engine.cpp)
  target_include_directories(hero-pose-engine-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
  if(NOT WIN32)
    find_package(Threads REQUIRED)
    target_link_libraries(hero-pose-engine-tests PRIVATE Threads::Threads)
  endif()
  foreach(suite IN ITEMS fit blend refuse frame bodies moves trouble)
    add_test(NAME hero-pose-engine-${suite} COMMAND hero-pose-engine-tests ${suite})
  endforeach()
  if(WIN32)
    foreach(suite IN ITEMS game failsafe)
      add_test(NAME hero-pose-engine-${suite} COMMAND hero-pose-engine-tests ${suite})
    endforeach()
  endif()
  # 0.2.43 smooth replicas: server NPCs', traffic's and player cars' targets without the sample-arrival jumps, the NPC
  # follow order under the frame budget, the client's NPC velocity window and the NPC dress hold
  # (adapters/larp/replica_smoothing.hpp, client/npc_entities.hpp, adapters/larp/remote_lease.hpp).
  add_executable(replica-smoothing-tests tests/replica_smoothing.cpp)
  target_include_directories(replica-smoothing-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
  target_link_libraries(replica-smoothing-tests PRIVATE protocol)
  foreach(suite IN ITEMS blocks steady snaps yaw order window dress)
    add_test(NAME replica-smoothing-${suite} COMMAND replica-smoothing-tests ${suite})
  endforeach()
  # 0.2.43 two-client test: the mover's own recorded samples (walk, sideways, backwards, run) replayed through the chain.
  add_test(NAME ped-follow-recorded COMMAND ped-follow-tests recorded ${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/walk-0243-samples.csv)
  # The same with the walk aimed at a fixed point of the world (adapters/larp/world_walk.hpp).
  add_test(NAME ped-follow-recorded-world COMMAND ped-follow-tests recorded ${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/walk-0243-samples.csv)
  set(PED_FOLLOW_WORLD_TESTS ped-follow-recorded-world)
  foreach(suite IN ITEMS steady stops circle mixed)
    add_test(NAME ped-follow-${suite}-world COMMAND ped-follow-tests ${suite})
    list(APPEND PED_FOLLOW_WORLD_TESTS ped-follow-${suite}-world)
  endforeach()
  set_tests_properties(${PED_FOLLOW_WORLD_TESTS} PROPERTIES ENVIRONMENT PED_FOLLOW_WORLD=1)
  # Shared pedestrians (0.2.43): the game module's NPC roles, nearest-first creation, report cadence, gate and stats
  # (adapters/larp/npc_roles.hpp); pure logic, every platform.
  add_executable(npc-roles-tests tests/npc_roles.cpp)
  target_include_directories(npc-roles-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
  foreach(suite IN ITEMS roles nearest report gate stats police priority handover ambient world-sync post death churn curtain placed one-black)
    add_test(NAME npc-roles-${suite} COMMAND npc-roles-tests ${suite})
  endforeach()
  # Leaving SixM Online (0.2.43 leave fix): the one leave routine's decisions (adapters/larp/leave_plan.hpp): which
  # restores run for which way out and in which order; the minimap's previous value, the pause lift, the generator areas
  # and the sweep's spared entities. Pure logic, every platform.
  # The game's script lock after a faulted native, and the gate before natives that walk its object lists (freeze of 12-24).
  add_executable(native-lock-tests tests/native_lock_tests.cpp)
  target_include_directories(native-lock-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
  add_test(NAME native-lock COMMAND native-lock-tests)
  # The big map's Online switch (0.2.47, adapters/larp/map_filter.hpp): what each choice hides, exactly that given back,
  # the game's blip pool and map state read from a made-up memory. Pure logic, every platform.
  add_executable(map-filter-tests tests/map_filter_tests.cpp)
  target_include_directories(map-filter-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
  foreach(suite IN ITEMS modes setting wanted tab restore state pool live layout press)
    add_test(NAME map-filter-${suite} COMMAND map-filter-tests ${suite})
  endforeach()
  # Where the game module finds its switch files and the host profile, on every port's folder layout. Pure logic.
  add_executable(own-folder-tests tests/own_folder_tests.cpp)
  target_include_directories(own-folder-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
  add_test(NAME own-folder COMMAND own-folder-tests)
  # The Online tab of the game's own map list (0.2.47, adapters/larp/map_tab.hpp): which row a place is under, what goes in
  # and out, and the game's list, nodes and conditions read from a made-up memory. Pure logic, every platform.
  add_executable(map-tab-tests tests/map_tab_tests.cpp)
  target_include_directories(map-tab-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
  foreach(suite IN ITEMS rows wanted listing memory text)
    add_test(NAME map-tab-${suite} COMMAND map-tab-tests ${suite})
  endforeach()
  # The game's minimap and compass while its pause menu is open (0.2.47, adapters/larp/menu_hud.hpp): taken once, always
  # given back, and only from the known game. Pure logic, a made-up memory.
  add_executable(menu-hud-tests tests/menu_hud_tests.cpp)
  target_include_directories(menu-hud-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
  add_test(NAME menu-hud COMMAND menu-hud-tests)
  add_executable(leave-tests tests/leave_tests.cpp)
  target_include_directories(leave-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
  foreach(suite IN ITEMS paths order blocked give-up skipped rejoin gap story-cash pause-lift generators minimap ambient quit)
    add_test(NAME leave-${suite} COMMAND leave-tests ${suite})
  endforeach()
  # The server's weather cycle (0.2.43, server/weather_cycle.hpp): schedule, weighted picks within a level step, a
  # weather set from outside, the operator's hold and resume. Pure logic, every platform.
  add_executable(weather-tests tests/weather_tests.cpp)
  target_include_directories(weather-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
  foreach(suite IN ITEMS schedule weights falling-snow override shared winter)
    add_test(NAME weather-${suite} COMMAND weather-tests ${suite})
  endforeach()
  # Shared traffic and parked cars (0.2.43): the game module's car rules (adapters/larp/traffic_roles.hpp).
  add_executable(traffic-roles-tests tests/traffic_roles.cpp)
  target_include_directories(traffic-roles-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
  foreach(suite IN ITEMS keys plan drivers report gate entering riders jacked empty-cars)
    add_test(NAME traffic-roles-${suite} COMMAND traffic-roles-tests ${suite})
  endforeach()
  foreach(suite IN ITEMS codec framing batched-flush authority scope spectate-focus avatar-relocation replication-rate interpolation render-clock recovery adapter remote-lifecycle remote-lease shared-world
                         vehicle-codec vehicle-world vehicle-exit-scope vehicle-replicas vehicle-resync vehicle-speed-sync host-compat session-latency voice-codec voice-relay voice-channels voice-settings voice-ps-mic
                         self-sync fast-motion replica-stats vehicle-look vehicle-look-server vehicle-selection vehicle-look-apply)
    add_test(NAME ${suite} COMMAND core-tests ${suite})
  endforeach()
  if(SIXM_WITH_GAMEPLAY)
    # UI replies and events always fit one record: pages, cursors and the size bounds.
    add_executable(ui-pages-tests tests/ui_pages_tests.cpp server/ui_pages.cpp)
    target_include_directories(ui-pages-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(ui-pages-tests PRIVATE msix::server)
    msix_server_copy_runtime_dlls(ui-pages-tests)
    add_test(NAME ui-pages COMMAND ui-pages-tests)
    # Server-sent game content (docs/developers/STREAM_CONTENT.md): keys, manifest, Ogg Opus / PNG / .sxm checks with
    # mutation fuzzing, and the server reading a resource's stream folder.
    add_executable(stream-tests tests/stream_tests.cpp server/stream_content.cpp)
    target_include_directories(stream-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    find_package(OpenSSL REQUIRED)
    target_link_libraries(stream-tests PRIVATE msix::scripting OpenSSL::Crypto)
    if(TARGET opus)
      target_link_libraries(stream-tests PRIVATE opus)
      target_compile_definitions(stream-tests PRIVATE SIXM_STREAM_TESTS_OPUS)
    endif()
    if(TARGET opus AND TARGET sixm-voice)  # server sounds: the client's mixer (client/voice/sounds.hpp)
      target_link_libraries(stream-tests PRIVATE sixm-voice)
      target_compile_definitions(stream-tests PRIVATE SIXM_STREAM_TESTS_SOUNDS)
      add_test(NAME stream-sounds COMMAND stream-tests sounds)
    endif()
    msix_scripting_copy_runtime_dlls(stream-tests)
    if(WIN32 AND EXISTS "${SIXM_RUNTIME_ROOT}/src/runtime/include/msix/runtime/sdk/json.hpp")  # SixM's own models, built on the player's PC before the game starts (client/own_models.hpp)
      add_executable(own-models-tests tests/own_models_tests.cpp)
      target_include_directories(own-models-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} "${SIXM_RUNTIME_ROOT}/src/runtime/include")
      target_link_libraries(own-models-tests PRIVATE msix::scripting OpenSSL::Crypto)
      msix_scripting_copy_runtime_dlls(own-models-tests)
      add_test(NAME own-models COMMAND own-models-tests ${CMAKE_CURRENT_SOURCE_DIR}/content/own-models
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/stream/rgba-37x23.png)
      set_tests_properties(own-models PROPERTIES TIMEOUT 120)
      find_program(SIXM_POWERSHELL powershell)
      if(SIXM_POWERSHELL)  # the step of Start-VisibleGame.ps1 that calls it, with the real client
        add_test(NAME own-models-start COMMAND "${SIXM_POWERSHELL}" -NoProfile -NonInteractive -ExecutionPolicy Bypass
          -File ${CMAKE_CURRENT_SOURCE_DIR}/tests/own-models-start.ps1 $<TARGET_FILE_DIR:sixm-client> $<TARGET_FILE:own-models-tests>)
        set_tests_properties(own-models-start PROPERTIES TIMEOUT 120)
      endif()
    endif()
    foreach(suite IN ITEMS keys manifest opus png sxm server seam)
      add_test(NAME stream-${suite} COMMAND stream-tests ${suite} ${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/stream)
    endforeach()
    # Operators: roles, operators.toml and the in-game command engine against a stand-in host.
    add_executable(operators-tests tests/operators_tests.cpp server/operators.cpp)
    target_include_directories(operators-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(operators-tests PRIVATE msix::scripting)
    msix_scripting_copy_runtime_dlls(operators-tests)
    add_test(NAME operators COMMAND operators-tests)
    # The F8 menu's policy (gameplay.toml [menu]): modes, roles and their inheritance, per-feature locks, a resource's
    # runtime word, and the server actions and commands each feature refuses.
    add_executable(menu-policy-tests tests/menu_policy_tests.cpp server/menu_policy.cpp)
    target_include_directories(menu-policy-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(menu-policy-tests PRIVATE msix::scripting)
    msix_scripting_copy_runtime_dlls(menu-policy-tests)
    add_test(NAME menu-policy-server COMMAND menu-policy-tests)
    add_executable(roleplay-mode-tests tests/roleplay_mode_tests.cpp server/modes.cpp)
    target_include_directories(roleplay-mode-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_BINARY_DIR}/generated)
    target_link_libraries(roleplay-mode-tests PRIVATE msix::scripting)
    msix_scripting_copy_runtime_dlls(roleplay-mode-tests)
    add_test(NAME roleplay-mode-lists COMMAND roleplay-mode-tests ${CMAKE_CURRENT_SOURCE_DIR}/server/presets/online/gameplay.toml)
    # 0.2.43 starter weapons: [spawn] starter_weapons, the player.starter_weapons notice, the client's record and the
    # rules the SixM Menu gives and takes back by (server/starter_weapons.hpp, client/starter_weapons_link.hpp,
    # adapters/larp/starter_weapons.hpp). The client suites need the runtime SDK's JSON reader.
    add_executable(starter-weapons-tests tests/starter_weapons_tests.cpp)
    target_include_directories(starter-weapons-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(starter-weapons-tests PRIVATE msix::scripting)
    target_compile_definitions(starter-weapons-tests PRIVATE SIXM_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    msix_scripting_copy_runtime_dlls(starter-weapons-tests)
    set(SIXM_STARTER_SUITES server-config server-book record plan-join plan-retries plan-occasions plan-leave plan-bodies pipeline defaults
      take-back components)
    if(WIN32 AND EXISTS "${SIXM_RUNTIME_ROOT}/src/runtime/include/msix/runtime/sdk/json.hpp")
      target_include_directories(starter-weapons-tests PRIVATE "${SIXM_RUNTIME_ROOT}/src/runtime/include")
      list(APPEND SIXM_STARTER_SUITES client-notice client-link)
    endif()
    foreach(suite IN LISTS SIXM_STARTER_SUITES)
      add_test(NAME starter-weapons-${suite} COMMAND starter-weapons-tests ${suite})
    endforeach()
    # Orders of a server's scripts for one player (shared/player_orders.hpp): weapons, restraints, engine; map areas; lightning.
    if(WIN32 AND EXISTS "${SIXM_RUNTIME_ROOT}/src/runtime/include/msix/runtime/sdk/json.hpp")
      add_executable(player-orders-tests tests/player_orders_tests.cpp)
      target_include_directories(player-orders-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} "${SIXM_RUNTIME_ROOT}/src/runtime/include")
      add_test(NAME player-orders COMMAND player-orders-tests)
    endif()
    # Character names in every alphabet, and which look alike (server/character_names.hpp).
    add_executable(character-names-tests tests/character_names_tests.cpp)
    target_include_directories(character-names-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_compile_options(character-names-tests PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)
    add_test(NAME character-names COMMAND character-names-tests)
    # Weapons, restraints and map areas for scripts (server/player_loadout.hpp, server/map_places.hpp).
    add_executable(player-loadout-tests tests/player_loadout_tests.cpp)
    target_include_directories(player-loadout-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(player-loadout-tests PRIVATE msix::scripting)
    msix_scripting_copy_runtime_dlls(player-loadout-tests)
    add_test(NAME player-loadout COMMAND player-loadout-tests)
    # Skyhook rockets (server/hover_rockets.hpp): the lock, the server's decisions, every screen's blast, the cost.
    add_executable(hover-rocket-tests tests/hover_rocket_tests.cpp)
    target_include_directories(hover-rocket-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(hover-rocket-tests PRIVATE msix::scripting)
    msix_scripting_copy_runtime_dlls(hover-rocket-tests)
    if(WIN32 AND EXISTS "${SIXM_RUNTIME_ROOT}/src/runtime/include/msix/runtime/sdk/json.hpp")
      target_include_directories(hover-rocket-tests PRIVATE "${SIXM_RUNTIME_ROOT}/src/runtime/include")
      target_compile_definitions(hover-rocket-tests PRIVATE SIXM_HOVER_CLIENT)
    endif()
    add_test(NAME hoverbike-rockets COMMAND hover-rocket-tests)
    # Its look (adapters/larp/hover_fx.hpp): the flame, the blades, who gets how much, the flares.
    add_executable(hover-fx-tests tests/hover_fx_tests.cpp)
    target_include_directories(hover-fx-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    add_test(NAME hoverbike-look COMMAND hover-fx-tests)
    # The camera behind it (adapters/larp/follow_camera.hpp).
    add_executable(follow-camera-tests tests/follow_camera_tests.cpp)
    target_include_directories(follow-camera-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    add_test(NAME hoverbike-camera COMMAND follow-camera-tests)
    # What is placed on every frame goes by the frames, not by the script's calls (shared/frame_clock.hpp).
    add_executable(frame-clock-tests tests/frame_clock_tests.cpp)
    target_include_directories(frame-clock-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    add_test(NAME hoverbike-even COMMAND frame-clock-tests)
    # 0.2.46 msix.interact: the press-E prompt, from the server's book to the key press (tests/interact_tests.cpp).
    add_executable(interact-tests tests/interact_tests.cpp)
    target_include_directories(interact-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(interact-tests PRIVATE msix::scripting)
    msix_scripting_copy_runtime_dlls(interact-tests)
    set(SIXM_INTERACT_SUITES parse book use gone react pick calm face hidden taps)
    if(WIN32 AND EXISTS "${SIXM_RUNTIME_ROOT}/src/runtime/include/msix/runtime/sdk/json.hpp")
      target_include_directories(interact-tests PRIVATE "${SIXM_RUNTIME_ROOT}/src/runtime/include")
      target_compile_definitions(interact-tests PRIVATE SIXM_INTERACT_CLIENT)
      list(APPEND SIXM_INTERACT_SUITES client)
    endif()
    foreach(suite IN LISTS SIXM_INTERACT_SUITES)
      add_test(NAME interact-${suite} COMMAND interact-tests ${suite})
    endforeach()
    # Powers (docs/developers/POWERS.md): the wire, the server's rules, the viewer's timing, the flyer's movement and pose.
    add_executable(power-tests tests/power_tests.cpp)
    target_include_directories(power-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(power-tests PRIVATE world presentation msix::scripting)
    msix_scripting_copy_runtime_dlls(power-tests)
    set(SIXM_POWER_SUITES wire track grants viewer pose pilot records keys beamview feel motion bones walls)
    if(WIN32 AND EXISTS "${SIXM_RUNTIME_ROOT}/src/runtime/include/msix/runtime/sdk/json.hpp")
      target_include_directories(power-tests PRIVATE "${SIXM_RUNTIME_ROOT}/src/runtime/include")
      target_compile_definitions(power-tests PRIVATE SIXM_POWERS_CLIENT)
      list(APPEND SIXM_POWER_SUITES client)
    endif()
    # The hexlord on the screen (adapters/larp/hex_draw.hpp, hex_wheel.hpp): what a frame costs with 16 of them, the wheel.
    if(WIN32 AND EXISTS "${SIXM_RUNTIME_ROOT}/src/runtime/include/msix/runtime/sdk/json.hpp")
      add_executable(hex-view-tests tests/hex_view_tests.cpp)
      target_include_directories(hex-view-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} "${SIXM_RUNTIME_ROOT}/src/runtime/include")
      foreach(suite IN ITEMS cost shapes cage wheel body)
        add_test(NAME hex-view-${suite} COMMAND hex-view-tests ${suite})
      endforeach()
    endif()
    # Super strength (server/power_moves.hpp): the request and the notices, the throws, whom a move hits and who may not.
    add_executable(power-move-tests tests/power_move_tests.cpp)
    target_include_directories(power-move-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(power-move-tests PRIVATE world presentation msix::scripting)
    msix_scripting_copy_runtime_dlls(power-move-tests)
    if(WIN32 AND EXISTS "${SIXM_RUNTIME_ROOT}/src/runtime/include/msix/runtime/sdk/json.hpp")
      target_include_directories(power-move-tests PRIVATE "${SIXM_RUNTIME_ROOT}/src/runtime/include")
      target_compile_definitions(power-move-tests PRIVATE SIXM_POWERS_CLIENT)
    endif()
    add_test(NAME powers-moves COMMAND power-move-tests)
    # The hexlord's powers (server/hex_powers.hpp): the request, the notices, the local records, the server's rules.
    add_executable(hex-power-tests tests/hex_power_tests.cpp)
    target_include_directories(hex-power-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(hex-power-tests PRIVATE world presentation msix::scripting)
    msix_scripting_copy_runtime_dlls(hex-power-tests)
    if(WIN32 AND EXISTS "${SIXM_RUNTIME_ROOT}/src/runtime/include/msix/runtime/sdk/json.hpp")
      target_include_directories(hex-power-tests PRIVATE "${SIXM_RUNTIME_ROOT}/src/runtime/include")
      target_compile_definitions(hex-power-tests PRIVATE SIXM_POWERS_CLIENT)
    endif()
    add_test(NAME powers-hex COMMAND hex-power-tests)
    # SixM Arcade: msix.arena.* with a made-up server around it (server/arena_service.hpp).
    add_executable(arena-service-tests tests/arena_service_tests.cpp server/arena_service.cpp)
    target_include_directories(arena-service-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(arena-service-tests PRIVATE msix::scripting)
    msix_scripting_copy_runtime_dlls(arena-service-tests)
    add_test(NAME arena-service COMMAND arena-service-tests)
    # Heat vision (shared/power_beam.hpp, server/power_beam.hpp): the aim, the energy, whom it hits.
    add_executable(power-beam-tests tests/power_beam_tests.cpp)
    target_include_directories(power-beam-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(power-beam-tests PRIVATE world presentation msix::scripting)
    msix_scripting_copy_runtime_dlls(power-beam-tests)
    add_test(NAME powers-beam COMMAND power-beam-tests)
    foreach(suite IN LISTS SIXM_POWER_SUITES)
      add_test(NAME powers-${suite} COMMAND power-tests ${suite})
    endforeach()
    find_program(SIXM_NODE_EXECUTABLE NAMES node nodejs)
    if(SIXM_NODE_EXECUTABLE)
      add_test(NAME homes-page COMMAND "${SIXM_NODE_EXECUTABLE}" ${CMAKE_CURRENT_SOURCE_DIR}/tests/homes-page.cjs)
      add_test(NAME builder-plans COMMAND "${SIXM_NODE_EXECUTABLE}" ${CMAKE_CURRENT_SOURCE_DIR}/tests/house-plans.cjs)
      add_test(NAME builder-page COMMAND "${SIXM_NODE_EXECUTABLE}" ${CMAKE_CURRENT_SOURCE_DIR}/tests/builder-page.cjs)
      add_test(NAME underworld-page COMMAND "${SIXM_NODE_EXECUTABLE}" ${CMAKE_CURRENT_SOURCE_DIR}/tests/underworld-page.cjs)
      add_test(NAME city-page COMMAND "${SIXM_NODE_EXECUTABLE}" ${CMAKE_CURRENT_SOURCE_DIR}/tests/city-page.cjs)
      add_test(NAME messages-page COMMAND "${SIXM_NODE_EXECUTABLE}" ${CMAKE_CURRENT_SOURCE_DIR}/tests/messages-page.cjs)
      add_test(NAME arcade-page COMMAND "${SIXM_NODE_EXECUTABLE}" ${CMAKE_CURRENT_SOURCE_DIR}/tests/arcade-page.cjs)
      set_tests_properties(arcade-page PROPERTIES SKIP_RETURN_CODE 77)  # no Microsoft Edge here, as on Linux
      add_test(NAME page-centring COMMAND "${SIXM_NODE_EXECUTABLE}" ${CMAKE_CURRENT_SOURCE_DIR}/tests/page-centring.cjs)
    endif()
    # Resource console: refresh and ensure, the official realm's refusal, exit with the console open.
    find_package(Python3 COMPONENTS Interpreter QUIET)  # not the Windows Store python3 alias
    if(Python3_Interpreter_FOUND)
      add_test(NAME resource-console COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tests/resource-console.py
        $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client> $<BOOL:${SIXM_LARP_EXTENSION}>)
      set_tests_properties(resource-console PROPERTIES TIMEOUT 120)
      # An official realm with its owner's older files: new money resources stay off, the isolation check is as strict.
      add_test(NAME official-newer COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tests/official-newer.py
        $<TARGET_FILE:sixm-server>)
      set_tests_properties(official-newer PROPERTIES TIMEOUT 180)
      # The same with the gameplay.toml 0.2.45 shipped for the official realm and this version's resources.
      add_test(NAME official-upgrade COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tests/official-upgrade.py
        $<TARGET_FILE:sixm-server>)
      set_tests_properties(official-upgrade PROPERTIES TIMEOUT 180)
      # 0.2.41.1: restart notice, restart reason, the operator-commands.txt inbox, min_client_version, closing sentence.
      add_test(NAME restart-notices COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tests/restart-notices.py
        $<TARGET_FILE:sixm-server>)
      set_tests_properties(restart-notices PROPERTIES TIMEOUT 120)
      # 0.2.48: a server with hoverbikes says so in its status reply, before anyone joins; every other server says nothing.
      add_test(NAME hoverbike-status COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tests/hoverbike-status.py
        $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client>)
      set_tests_properties(hoverbike-status PROPERTIES TIMEOUT 120)
      # "restart schedule" starts the process over (or restarts its resources) with the mode's own resource list.
      add_test(NAME scheduled-restart COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tests/scheduled-restart.py
        $<TARGET_FILE:sixm-server>)
      set_tests_properties(scheduled-restart PROPERTIES TIMEOUT 240)
      # Players join at the owner's own [[vitals.spawn_points]]; the stock ones stay the marina.
      add_executable(join-peer tests/join_peer.cpp)
      target_link_libraries(join-peer PRIVATE protocol transport)
      add_test(NAME join-spawn COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tests/join-spawn.py
        $<TARGET_FILE:sixm-server> $<TARGET_FILE:join-peer>)
      set_tests_properties(join-spawn PROPERTIES TIMEOUT 180)
      # msix.weapons, msix.players.control / engine / identity, the poses others see and the checks of online.blips.
      add_test(NAME player-control COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tests/player-control.py
        $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client>)
      set_tests_properties(player-control PROPERTIES TIMEOUT 180)
      # [network] upnp with a stand-in router: the port opened, renewed answers, refusals, closed at the end.
      add_test(NAME upnp-server COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tests/upnp-server.py $<TARGET_FILE:sixm-server>)
      set_tests_properties(upnp-server PROPERTIES TIMEOUT 120)
      # A connection that never sends a byte goes after --silent-wait-ms; one that began to talk stays.
      add_test(NAME silent-connection COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tests/silent-connection.py
        $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client>)
      set_tests_properties(silent-connection PROPERTIES TIMEOUT 60)
      # Character names from the page, the command and a login name; look-alikes; [gameplay] character_names = "latin".
      add_test(NAME character-names-e2e COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tests/character-names.py
        $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client>)
      set_tests_properties(character-names-e2e PROPERTIES TIMEOUT 120)
      # roleplay.work in the roleplay mode: handcuffs, fines, bills and the job's account with two stand-in players.
      add_test(NAME roleplay-work COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tests/roleplay-work.py
        $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client>)
      set_tests_properties(roleplay-work PROPERTIES TIMEOUT 180)
      if(SIXM_WITH_VOICE)
        # msix.voice: a channel and a call between stand-in players with synthetic sound (no microphone, nothing is played).
        add_test(NAME voice-channels-e2e COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tests/voice-channels.py
          $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client>)
        set_tests_properties(voice-channels-e2e PROPERTIES TIMEOUT 120)
      endif()
      # msix.players.set_client_options: [client.world] for one player.
      add_test(NAME client-options COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tests/client-options.py
        $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client>)
      set_tests_properties(client-options PROPERTIES TIMEOUT 120)
      # A server update replaces the stock resources nobody edited, keeps edited ones and names them (server#12).
      add_test(NAME stock-resources COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tests/stock-resources.py
        $<TARGET_FILE:sixm-server>)
      set_tests_properties(stock-resources PROPERTIES TIMEOUT 180)
      # Developer tools: --new-resource, --test-resource (every example's test.lua), --check-resources,
      # resource watch (hot reload), resource info, missing-grant warnings, msix.players.allowed.
      add_test(NAME dev-tools COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tests/dev-tools.py $<TARGET_FILE:sixm-server>)
      set_tests_properties(dev-tools PROPERTIES TIMEOUT 300)
      # SixM Online character creator: every file tools/creator/gen_creator_catalogue.py writes is up to date.
      add_test(NAME creator-catalogue-generated COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tools/creator/gen_creator_catalogue.py --check)
      add_test(NAME winter-looks-generated COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tools/creator/gen_winter_looks.py --check)
      # Server modes: roleplay, freeroam and online from gameplay.toml, SIXM_MODE and --server-mode; a custom
      # mode; [resources] start; refusals; the roleplay commands through a stand-in player.
      add_test(NAME server-modes COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tests/server-modes.py
        $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client>)
      set_tests_properties(server-modes PROPERTIES TIMEOUT 600)
      # Only a client with SIXM_LARP_EXTENSION reads the server's powers messages; the Linux command-line client does not.
      if(SIXM_LARP_EXTENSION)
        # Powers on a real server: one player flies, others see the same flight, also over a line with delay and stops, joining
        # late, and with an old client there; powers taken and a player leaving in the air.
        add_test(NAME powers-e2e COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tests/powers-e2e.py
          $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client>)
        set_tests_properties(powers-e2e PROPERTIES TIMEOUT 150)
        # Super strength there: a person punched, players slammed, a car lifted and thrown, the same for every viewer.
        add_test(NAME powers-strength-e2e COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tests/powers-e2e.py
          $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client> strength)
        set_tests_properties(powers-strength-e2e PROPERTIES TIMEOUT 150)
        # A player's own car, spawned and left: lent to the thrower's game, seen the same by everybody.
        add_test(NAME powers-owncar-e2e COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tests/powers-e2e.py
          $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client> owncar)
        set_tests_properties(powers-owncar-e2e PROPERTIES TIMEOUT 150)
        add_test(NAME powers-putdown-e2e COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tests/powers-e2e.py
          $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client> putdown)
        set_tests_properties(powers-putdown-e2e PROPERTIES TIMEOUT 150)
        # Heat vision: the same line for every viewer, whom it hits is the server's word, a car burns for everybody.
        add_test(NAME powers-heat-e2e COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tests/powers-e2e.py
          $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client> heat)
        set_tests_properties(powers-heat-e2e PROPERTIES TIMEOUT 150)
        # The hexlord: bolt, ward, cage, gate, storm, banishing, the same for everybody; a late joiner; older clients.
        add_test(NAME powers-hex-e2e COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tests/powers-e2e.py
          $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client> hex)
        set_tests_properties(powers-hex-e2e PROPERTIES TIMEOUT 150)
        # A hoverbike's rockets on street cars and people, on a server without powers: one outcome for every player.
        add_test(NAME hoverbike-street-e2e COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tests/powers-e2e.py
          $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client> rockets)
        set_tests_properties(hoverbike-street-e2e PROPERTIES TIMEOUT 150)
        # SixM Arcade's games on a real server: whole matches, a crash in the middle, a Tour (five minutes).
        add_test(NAME arcade-e2e COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tests/arcade-e2e.py
          $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client>)
        set_tests_properties(arcade-e2e PROPERTIES TIMEOUT 780)
        # The other games, each a whole match, all of a set at the same time (four minutes each).
        add_test(NAME arcade-e2e-rest COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tests/arcade-e2e.py
          $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client> 420 rest)
        set_tests_properties(arcade-e2e-rest PROPERTIES TIMEOUT 600)
        add_test(NAME arcade-e2e-new COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tests/arcade-e2e.py
          $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client> 420 new)
        set_tests_properties(arcade-e2e-new PROPERTIES TIMEOUT 600)
        # The same games with one person and AI players in the empty places, all thirty, four servers side by side; then people who
        # come, leave, crash and watch; eight rooms on one server; a client that knows no arenas.
        foreach(set one two more full old)
          add_test(NAME arcade-ai-e2e-${set} COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tests/arcade-ai-e2e.py
            $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client> ${set} 400)
          set_tests_properties(arcade-ai-e2e-${set} PROPERTIES TIMEOUT 600)
        endforeach()
        # SixM Arcade's arenas: standing, falling, dying, leaving, crashing, coming back, one player behind a slow line; what
        # sixteen players cost; the arcade mode with its own games.
        add_test(NAME arena-e2e COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tests/arena-e2e.py
          $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client>)
        set_tests_properties(arena-e2e PROPERTIES TIMEOUT 280)
        add_test(NAME arena-bot COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tests/arena-bot.py
          $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client>)
        set_tests_properties(arena-bot PROPERTIES TIMEOUT 240)
        add_test(NAME arena-load16 COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tests/arena-e2e.py
          $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client> load)
        set_tests_properties(arena-load16 PROPERTIES TIMEOUT 200 RUN_SERIAL TRUE)
        # AI players that live in the server: one person among five, and forty-eight in six arenas.
        add_test(NAME arena-ai-e2e COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tests/arena-e2e.py
          $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client> ai)
        set_tests_properties(arena-ai-e2e PROPERTIES TIMEOUT 240)
        add_test(NAME arena-ai-load COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tests/arena-e2e.py
          $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client> ai-load)
        set_tests_properties(arena-ai-load PROPERTIES TIMEOUT 200 RUN_SERIAL TRUE)
        add_test(NAME arena-games COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tests/arena-e2e.py
          $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client> games)
        set_tests_properties(arena-games PROPERTIES TIMEOUT 280 SKIP_RETURN_CODE 77)
      endif()
      # The house builder's page code against a real server and two real clients: off, then a lot, a house, doors, codes, restarts.
      if(SIXM_NODE_EXECUTABLE)
        add_test(NAME builder-e2e COMMAND "${SIXM_NODE_EXECUTABLE}" ${CMAKE_CURRENT_SOURCE_DIR}/tests/builder-e2e.cjs
          $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client>)
        set_tests_properties(builder-e2e PROPERTIES TIMEOUT 240)
      endif()
      # The city page on the real server and economy: the bank, a business, a home sold to another player while its
      # owner is away, money sent once; all of it after a restart.
      # With interact-tests as the game: the same with press E.
      set(SIXM_CITY_PRESS)
      if("client" IN_LIST SIXM_INTERACT_SUITES)
        set(SIXM_CITY_PRESS $<TARGET_FILE:interact-tests>)
      endif()
      add_test(NAME city-server COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tests/city-server.py
        $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client> ${SIXM_CITY_PRESS})
      set_tests_properties(city-server PROPERTIES TIMEOUT 400)
      # The join token's perks (online.perks) with signed tokens over TLS: badge, gift once, later time, odd claims, restart.
      if(TARGET sixm-auth-dev)
        add_test(NAME perks-server COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tests/perks-server.py
          $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client> $<TARGET_FILE:sixm-auth-dev>)
        set_tests_properties(perks-server PROPERTIES TIMEOUT 400)
      endif()
      # The F8 menu's policy and [economy] game_wallet on a real server: player.menu at join and on change, the server
      # refusing blocked menu actions and their commands, sixm.menu.blocked, msix.menu.set_policy at runtime,
      # player.wallet and msix.players.game_wallet, refusals of a bad [menu] and of game_bank = "mirror".
      add_test(NAME menu-policy-e2e COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tests/menu-policy.py
        $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client>)
      set_tests_properties(menu-policy-e2e PROPERTIES TIMEOUT 180)
      # Server content: [client] pages reach players byte for byte, from the cache on a second visit,
      # again after a restart; refusals; old clients unaffected (docs/developers/CLIENT_CONTENT.md).
      if(EXISTS "${SIXM_RUNTIME_ROOT}/src/runtime/include/msix/runtime/sdk/json.hpp")
        add_test(NAME client-content COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tests/client-content.py
          $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client>)
        set_tests_properties(client-content PROPERTIES TIMEOUT 300)
        # Server-sent game content: [client] stream folders checked, offered, downloaded with consent, cached by hash,
        # refusals, restarts, [stream] off (docs/developers/STREAM_CONTENT.md).
        if(TARGET stream-tests)
          if(Python3_VERSION VERSION_GREATER_EQUAL "3.11")
            add_test(NAME content-authoring COMMAND Python3::Interpreter
              ${CMAKE_CURRENT_SOURCE_DIR}/tests/content-authoring.py $<TARGET_FILE:sixm-server>)
          endif()
          set(_stream_compiler "")
          if(TARGET sixm-compile)
            set(_stream_compiler "$<TARGET_FILE_DIR:sixm-client>/sixm-compile${CMAKE_EXECUTABLE_SUFFIX}")
          endif()
          add_test(NAME stream-content COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tests/stream-content.py
            $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client> $<TARGET_FILE:stream-tests> "${_stream_compiler}")
          set_tests_properties(stream-content PROPERTIES TIMEOUT 300)
        endif()
        # ... and the in-game UI takes them: each page re-checked, in a UI host of its own reading the cache.
        # SIXM_CONTENT_UI_HOST: a UI host with --content-root; default the copy in this build.
        if(TARGET sixm-ui-pages-check)
          set(SIXM_CONTENT_UI_HOST "" CACHE FILEPATH "msix_cef_ui_host.exe with --content-root for the client-ui-pages test")
          set(_content_host "${SIXM_CONTENT_UI_HOST}")
          if(NOT _content_host)
            set(_content_host "$<TARGET_FILE_DIR:sixm-client>/ui_host/msix_cef_ui_host.exe")
          endif()
          add_test(NAME client-ui-pages COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tests/client-ui-pages.py
            $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client> $<TARGET_FILE:sixm-ui-pages-check> "${_content_host}")
          set_tests_properties(client-ui-pages PROPERTIES TIMEOUT 300)
        endif()
      endif()
      # Dashboard agent: the website team becomes server operators (stand-in issuer, real server and TLS client).
      if(TARGET sixm-auth-dev)
        add_test(NAME host-operators COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tests/host-operators.py
          $<TARGET_FILE_DIR:sixm-server>)
        set_tests_properties(host-operators PROPERTIES TIMEOUT 180)
        # 0.2.43: an account service the server cannot reach (a community VPS): logged at startup and per login,
        # refused or admitted on the verified join token ([auth] online_status_unavailable), explained to the player.
        add_test(NAME account-check COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tests/account-check.py
          $<TARGET_FILE_DIR:sixm-server>)
        set_tests_properties(account-check PROPERTIES TIMEOUT 180)
      endif()
    endif()
    # The resource API's rules: operator configuration, reserved names, namespaces, store expiry.
    add_executable(resource-api-tests tests/resource_api_tests.cpp server/resource_api.cpp server/ui_pages.cpp)
    target_include_directories(resource-api-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(resource-api-tests PRIVATE msix::gameplay msix::scripting msix::server)
    msix_gameplay_copy_runtime_dlls(resource-api-tests)
    msix_scripting_copy_runtime_dlls(resource-api-tests)
    msix_server_copy_runtime_dlls(resource-api-tests)
    add_test(NAME resource-api-rules COMMAND resource-api-tests)
    # Outbound HTTP for resources (msix.http.*, server/http_api.hpp): URL, allow-list, address and header
    # rules; the client against a local HTTPS server (TLS verification, redirects, limits, timeouts,
    # the SSRF check); and requests from Lua with the callback event, refusals and limits.
    # [network] upnp: the router's messages, the search and what is refused (server/upnp.hpp).
    add_executable(upnp-tests tests/upnp_tests.cpp server/upnp.cpp server/http_client.cpp server/http_policy.cpp)
    target_include_directories(upnp-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(upnp-tests PRIVATE transport)
    add_test(NAME upnp COMMAND upnp-tests)
    add_executable(http-api-tests tests/http_api_tests.cpp server/http_api.cpp server/http_client.cpp server/http_policy.cpp)
    target_include_directories(http-api-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(http-api-tests PRIVATE transport msix::scripting msix::server)
    msix_scripting_copy_runtime_dlls(http-api-tests)
    msix_server_copy_runtime_dlls(http-api-tests)
    foreach(suite IN ITEMS policy client lua)
      add_test(NAME http-api-${suite} COMMAND http-api-tests ${suite})
      set_tests_properties(http-api-${suite} PROPERTIES TIMEOUT 120)
    endforeach()
  endif()
  if(NOT WIN32)
    # Linux: the end-to-end checks are one bash script (no PowerShell on the server host).
    add_test(NAME linux-loopback COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/tests/linux-smoke.sh loopback
      $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client>)
    set_tests_properties(linux-loopback PROPERTIES TIMEOUT 60)
    if(SIXM_WITH_GAMEPLAY)
      add_test(NAME linux-gameplay COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/tests/linux-smoke.sh gameplay
        $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client> $<TARGET_FILE:sixm-directory>)
      set_tests_properties(linux-gameplay PROPERTIES TIMEOUT 240)
      if(TARGET sixm-auth-dev)
        find_program(SIXM_TEST_PYTHON python3)
        if(SIXM_TEST_PYTHON)
          add_test(NAME linux-issuer-status COMMAND ${SIXM_TEST_PYTHON} ${CMAKE_CURRENT_SOURCE_DIR}/tests/issuer-status.py
            $<TARGET_FILE_DIR:sixm-server>)
          # A used token costs no request, a full server rejoins, a busy or silent service, the standing question.
          add_test(NAME linux-login-checks COMMAND ${SIXM_TEST_PYTHON} ${CMAKE_CURRENT_SOURCE_DIR}/tests/login-checks.py
            $<TARGET_FILE_DIR:sixm-server>)
          set_tests_properties(linux-login-checks PROPERTIES TIMEOUT 300)
        endif()
      endif()
    endif()
  endif()
endif()
if(BUILD_TESTING AND WIN32)
  add_test(NAME loopback COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/loopback.ps1 $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client>)
  set_tests_properties(loopback PROPERTIES TIMEOUT 75)
  # Smooth sync: mixed old and new headless clients (player samples, pose batches, adaptive rates) on one server.
  add_test(NAME smooth-sync-mixed COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/smooth-sync.ps1 $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client>)
  set_tests_properties(smooth-sync-mixed PROPERTIES TIMEOUT 90)
  # Player states (0.2.44): mixed old and new headless clients, a death, a carry, a cycle of postures and a late joiner.
  add_test(NAME player-states-mixed COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/player-states.ps1 $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client>)
  set_tests_properties(player-states-mixed PROPERTIES TIMEOUT 90)
  # 0.2.41.1: "Update required" (min client version) and the closing reason players get when the server stops.
  add_test(NAME server-notices-e2e COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/server-notices.ps1 $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client>)
  set_tests_properties(server-notices-e2e PROPERTIES TIMEOUT 90)
  if(SIXM_WITH_VOICE)  # proximity voice: a server and four headless clients with synthetic audio
    add_test(NAME voice COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/voice.ps1 $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client>)
    set_tests_properties(voice PROPERTIES TIMEOUT 90)
  endif()
  add_test(NAME server-diagnostics COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/diagnostics.ps1 $<TARGET_FILE:sixm-server>)
  set_tests_properties(server-diagnostics PROPERTIES TIMEOUT 20)
  if(SIXM_WITH_GAMEPLAY)
    add_test(NAME gameplay-demo COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/gameplay-demo.ps1 $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client>)
    set_tests_properties(gameplay-demo PROPERTIES TIMEOUT 120)
    if(SIXM_GAMEPLAY_CAPABILITIES)
      add_test(NAME gameplay-capabilities COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/gameplay-capabilities.ps1 $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client>)
      set_tests_properties(gameplay-capabilities PROPERTIES TIMEOUT 120)
      # C016/C017: server-authorised sandbox actions and the [mods] policy in the status reply.
      add_test(NAME sandbox COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/sandbox.ps1 $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client>)
      set_tests_properties(sandbox PROPERTIES TIMEOUT 120)
      # SixM Online: progression, the activity framework, races, the realm policy and the preset.
      add_test(NAME online COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/online.ps1 $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client>)
      set_tests_properties(online PROPERTIES TIMEOUT 300)
      # SixM Online name tags and emotes: online.social's own Lua tests (rules, rate limit, broadcast, walking off).
      add_test(NAME online-social-resource COMMAND sixm-server --test-resource ${CMAKE_CURRENT_SOURCE_DIR}/server/examples/online.social)
      add_test(NAME online-homes-resource COMMAND sixm-server --test-resource ${CMAKE_CURRENT_SOURCE_DIR}/server/examples/online.homes)
      add_test(NAME online-property-resource COMMAND sixm-server --test-resource ${CMAKE_CURRENT_SOURCE_DIR}/server/examples/online.property)
      add_test(NAME online-dealer-resource COMMAND sixm-server --test-resource ${CMAKE_CURRENT_SOURCE_DIR}/server/examples/online.dealer)
      # The house builder (online.builder): the document against the shared fixtures, money, saving, doors, share codes, lots.
      add_test(NAME online-builder-resource COMMAND sixm-server --test-resource ${CMAKE_CURRENT_SOURCE_DIR}/server/examples/online.builder)
      # Badge and daily gift of the join token's perks (online.perks): off by default, once a day, the hours, the word gone.
      add_test(NAME online-perks-resource COMMAND sixm-server --test-resource ${CMAKE_CURRENT_SOURCE_DIR}/server/examples/online.perks)
      add_test(NAME online-texts-resource COMMAND sixm-server --test-resource ${CMAKE_CURRENT_SOURCE_DIR}/server/examples/online.texts)
      # Texts from the server with replies (online.messages): who gets them, one answer, limits, sizes, the GPS route.
      add_test(NAME online-messages-resource COMMAND sixm-server --test-resource ${CMAKE_CURRENT_SOURCE_DIR}/server/examples/online.messages)
      add_test(NAME online-furniture-resource COMMAND sixm-server --test-resource ${CMAKE_CURRENT_SOURCE_DIR}/server/examples/online.furniture)
      add_test(NAME online-bank-resource COMMAND sixm-server --test-resource ${CMAKE_CURRENT_SOURCE_DIR}/server/examples/online.bank)
      add_test(NAME online-street-resource COMMAND sixm-server --test-resource ${CMAKE_CURRENT_SOURCE_DIR}/server/examples/online.street)
      # Races (online.races): joining only on purpose, two racers in separate cars, the grid and hold, idle/start removal.
      add_test(NAME online-races-resource COMMAND sixm-server --test-resource ${CMAKE_CURRENT_SOURCE_DIR}/server/examples/online.races)
      add_test(NAME online-taxi-resource COMMAND sixm-server --test-resource ${CMAKE_CURRENT_SOURCE_DIR}/server/examples/online.jobs.taxi)
      # Property and legal money: the courier job, businesses (a stop at every write), the city page's bank and goals.
      add_test(NAME online-courier-resource COMMAND sixm-server --test-resource ${CMAKE_CURRENT_SOURCE_DIR}/server/examples/online.jobs.courier)
      add_test(NAME online-business-resource COMMAND sixm-server --test-resource ${CMAKE_CURRENT_SOURCE_DIR}/server/examples/online.business)
      add_test(NAME online-city-resource COMMAND sixm-server --test-resource ${CMAKE_CURRENT_SOURCE_DIR}/server/examples/online.city)
      # Shared robberies (online.robberies): detection, crew, take, the split, cooldowns, failures and abuse.
      add_test(NAME online-robberies-resource COMMAND sixm-server --test-resource ${CMAKE_CURRENT_SOURCE_DIR}/server/examples/online.robberies)
      # Street business (online.underworld): deals, dealers' prices, stash, the pawn shop, street cars, limits and abuse.
      add_test(NAME online-underworld-resource COMMAND sixm-server --test-resource ${CMAKE_CURRENT_SOURCE_DIR}/server/examples/online.underworld)
      # 0.2.43 shared robbery world state end to end: five headless players, simultaneous changes, first wins, an older client,
      # a late arrival's whole state, the owner leaving (server/robbery_world_service.hpp, robberyWorldCapability).
      add_test(NAME robbery-world-players COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/robbery-world.ps1 $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client>)
      set_tests_properties(robbery-world-players PROPERTIES TIMEOUT 90)
      # The lobby chat, the player list and the player actions (waypoint, nearest player, teleport, spectate): online.chat.
      add_test(NAME online-chat-resource COMMAND sixm-server --test-resource ${CMAKE_CURRENT_SOURCE_DIR}/server/examples/online.chat)
      # Freeroam cars (vehicles.freeroam): a car another player drives is theirs to keep; spawns are not bound to the spawner.
      # SixM Arcade: rooms, parties and one whole match of every game; the stages for many seeds; matches with trouble in them.
      add_test(NAME arcade-core-resource COMMAND sixm-server --test-resource ${CMAKE_CURRENT_SOURCE_DIR}/server/examples/arcade.core)
      add_test(NAME arcade-core-stages COMMAND sixm-server --test-resource ${CMAKE_CURRENT_SOURCE_DIR}/server/examples/arcade.core --test test/stages.lua)
      add_test(NAME arcade-core-chaos COMMAND sixm-server --test-resource ${CMAKE_CURRENT_SOURCE_DIR}/server/examples/arcade.core --test test/chaos.lua)
      add_test(NAME arcade-core-late COMMAND sixm-server --test-resource ${CMAKE_CURRENT_SOURCE_DIR}/server/examples/arcade.core --test test/late.lua)
      add_test(NAME arcade-core-leaving COMMAND sixm-server --test-resource ${CMAKE_CURRENT_SOURCE_DIR}/server/examples/arcade.core --test test/leaving.lua)
      add_test(NAME arcade-core-seats COMMAND sixm-server --test-resource ${CMAKE_CURRENT_SOURCE_DIR}/server/examples/arcade.core --test test/seats.lua)
      add_test(NAME arcade-core-rooms COMMAND sixm-server --test-resource ${CMAKE_CURRENT_SOURCE_DIR}/server/examples/arcade.core --test test/rooms.lua)
      add_test(NAME arcade-core-crowd COMMAND sixm-server --test-resource ${CMAKE_CURRENT_SOURCE_DIR}/server/examples/arcade.core --test test/crowd.lua)
      add_test(NAME arcade-core-ai COMMAND sixm-server --test-resource ${CMAKE_CURRENT_SOURCE_DIR}/server/examples/arcade.core --test test/ai.lua)
      add_test(NAME arcade-core-comings COMMAND sixm-server --test-resource ${CMAKE_CURRENT_SOURCE_DIR}/server/examples/arcade.core --test test/comings.lua)
      add_test(NAME arcade-core-people COMMAND sixm-server --test-resource ${CMAKE_CURRENT_SOURCE_DIR}/server/examples/arcade.core --test test/people.lua)
      add_test(NAME arcade-core-heads COMMAND sixm-server --test-resource ${CMAKE_CURRENT_SOURCE_DIR}/server/examples/arcade.core --test test/heads.lua)
      add_test(NAME arcade-core-smart COMMAND sixm-server --test-resource ${CMAKE_CURRENT_SOURCE_DIR}/server/examples/arcade.core --test test/smart.lua)
      add_test(NAME powers-freeroam-resource COMMAND sixm-server --test-resource ${CMAKE_CURRENT_SOURCE_DIR}/server/examples/powers.freeroam)
      add_test(NAME vehicles-freeroam-resource COMMAND sixm-server --test-resource ${CMAKE_CURRENT_SOURCE_DIR}/server/examples/vehicles.freeroam)
      foreach(part core chat jobs work radio)
        add_test(NAME roleplay-${part}-resource COMMAND sixm-server --test-resource ${CMAKE_CURRENT_SOURCE_DIR}/server/examples/roleplay.${part})
      endforeach()
      add_test(NAME online-social COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/online.ps1 $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client> -Social)
      set_tests_properties(online-social PROPERTIES TIMEOUT 90)
      # SixM Online co-op missions (online.missions): lobby, ready, objectives, rewards through online.activities.
      add_test(NAME online-missions COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/online.ps1 $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client> -Missions)
      set_tests_properties(online-missions PROPERTIES TIMEOUT 120)
      # SixM Online pool (online.pool): a found table, two seats, shots from the shooter only, the payout through
      # online.activities.
      add_test(NAME online-pool COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/online.ps1 $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client> -Pool)
      set_tests_properties(online-pool PROPERTIES TIMEOUT 120)
      add_test(NAME online-character-join COMMAND powershell -NoProfile -File
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/online.ps1 $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client> -CharacterJoin)
      set_tests_properties(online-character-join PROPERTIES TIMEOUT 60)
      add_test(NAME online-current-session COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/online.ps1 $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client> -CurrentSessionOnly)
      set_tests_properties(online-current-session PROPERTIES TIMEOUT 60)
      # The Z player list: names, each client's reported ping and voice state (online.chat).
      # Server operators and in-game commands: roles, /kick /ban /mute /time ..., the audit log, a restart.
      if(SIXM_WITH_VOICE)
        add_test(NAME host-commands COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File
          ${CMAKE_CURRENT_SOURCE_DIR}/tests/host-commands.ps1 $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client>)
        set_tests_properties(host-commands PROPERTIES TIMEOUT 240)
      endif()
      add_test(NAME online-player-list COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/online.ps1 $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client> -PlayerList)
      set_tests_properties(online-player-list PROPERTIES TIMEOUT 90)
      # Crime and combat on the official preset: shared wanted level, server-decided hits, death, respawn, items.
      add_test(NAME online-combat COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/online.ps1 $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client> -Combat)
      set_tests_properties(online-combat PROPERTIES TIMEOUT 300)
      # 0.2.43 starter weapons on the Online preset: player.starter_weapons on joining and after a respawn, only to a
      # client that asked (--starter-weapons, a SixM game client's option), and a bad [spawn] refused.
      if(SIXM_LARP_EXTENSION)
        add_test(NAME starter-weapons COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File
          ${CMAKE_CURRENT_SOURCE_DIR}/tests/starter-weapons.ps1 $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client>)
        set_tests_properties(starter-weapons PROPERTIES TIMEOUT 120)
        # 0.2.46 msix.interact on a real server with real clients; interact-tests stands in for the game module.
        add_test(NAME interact-e2e COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File
          ${CMAKE_CURRENT_SOURCE_DIR}/tests/interact-e2e.ps1 $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client> $<TARGET_FILE:interact-tests>)
        set_tests_properties(interact-e2e PROPERTIES TIMEOUT 120)
      endif()
      # 16 stand-in players on the official preset: capacity, 20 Hz tick, every client receives the other 15.
      add_test(NAME online-load16 COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/online.ps1 $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client> -Load16)
      set_tests_properties(online-load16 PROPERTIES TIMEOUT 120)
      if(msix_gameplay_VERSION VERSION_GREATER_EQUAL 0.4)
        # C011: character appearance with the example resources and the demo catalogue.
        add_test(NAME gameplay-appearance COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File
          ${CMAKE_CURRENT_SOURCE_DIR}/tests/gameplay-appearance.ps1 $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client>)
        set_tests_properties(gameplay-appearance PROPERTIES TIMEOUT 180)
      endif()
      if(msix_gameplay_VERSION VERSION_GREATER_EQUAL 0.5)
        # C013: networked vehicles with the example resources and three clients.
        add_test(NAME vehicles COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File
          ${CMAKE_CURRENT_SOURCE_DIR}/tests/vehicles.ps1 $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client>)
        set_tests_properties(vehicles PROPERTIES TIMEOUT 180)
        # Skyhook hoverbikes: grants, rockets, flares, a rider getting off in the air; off by default.
        add_test(NAME hoverbike-e2e COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File
          ${CMAKE_CURRENT_SOURCE_DIR}/tests/hoverbike-e2e.ps1 $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client>)
        set_tests_properties(hoverbike-e2e PROPERTIES TIMEOUT 180)
        # 0.2.41: seat capacity from the catalogue (4-, 2- and 1-seat models, a full car, a seat race, msix.vehicles.enter).
        add_test(NAME vehicle-seats COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File
          ${CMAKE_CURRENT_SOURCE_DIR}/tests/vehicle-seats.ps1 $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client>)
        set_tests_properties(vehicle-seats PROPERTIES TIMEOUT 180)
        # 0.2.41.6: no speed refusals (a jet at 250 m/s), a teleport as a relocation, riders in view with their vehicle.
        add_test(NAME vehicle-speed COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File
          ${CMAKE_CURRENT_SOURCE_DIR}/tests/vehicle-speed.ps1 $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client>)
        set_tests_properties(vehicle-speed PROPERTIES TIMEOUT 120)
        # 0.2.43: one look per car (vehicle.look, vehicle-look reports, capability gating with older clients).
        add_test(NAME vehicle-looks COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File
          ${CMAKE_CURRENT_SOURCE_DIR}/tests/vehicle-looks.ps1 $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client>)
        set_tests_properties(vehicle-looks PROPERTIES TIMEOUT 120)
        add_test(NAME cross-host COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File
          ${CMAKE_CURRENT_SOURCE_DIR}/tests/cross-host.ps1 $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client>)
        set_tests_properties(cross-host PROPERTIES TIMEOUT 180)
      endif()
    endif()
    add_test(NAME shared-world-gameplay COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/shared-world.ps1 $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client>)
    # Shared pedestrians (0.2.43): 3 capable headless clients + 1 legacy, owner samples, identical looks, re-own on leave.
    add_test(NAME shared-world-population COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/shared-population.ps1 $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client>)
    # 0.2.43 shared traffic and parked cars: same cars, paint, drivers, hand-over; carjacking seen by others, first paint wins.
    add_test(NAME shared-world-traffic COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/shared-traffic.ps1 $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client>)
    # People who drive for a script: two games in turn, one order, a server without a street of its own.
    add_test(NAME npc-drivers-e2e COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/npc-drivers.ps1 $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client>)
    # 0.2.43 fix (empty world): no configured spots, players standing still report the street around them; the server
    # fills it (people, traffic, parked cars) and hands their games over only once its pedestrians are drawn.
    add_test(NAME shared-world-spots COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/shared-spots.ps1 $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client>)
    add_test(NAME shared-world-carjack COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/shared-traffic-jack.ps1 $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client>)
    # 0.2.43 shared NPC sites: a bank site's NPCs on 3 headless clients + 1 legacy; police config (tests/police_sites.cpp
    # covers police on the wire).
    # Shared world v1 (feature/shared-world-v1): an NPC fight (engage + hand-over in place, forwarded hits, one death and one
# credit, the body gone for everyone together) and an adopted robbery clerk, on 4 headless clients + 1 legacy.
add_test(NAME shared-world-combat COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File
         ${CMAKE_CURRENT_SOURCE_DIR}/tests/shared-combat.ps1 $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client>)
add_test(NAME shared-world-police-sites COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/shared-police.ps1 $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client>)
    # UI replies and events within one record: paged inventories, characters and payees.
    add_test(NAME ui-limits COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/ui-limits.ps1 $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client>)
    set_tests_properties(ui-limits PROPERTIES TIMEOUT 120)
    # The resource API (docs/RESOURCE_API.md): UI methods, UI events and the store, end to end.
    add_test(NAME resource-api COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/resource-api.ps1 $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client>)
    set_tests_properties(resource-api PROPERTIES TIMEOUT 180)
    # A010: Windows clients against the Linux server in WSL2 (path of a Linux sixm-server build).
    set(SIXM_WSL_SERVER "" CACHE STRING "Linux path of a sixm-server built in WSL2 (enables linux-interop)")
    if(SIXM_WSL_SERVER)
      add_test(NAME linux-interop COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/linux-interop.ps1 $<TARGET_FILE:sixm-client> ${SIXM_WSL_SERVER})
      set_tests_properties(linux-interop PROPERTIES TIMEOUT 180 LABELS wsl RUN_SERIAL TRUE)
    endif()
    add_test(NAME discovery COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/discovery.ps1 $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client> $<TARGET_FILE:sixm-directory>)
    set_tests_properties(discovery PROPERTIES TIMEOUT 120)
  endif()
  if(SIXM_WITH_MSIX)
    add_executable(msix-record-tests tests/msix_records.cpp)
    target_link_libraries(msix-record-tests PRIVATE transport protocol msix::transport)
    msix_copy_runtime_dlls(msix-record-tests)
    add_test(NAME msix-loopback COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/loopback.ps1 $<TARGET_FILE:sixm-server> $<TARGET_FILE:sixm-client>
      $<TARGET_FILE:msix-record-tests>)
    set_tests_properties(msix-loopback PROPERTIES TIMEOUT 150)
  endif()
endif()

# Tests that need the game lists or a file this tree does not have are turned off, not failed (tests/needs.txt).
if(BUILD_TESTING)
  file(STRINGS ${CMAKE_CURRENT_SOURCE_DIR}/tools/creator/people.txt SIXM_PEOPLE_LIST REGEX "^[^#]" LIMIT_COUNT 1)
  file(STRINGS ${CMAKE_CURRENT_SOURCE_DIR}/tests/needs.txt SIXM_TEST_NEEDS REGEX "^[^#]")
  get_property(SIXM_ALL_TESTS DIRECTORY PROPERTY TESTS)
  foreach(need IN LISTS SIXM_TEST_NEEDS)
    string(REGEX MATCH "^([^ ]+) +(.+)$" _ "${need}")
    set(SIXM_NEED_TESTS "^(${CMAKE_MATCH_1})$")
    set(SIXM_NEED "${CMAKE_MATCH_2}")
    if(SIXM_NEED STREQUAL "lists")
      set(SIXM_HAVE_NEED ${SIXM_PEOPLE_LIST})
    elseif(SIXM_NEED STREQUAL "game-client")
      set(SIXM_HAVE_NEED ${SIXM_LARP_EXTENSION})
    else()
      file(GLOB SIXM_HAVE_NEED ${CMAKE_CURRENT_SOURCE_DIR}/${SIXM_NEED})
    endif()
    if(SIXM_HAVE_NEED)
      continue()
    endif()
    foreach(name IN LISTS SIXM_ALL_TESTS)
      if(name MATCHES "${SIXM_NEED_TESTS}")
        set_tests_properties(${name} PROPERTIES DISABLED TRUE)
      endif()
    endforeach()
  endforeach()
endif()
