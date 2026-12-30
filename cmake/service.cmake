# The services of this distribution (service.json): read once here, written to generated/sixm_service.hpp for the C++ code.
# No other file of the program names an address, a folder or an id of its own; tests/service_places.py checks that.
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/official/settings.cmake")
  include("${CMAKE_CURRENT_SOURCE_DIR}/official/settings.cmake")
endif()
set(SIXM_SERVICE_FILE "${CMAKE_CURRENT_SOURCE_DIR}/service.json" CACHE FILEPATH "The services this build uses (service.json)")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${SIXM_SERVICE_FILE}")
file(READ "${SIXM_SERVICE_FILE}" _service)
foreach(_field IN ITEMS product folder accounts website discord_app phone_market)
  string(JSON SIXM_SERVICE_${_field} ERROR_VARIABLE _error GET "${_service}" ${_field})
  if(_error)
    message(FATAL_ERROR "${SIXM_SERVICE_FILE}: ${_field}: ${_error}")
  endif()
  if(SIXM_SERVICE_${_field} MATCHES "[\"\\\\\n]")
    message(FATAL_ERROR "${SIXM_SERVICE_FILE}: ${_field} holds a character it may not")
  endif()
endforeach()
foreach(_field IN ITEMS accounts website phone_market)
  if(SIXM_SERVICE_${_field} AND NOT SIXM_SERVICE_${_field} MATCHES "^https://[a-z0-9.-]+(:[0-9]+)?$")
    message(FATAL_ERROR "${SIXM_SERVICE_FILE}: ${_field} must be an https:// address without a path, or empty")
  endif()
endforeach()
if(NOT SIXM_SERVICE_folder MATCHES "^[A-Za-z0-9 ._-]+$" OR NOT SIXM_SERVICE_product)
  message(FATAL_ERROR "${SIXM_SERVICE_FILE}: folder and product may not be empty")
endif()
string(REGEX REPLACE "^https://" "" SIXM_SERVICE_site "${SIXM_SERVICE_website}")
if(NOT SIXM_SERVICE_site)
  set(SIXM_SERVICE_site "the website")
endif()
set(SIXM_GENERATED_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated")
file(CONFIGURE OUTPUT "${SIXM_GENERATED_DIR}/sixm_service.hpp" CONTENT [[
// Written by cmake/service.cmake from service.json. Do not edit.
#pragma once
#define SIXM_SERVICE_PRODUCT "@SIXM_SERVICE_product@"
#define SIXM_SERVICE_FOLDER "@SIXM_SERVICE_folder@"      // below %LOCALAPPDATA%
#define SIXM_SERVICE_ACCOUNTS "@SIXM_SERVICE_accounts@"  // the account service ("" = none)
#define SIXM_SERVICE_WEBSITE "@SIXM_SERVICE_website@"    // "" = none
#define SIXM_SERVICE_SITE "@SIXM_SERVICE_site@"          // the website's name in a sentence
]] @ONLY)
include_directories(BEFORE "${SIXM_GENERATED_DIR}")
message(STATUS "SixM services: ${SIXM_SERVICE_FILE} (accounts: ${SIXM_SERVICE_accounts})")
