cmake_minimum_required(VERSION 3.10)
project(MyProject VERSION 1.0.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY bin)

find_package(PkgConfig REQUIRED)
pkg_check_modules(WAYLAND_CLIENT REQUIRED wayland-client)
pkg_get_variable(WAYLAND_PROTOCOLS_DIR wayland-protocols pkgdatadir)

find_program(WAYLAND_SCANNER wayland-scanner REQUIRED)

set(GENERATED_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated")
file(MAKE_DIRECTORY "${GENERATED_DIR}")

if(NOT WAYLAND_PROTOCOLS_DIR)
    set(WAYLAND_PROTOCOLS_DIR "/usr/share/wayland-protocols")
endif()

find_file(XDG_SHELL_XML
    NAMES xdg-shell.xml
    PATHS
        "${CMAKE_CURRENT_SOURCE_DIR}/protocol"
        "${WAYLAND_PROTOCOLS_DIR}"
        "/usr/share/wayland-protocols"
        "/usr/local/share/wayland-protocols"
    PATH_SUFFIXES "stable/xdg-shell"
    REQUIRED
)

set(XDG_SHELL_HEADER "${GENERATED_DIR}/xdg-shell-client-protocol.h")
set(XDG_SHELL_CODE "${GENERATED_DIR}/xdg-shell-protocol.c")

add_custom_command(
    OUTPUT "${XDG_SHELL_HEADER}"
    COMMAND ${WAYLAND_SCANNER} client-header "${XDG_SHELL_XML}" "${XDG_SHELL_HEADER}"
    DEPENDS "${XDG_SHELL_XML}"
)

add_custom_command(
    OUTPUT "${XDG_SHELL_CODE}"
    COMMAND ${WAYLAND_SCANNER} private-code "${XDG_SHELL_XML}" "${XDG_SHELL_CODE}"
    DEPENDS "${XDG_SHELL_XML}"
)

add_custom_target(xdg_shell_codegen DEPENDS "${XDG_SHELL_HEADER}" "${XDG_SHELL_CODE}")

# Collect all source files from src directory
aux_source_directory(src SRC_FILES)

list(APPEND SRC_FILES "${XDG_SHELL_CODE}")

add_executable(${PROJECT_NAME} ${SRC_FILES})
add_dependencies(${PROJECT_NAME} xdg_shell_codegen)

target_include_directories(${PROJECT_NAME} PRIVATE src "${GENERATED_DIR}" ${WAYLAND_CLIENT_INCLUDE_DIRS})
target_link_libraries(${PROJECT_NAME} PRIVATE ${WAYLAND_CLIENT_LIBRARIES})
target_compile_options(${PROJECT_NAME} PRIVATE ${WAYLAND_CLIENT_CFLAGS_OTHER})
