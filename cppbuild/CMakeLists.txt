cmake_minimum_required(VERSION 3.18)
project(UE4SSNativeMods)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
add_compile_definitions(IMGUI_DEFINE_MATH_OPERATORS)

include("${CMAKE_CURRENT_SOURCE_DIR}/nola_ue4ss.cmake")

add_subdirectory("${NOLA_RE_UE4SS_DIR}" ${CMAKE_BINARY_DIR}/RE-UE4SS)
get_filename_component(S2_SRC "${CMAKE_CURRENT_SOURCE_DIR}/../src" ABSOLUTE)
add_subdirectory(${S2_SRC} ${CMAKE_BINARY_DIR}/NolaNative)
