cmake_minimum_required(VERSION 3.15)
project(GroundServices CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Path to the unzipped X-Plane SDK (the folder that contains CHeaders/ and Libraries/)
set(XPSDK "" CACHE PATH "X-Plane SDK folder")
if(NOT XPSDK)
  message(FATAL_ERROR "Pass the SDK folder: cmake -DXPSDK=/path/to/XPSDK ..")
endif()

if(WIN32)
  set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded")   # no VC++ redistributable needed
endif()
if(APPLE)
  set(CMAKE_OSX_ARCHITECTURES "x86_64;arm64")
  set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0")
endif()

add_library(GroundServices MODULE src/ground_services.cpp)

target_include_directories(GroundServices PRIVATE ${XPSDK}/CHeaders/XPLM)
target_compile_definitions(GroundServices PRIVATE XPLM200=1 XPLM210=1 XPLM300=1 XPLM301=1)

# Output layout X-Plane expects: GroundServices/64/<win|mac|lin>.xpl
set(OUTDIR "$<1:${CMAKE_BINARY_DIR}/GroundServices/64>")
set_target_properties(GroundServices PROPERTIES
  PREFIX "" SUFFIX ".xpl"
  LIBRARY_OUTPUT_DIRECTORY ${OUTDIR}
  RUNTIME_OUTPUT_DIRECTORY ${OUTDIR})

if(WIN32)
  target_compile_definitions(GroundServices PRIVATE IBM=1)
  target_link_directories(GroundServices PRIVATE ${XPSDK}/Libraries/Win)
  target_link_libraries(GroundServices PRIVATE XPLM_64)
  set_target_properties(GroundServices PROPERTIES OUTPUT_NAME win)
elseif(APPLE)
  target_compile_definitions(GroundServices PRIVATE APL=1)
  find_library(XPLM_FW XPLM PATHS ${XPSDK}/Libraries/Mac NO_DEFAULT_PATH)
  target_link_libraries(GroundServices PRIVATE ${XPLM_FW})
  set_target_properties(GroundServices PROPERTIES OUTPUT_NAME mac)
else()
  target_compile_definitions(GroundServices PRIVATE LIN=1)
  target_compile_options(GroundServices PRIVATE -fvisibility=hidden)
  set_target_properties(GroundServices PROPERTIES OUTPUT_NAME lin)
endif()
