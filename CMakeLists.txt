cmake_minimum_required(VERSION 3.15)
project(XPlanePlugins CXX)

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

# add_xp_plugin(<target> <source> <output folder under build/>)
# Output layout X-Plane expects: <folder>/64/<win|mac|lin>.xpl
function(add_xp_plugin NAME SRC OUTSUB)
  add_library(${NAME} MODULE ${SRC})
  target_include_directories(${NAME} PRIVATE ${XPSDK}/CHeaders/XPLM ${XPSDK}/CHeaders/Widgets)
  target_compile_definitions(${NAME} PRIVATE XPLM200=1 XPLM210=1 XPLM300=1 XPLM301=1)

  set(OUTDIR "$<1:${CMAKE_BINARY_DIR}/${OUTSUB}/64>")
  set_target_properties(${NAME} PROPERTIES
    PREFIX "" SUFFIX ".xpl"
    LIBRARY_OUTPUT_DIRECTORY ${OUTDIR}
    RUNTIME_OUTPUT_DIRECTORY ${OUTDIR})

  if(WIN32)
    target_compile_definitions(${NAME} PRIVATE IBM=1)
    target_link_directories(${NAME} PRIVATE ${XPSDK}/Libraries/Win)
    target_link_libraries(${NAME} PRIVATE XPLM_64)
    if(EXISTS ${XPSDK}/Libraries/Win/XPWidgets_64.lib)
      target_link_libraries(${NAME} PRIVATE XPWidgets_64)
    endif()
    set_target_properties(${NAME} PROPERTIES OUTPUT_NAME win)
  elseif(APPLE)
    target_compile_definitions(${NAME} PRIVATE APL=1)
    find_library(XPLM_FW_${NAME} XPLM PATHS ${XPSDK}/Libraries/Mac NO_DEFAULT_PATH)
    target_link_libraries(${NAME} PRIVATE ${XPLM_FW_${NAME}})
    find_library(XPW_FW_${NAME} XPWidgets PATHS ${XPSDK}/Libraries/Mac NO_DEFAULT_PATH)
    if(XPW_FW_${NAME})
      target_link_libraries(${NAME} PRIVATE ${XPW_FW_${NAME}})
    endif()
    set_target_properties(${NAME} PROPERTIES OUTPUT_NAME mac)
  else()
    target_compile_definitions(${NAME} PRIVATE LIN=1)
    target_compile_options(${NAME} PRIVATE -fvisibility=hidden)
    set_target_properties(${NAME} PROPERTIES OUTPUT_NAME lin)
  endif()
endfunction()

# Ground Services (pushback + refuel)  ->  GroundServices/64/win.xpl
add_xp_plugin(GroundServices src/ground_services.cpp GroundServices)

# Visual Enhancer (slider panel + looks) -> GroundServices/VisualEnhancer/64/win.xpl
# (nested so the existing cloud workflow still packages it without changes)
add_xp_plugin(VisualEnhancer src/visual_enhancer.cpp GroundServices/VisualEnhancer)

# Weather Controller (modern custom-drawn weather panel, XPLM400)
#   -> GroundServices/CustomWeather/64/win.xpl   (move the CustomWeather folder into plugins/)
# Needs OpenGL headers (Windows SDK / Xcode / libgl1-mesa-dev); skipped if they are missing.
find_package(OpenGL)
if(TARGET OpenGL::GL)
  add_xp_plugin(CustomWeather src/weather_controller/main.cpp GroundServices/CustomWeather)
  target_compile_definitions(CustomWeather PRIVATE XPLM302=1 XPLM303=1 XPLM400=1)
  target_link_libraries(CustomWeather PRIVATE OpenGL::GL)
else()
  message(WARNING "OpenGL not found - skipping the CustomWeather plugin")
endif()
