cmake_minimum_required(VERSION 3.28...3.30)

option(ENABLE_TERMUX_CAMERA "Build Termux:API camera source" OFF)

if(NOT ENABLE_TERMUX_CAMERA)
  return()
endif()

find_package(JPEG REQUIRED)

add_library(termux-camera MODULE)
add_library(OBS::termux-camera ALIAS termux-camera)

target_sources(termux-camera PRIVATE termux-camera.c)

target_link_libraries(termux-camera PRIVATE OBS::libobs JPEG::JPEG)

set_target_properties_obs(termux-camera PROPERTIES FOLDER plugins PREFIX "")