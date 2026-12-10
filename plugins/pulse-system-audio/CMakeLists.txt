cmake_minimum_required(VERSION 3.28...3.30)

option(ENABLE_PULSE_SYSTEM_AUDIO "Build PulseAudio system audio (loopback) source" OFF)

if(NOT ENABLE_PULSE_SYSTEM_AUDIO)
  return()
endif()

add_library(pulse-system-audio MODULE)
add_library(OBS::pulse-system-audio ALIAS pulse-system-audio)

target_sources(pulse-system-audio PRIVATE pulse-system-audio.c)

target_link_libraries(pulse-system-audio PRIVATE OBS::libobs)

set_target_properties_obs(pulse-system-audio PROPERTIES FOLDER plugins PREFIX "")