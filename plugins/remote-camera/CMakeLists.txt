cmake_minimum_required(VERSION 3.28...3.30)

option(ENABLE_REMOTE_CAMERA "Build remote network camera source" OFF)

if(NOT ENABLE_REMOTE_CAMERA)
  return()
endif()

find_package(JPEG REQUIRED)

add_library(remote-camera MODULE)
add_library(OBS::remote-camera ALIAS remote-camera)

target_sources(remote-camera PRIVATE remote-camera.c)

target_link_libraries(remote-camera PRIVATE OBS::libobs JPEG::JPEG)

set_target_properties_obs(remote-camera PROPERTIES FOLDER plugins PREFIX "")