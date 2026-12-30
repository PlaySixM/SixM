#pragma once
// Whose services this build uses: the account service, the website, the folder on the player's PC. All of it comes from
// service.json (cmake/service.cmake). A test or tool built without CMake gets the neutral values below.
#if __has_include("sixm_service.hpp")
#include "sixm_service.hpp"
#else
#define SIXM_SERVICE_PRODUCT "SixM community build"
#define SIXM_SERVICE_FOLDER "SixM-community"
#define SIXM_SERVICE_ACCOUNTS ""
#define SIXM_SERVICE_WEBSITE ""
#define SIXM_SERVICE_SITE "the website"
#endif
