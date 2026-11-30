#==============================================================================
# CMake build for Custom Weather Control Panel — X-Plane 12 native plugin (.xpl)
#==============================================================================
cmake_minimum_required(VERSION 3.16)
project(CustomWeatherPanel LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

#------------------------------------------------------------------------------
# Locate the X-Plane 12 SDK.  Set -DXPLANE_SDK_DIR="<path to SDK>" or export
# XPLANE_SDK_DIR before configuring.
#------------------------------------------------------------------------------
if(NOT DEFINED XPLANE_SDK_DIR OR XPLANE_SDK_DIR STREQUAL "")
    set(XPLANE_SDK_DIR "$ENV{XPLANE_SDK_DIR}")
endif()
if(NOT DEFINED XPLANE_SDK_DIR OR XPLANE_SDK_DIR STREQUAL "")
    if(APPLE)
        set(XPLANE_SDK_DIR "/Applications/X-Plane 12/Resources/plugins/SDK")
    elseif(WIN32)
        set(XPLANE_SDK_DIR "C:/X-Plane SDK")
    else()
        set(XPLANE_SDK_DIR "$ENV{HOME}/X-Plane SDK")
    endif()
endif()

set(XPLANE_INCLUDE_DIR "${XPLANE_SDK_DIR}/C headers/XPLM")
if(NOT EXISTS "${XPLANE_INCLUDE_DIR}/XPLMDefs.h")
    set(XPLANE_INCLUDE_DIR "${XPLANE_SDK_DIR}/headers/XPLM")
endif()
if(NOT EXISTS "${XPLANE_INCLUDE_DIR}/XPLMDefs.h")
    message(FATAL_ERROR
        "X-Plane 12 SDK headers not found in ${XPLANE_SDK_DIR}.\n"
        "  Pass -DXPLANE_SDK_DIR=\"<path to X-Plane SDK>\" to cmake.")
endif()

if(APPLE)
    set(XPLANE_LIB_DIR "${XPLANE_SDK_DIR}/Libs/Mac")
elseif(WIN32)
    set(XPLANE_LIB_DIR "${XPLANE_SDK_DIR}/Libs/Win")
else()
    set(XPLANE_LIB_DIR "${XPLANE_SDK_DIR}/Libs/Lin")
endif()
if(NOT IS_DIRECTORY "${XPLANE_LIB_DIR}")
    set(XPLANE_LIB_DIR "${XPLANE_SDK_DIR}/Libs")
endif()

#------------------------------------------------------------------------------
# Plugin target: a MODULE renamed to win.xpl / mac.xpl / lin.xpl
#------------------------------------------------------------------------------
add_library(CustomWeather MODULE main.cpp)

target_include_directories(CustomWeather PRIVATE "${XPLANE_INCLUDE_DIR}")

target_compile_definitions(CustomWeather PRIVATE XPLM400)
if(MSVC)
    target_compile_definitions(CustomWeather PRIVATE IBM _CRT_SECURE_NO_WARNINGS)
    target_compile_options(CustomWeather PRIVATE /W4 /WX- /EHsc /MD)
    find_library(XPLM_WIN_LIB NAMES XPLM_64 PATHS "${XPLANE_LIB_DIR}" NO_DEFAULT_PATH REQUIRED)
    target_link_libraries(CustomWeather PRIVATE "${XPLM_WIN_LIB}" opengl32.lib user32.lib)
elseif(APPLE)
    target_compile_definitions(CustomWeather PRIVATE APL)
    target_compile_options(CustomWeather PRIVATE -Wall -Wextra -O2)
    find_library(XPLM_FRAMEWORK NAMES XPLM PATHS "${XPLANE_LIB_DIR}" NO_DEFAULT_PATH REQUIRED)
    target_link_libraries(CustomWeather PRIVATE "${XPLM_FRAMEWORK}" "-framework OpenGL")
else()
    target_compile_definitions(CustomWeather PRIVATE LIN)
    target_compile_options(CustomWeather PRIVATE -Wall -Wextra -O2 -fPIC)
    find_library(XPLM_LIBRARY NAMES XPLM_64 PATHS "${XPLANE_LIB_DIR}" NO_DEFAULT_PATH REQUIRED)
    target_link_libraries(CustomWeather PRIVATE "${XPLM_LIBRARY}" GL)
endif()

# Output: win.xpl / mac.xpl / lin.xpl  (no "lib" prefix, no extra extension)
if(WIN32)
    set_target_properties(CustomWeather PROPERTIES OUTPUT_NAME win SUFFIX .xpl PREFIX "")
elseif(APPLE)
    set_target_properties(CustomWeather PROPERTIES OUTPUT_NAME mac SUFFIX .xpl PREFIX "")
else()
    set_target_properties(CustomWeather PROPERTIES OUTPUT_NAME lin SUFFIX .xpl PREFIX "")
endif()

#------------------------------------------------------------------------------
# Optional: install straight into X-Plane 12.
#   cmake --install build --prefix "<X-Plane 12>/Resources/plugins/CustomWeather/64"
#------------------------------------------------------------------------------
if(DEFINED XPLANE_INSTALL_DIR AND NOT XPLANE_INSTALL_DIR STREQUAL "")
    install(TARGETS CustomWeather
            RUNTIME DESTINATION "${XPLANE_INSTALL_DIR}"
            LIBRARY DESTINATION "${XPLANE_INSTALL_DIR}"
            ARCHIVE DESTINATION "${XPLANE_INSTALL_DIR}")
endif()