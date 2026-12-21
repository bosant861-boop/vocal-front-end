cmake_minimum_required(VERSION 3.15)
set(VST3_SDK_ROOT "" CACHE PATH "Path to the Steinberg vst3sdk folder")
if(NOT VST3_SDK_ROOT)
  message(FATAL_ERROR "Set -DVST3_SDK_ROOT=<path to vst3sdk>")
endif()

set(SMTG_ENABLE_VSTGUI_SUPPORT OFF CACHE BOOL "" FORCE)
set(SMTG_ENABLE_VST3_PLUGIN_EXAMPLES OFF CACHE BOOL "" FORCE)
set(SMTG_CREATE_PLUGIN_LINK OFF CACHE BOOL "" FORCE)
set(SMTG_ENABLE_VST3_HOSTING_EXAMPLES OFF CACHE BOOL "" FORCE)

project(VocalFrontEnd VERSION 1.0.0)
set(CMAKE_CXX_STANDARD 17)
add_subdirectory(${VST3_SDK_ROOT} ${CMAKE_BINARY_DIR}/vst3sdk)
smtg_enable_vst3_sdk()

smtg_add_vst3plugin(VocalFrontEnd vocal_fe.cpp)
target_link_libraries(VocalFrontEnd PRIVATE sdk)
