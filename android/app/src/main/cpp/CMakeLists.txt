cmake_minimum_required(VERSION 3.22.1)
project(poketdroid C)

set(CORE ${CMAKE_CURRENT_SOURCE_DIR}/../../../../../core)
add_library(poketdroid SHARED
    ps_jni.c
    ${CORE}/ps_core.c
    ${CORE}/ps_arm_extra.c
    ${CORE}/mgba-arm/src/arm.c
    ${CORE}/mgba-arm/src/isa-arm.c
    ${CORE}/mgba-arm/src/isa-thumb.c)
target_include_directories(poketdroid PRIVATE ${CORE} ${CORE}/mgba-arm/include)
target_compile_options(poketdroid PRIVATE -O2 -w)
target_link_libraries(poketdroid log)
