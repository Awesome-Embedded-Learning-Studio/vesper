# Keep the scene, planner and clock independently buildable. This test target
# must never acquire a dependency on a window system, widget tree or renderer.
add_executable(vesper.compositor.tests compositor/main.cpp compositor/frame_plan_tests.cpp
                                       compositor/frame_scheduler_tests.cpp)
target_include_directories(vesper.compositor.tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(vesper.compositor.tests PRIVATE vesper.compositor)
add_test(NAME vesper.compositor.tests COMMAND vesper.compositor.tests)

add_executable(vesper.tests main.cpp base/pbm_tests.cpp base/shared_memory_tests.cpp
                            ui/desktop_tests.cpp ui/window_frame_tests.cpp
                            ui/icon_tests.cpp shell/launcher_tests.cpp
                            apps/terminal_tests.cpp apps/pty_tests.cpp
                            input/keymap_tests.cpp host/evdev_input_tests.cpp
                            host/fake_host_tests.cpp host/fbdev_device_tests.cpp
                            session/wire_tests.cpp session/remote_canvas_tests.cpp
                            assets/font_tests.cpp runtime/pipeline_tests.cpp)
# The harness headers (cases.hpp, testing.hpp) stay at the tests root, so the
# subfolder cases reach them through this include path.
target_include_directories(vesper.tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(vesper.tests PRIVATE vesper.runtime vesper.software vesper.shell vesper.terminal
                                           vesper.base vesper.remote vesper.host vesper.han16 visor.host.posix)
if(TARGET vesper.wayland)
    target_sources(vesper.tests PRIVATE protocol/server_tests.cpp protocol/sparring_client.cpp
                                        protocol/shm_tests.cpp protocol/surface_tests.cpp
                                        protocol/shell_tests.cpp protocol/seat_tests.cpp
                                        protocol/selection_tests.cpp protocol/xwayland_tests.cpp
                                        wm/window_manager_tests.cpp
                                        runtime/cadence_tests.cpp runtime/guest_spawn_tests.cpp
                                        apps/terminal_app_tests.cpp apps/file_manager_tests.cpp)
    # The compositor lane rides the system wayland client beside the server: the
    # sparring partner speaks wl_shm and xdg words of its own, in process.
    target_link_libraries(vesper.tests PRIVATE vesper.wayland.runtime vesper.files
                                             PkgConfig::VESPER_WAYLAND_CLIENT)
    target_compile_definitions(vesper.tests PRIVATE VESPER_WAYLAND_TESTS)
    # The terminal app judgment births the real program; the generator hands
    # its built path over as a word.
    target_compile_definitions(vesper.tests PRIVATE
        VESPER_TERMINAL_PATH="$<TARGET_FILE:vesper_terminal>")
    add_dependencies(vesper.tests vesper_terminal)

    add_executable(vesper.panel.tests apps/desktop_shell_tests.cpp)
    target_include_directories(vesper.panel.tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_SOURCE_DIR}/apps)
    target_link_libraries(vesper.panel.tests PRIVATE vesper.panel.client PkgConfig::VESPER_WAYLAND_CLIENT)
    add_test(NAME vesper.panel.tests COMMAND vesper.panel.tests)

    # Only the test process needs both the compositor and an ordinary Wayland client.
    add_executable(vesper.panel.integration apps/desktop_shell_integration.cpp protocol/sparring_client.cpp)
    target_include_directories(vesper.panel.integration PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(vesper.panel.integration PRIVATE vesper.wayland.runtime visor.host.posix
                                                          PkgConfig::VESPER_WAYLAND_CLIENT)
    target_compile_definitions(vesper.panel.integration PRIVATE
        VESPER_PANEL_PATH="$<TARGET_FILE:vesper_panel>" VESPER_DOCK_PATH="$<TARGET_FILE:vesper_dock>")
    add_dependencies(vesper.panel.integration vesper_panel vesper_dock)
    add_test(NAME vesper.panel.integration COMMAND vesper.panel.integration)
    set_tests_properties(vesper.panel.integration PROPERTIES TIMEOUT 20)

    add_executable(vesper.desktop.integration runtime/desktop_integration.cpp)
    target_include_directories(vesper.desktop.integration PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(vesper.desktop.integration PRIVATE vesper.wayland.runtime vesper.software visor.host.posix)
    target_compile_definitions(vesper.desktop.integration PRIVATE
        VESPER_PANEL_PATH="$<TARGET_FILE:vesper_panel>" VESPER_DOCK_PATH="$<TARGET_FILE:vesper_dock>"
        VESPER_FILES_PATH="$<TARGET_FILE:vesper_files>" VESPER_TERMINAL_PATH="$<TARGET_FILE:vesper_terminal>")
    add_dependencies(vesper.desktop.integration vesper_panel vesper_dock vesper_files vesper_terminal wl_block)
    add_test(NAME vesper.desktop.integration COMMAND vesper.desktop.integration $<TARGET_FILE:wl_block>)
    set(_desktop_tests vesper.desktop.integration)
    set(VESPER_QT_CALCULATOR "" CACHE FILEPATH "Optional CFDesktop Qt calculator executable for desktop input tests")
    if(VESPER_QT_CALCULATOR)
        if(NOT EXISTS "${VESPER_QT_CALCULATOR}" OR IS_DIRECTORY "${VESPER_QT_CALCULATOR}")
            message(FATAL_ERROR "VESPER_QT_CALCULATOR must name the CFDesktop calculator executable")
        endif()
        foreach(input IN ITEMS mouse keyboard)
            add_test(NAME vesper.desktop.qt.${input}
                     COMMAND vesper.desktop.integration "${VESPER_QT_CALCULATOR}" --${input})
            set_tests_properties(vesper.desktop.qt.${input} PROPERTIES ENVIRONMENT "QT_SCALE_FACTOR=1")
            list(APPEND _desktop_tests vesper.desktop.qt.${input})
        endforeach()
    endif()
    set_tests_properties(${_desktop_tests} PROPERTIES TIMEOUT 30)
    set_tests_properties(vesper.panel.tests vesper.panel.integration ${_desktop_tests} PROPERTIES
        FAIL_REGULAR_EXPRESSION "AddressSanitizer;LeakSanitizer;ThreadSanitizer;runtime error:")
endif()

add_test(NAME vesper.tests COMMAND vesper.tests)
if(VESPER_SANITIZE OR VESPER_TSAN)
    # Guest processes can fail after their final frame. Their diagnostics
    # must fail the test even when the compositor itself exits successfully.
    set_tests_properties(vesper.tests vesper.compositor.tests PROPERTIES FAIL_REGULAR_EXPRESSION
        "AddressSanitizer;LeakSanitizer;ThreadSanitizer;runtime error:")
endif()
