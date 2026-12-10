cmake_minimum_required(VERSION 3.28...3.30)

option(ENABLE_TERMUX_MIC "Build Termux:API microphone source" OFF)

if(NOT ENABLE_TERMUX_MIC)
  return()
endif()

add_library(termux-mic MODULE)
add_library(OBS::termux-mic ALIAS termux-mic)

target_sources(termux-mic PRIVATE termux-mic.c)

target_link_libraries(termux-mic PRIVATE OBS::libobs)

set_target_properties_obs(termux-mic PROPERTIES FOLDER plugins PREFIX "")