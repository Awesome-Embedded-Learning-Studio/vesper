cmake_minimum_required(VERSION 3.28)
project(vesper LANGUAGES C CXX VERSION 0.1.0)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# C++20 modules are unused; disabling the scan keeps compile_commands.json free
# of GCC-only flags so clang-tidy and clangd parse it cleanly.
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)

set(VESPER_BACKEND "all" CACHE STRING "Display lane selection: all, fbdev, x11, or wayland")
set_property(CACHE VESPER_BACKEND PROPERTY STRINGS all fbdev x11 wayland)
if(NOT VESPER_BACKEND MATCHES "^(all|fbdev|x11|wayland)$")
    message(FATAL_ERROR "VESPER_BACKEND must be all, fbdev, x11, or wayland (got '${VESPER_BACKEND}')")
endif()

# The visor borrow: VISOR_ROOT lookup, the borrowed targets and the X11 tier.
include(cmake/visor.cmake)

# The third-party lane (zlib, libpng, libjpeg-turbo): static archives only,
# built before the layers so the base's image module can link them.
add_subdirectory(third_party)

option(VESPER_SANITIZE "ASan+UBSan switch" OFF)
option(VESPER_TSAN "TSan switch" OFF)

# The two sanitizers are configure-time exclusive: their runtimes cannot load
# into one process, so the conflict fails here instead of at link time.
if(VESPER_SANITIZE AND VESPER_TSAN)
    message(FATAL_ERROR "VESPER_SANITIZE and VESPER_TSAN are exclusive: separate build dirs, one switch each")
endif()

add_compile_options("$<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions;-fno-rtti;-fno-threadsafe-statics;-Wall;-Wextra;-Werror>")

if(VESPER_SANITIZE)
    add_compile_options(-fsanitize=address,undefined)
    add_link_options(-fsanitize=address,undefined)
endif()

if(VESPER_TSAN)
    add_compile_options(-fsanitize=thread)
    add_link_options(-fsanitize=thread)
endif()

# The frame engine is available even on builds without a display server.
add_library(vesper.compositor STATIC src/compositor/scene/scene.cpp
                                     src/compositor/scheduler/frame_scheduler.cpp
                                     src/compositor/composition/frame_plan.cpp)
target_include_directories(vesper.compositor PUBLIC ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(vesper.compositor PUBLIC visor.core)

# Keep the Visor adapter independent of device backends.
add_library(vesper.host.operations STATIC src/host/operations.cpp)
target_include_directories(vesper.host.operations PUBLIC ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(vesper.host.operations PUBLIC visor.host)

add_library(vesper.software STATIC src/compositor/output/host_output.cpp
                                   src/compositor/render/software/software_renderer.cpp)
target_link_libraries(vesper.software PUBLIC vesper.compositor vesper.host.operations)

add_library(vesper.input STATIC src/input/keymap.cpp)
target_include_directories(vesper.input PUBLIC ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(vesper.input PUBLIC vesper.host.operations)

if(VESPER_BACKEND STREQUAL "all" OR VESPER_BACKEND STREQUAL "wayland")
    include(cmake/wayland.cmake)
endif()

# The session layer: the private channel to windowed children, wire words
# plus the spawn. It sits under ui and beside host, linking only the core
# so both the desk and the standalone children can speak it.
add_library(vesper.session STATIC src/session/wire.cpp
                                    src/session/child_spawn.cpp)
target_include_directories(vesper.session PUBLIC ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(vesper.session PUBLIC visor.core PRIVATE vesper.host.operations)

add_library(vesper.host STATIC src/host/evdev_input.cpp src/host/fake_session_host.cpp
                               src/host/fbdev_device.cpp)
target_link_libraries(vesper.host PUBLIC vesper.input)

add_library(vesper.base STATIC src/base/images/libpbm/pbm.cpp src/base/shared_memory.cpp)
target_include_directories(vesper.base PUBLIC ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(vesper.base PUBLIC visor.core)

add_library(vesper.han16 STATIC assets/fonts/han16.cpp)
target_include_directories(vesper.han16 PRIVATE ${CMAKE_SOURCE_DIR}/assets)
target_link_libraries(vesper.han16 PUBLIC visor.core)

# Local desktop widgets contain neither the guest protocol nor an application.
add_library(
    vesper.ui STATIC
    src/ui/paint_pixels.cpp
    src/ui/desktop/desktop.cpp
    src/ui/icon/icon.cpp
    src/ui/window_frame/window_frame.cpp)
# The asset headers live outside src as art, so assets/ joins the include
# path: fonts arrive as "fonts/...", icons as "icons/...".
target_include_directories(vesper.ui PUBLIC ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/assets)
target_link_libraries(vesper.ui PUBLIC visor.ui)

add_library(vesper.remote STATIC src/ui/remote_canvas/remote_canvas.cpp)
target_link_libraries(vesper.remote PUBLIC vesper.ui vesper.session)

add_library(vesper.shell STATIC src/shell/panel.cpp src/shell/launcher.cpp)
target_link_libraries(vesper.shell PUBLIC vesper.ui)

add_library(vesper.runtime STATIC src/runtime/desktop_frame.cpp)
target_link_libraries(vesper.runtime PUBLIC vesper.ui vesper.compositor vesper.host.operations)

if(TARGET vesper.wayland)
    add_library(vesper.wm STATIC src/wm/window_manager.cpp src/wm/surface_input.cpp)
    target_link_libraries(vesper.wm PUBLIC vesper.ui vesper.wayland vesper.compositor
                                    PRIVATE vesper.input)
    add_library(vesper.wayland.runtime STATIC src/runtime/wayland_loop.cpp
                                              src/runtime/shell_session.cpp
                                              src/runtime/guest_spawn.cpp)
    target_link_libraries(vesper.wayland.runtime PUBLIC vesper.runtime vesper.wm vesper.xwayland)
endif()

add_subdirectory(apps/terminal)
if(TARGET vesper.wayland)
    add_subdirectory(apps/desktop_shell)
    add_subdirectory(apps/file_manager)
endif()

enable_testing()
add_subdirectory(tests)

# The eyeball and VM lanes are wired here, not inside the visor borrow: the
# examples link vesper.ui, so they can only join after this project's own
# targets exist. The fbdev example needs no display server and builds
# everywhere Linux headers do; the X11 one gates itself inside.
add_subdirectory(examples)

# Optional tooling lanes: clang-format and clang-tidy over vesper sources.
include(cmake/checks.cmake)
