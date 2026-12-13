cmake_minimum_required(VERSION 3.28...3.30)

find_package(Qt6 REQUIRED COMPONENTS Widgets)

add_library(pyviz MODULE pyviz.c pyviz-editor.cpp)
target_link_libraries(pyviz PRIVATE OBS::libobs Qt6::Widgets)
target_compile_features(pyviz PRIVATE cxx_std_17)
set_target_properties(pyviz PROPERTIES PREFIX "" FOLDER plugins)
