# The taskbar and Dock are Wayland clients, independent of the compositor and WM.
add_library(vesper.panel.client STATIC client.cpp panel.cpp)
# Generated font tables and artwork are data, not client sources.
target_include_directories(vesper.panel.client SYSTEM PRIVATE ${CMAKE_SOURCE_DIR}/assets)
target_link_libraries(vesper.panel.client PUBLIC visor.ui vesper.wayland.protocol
                                         PRIVATE vesper.base vesper.han16 PkgConfig::VESPER_WAYLAND_CLIENT)

add_executable(vesper_panel main.cpp)
target_link_libraries(vesper_panel PRIVATE vesper.panel.client)
add_executable(vesper_dock main.cpp)
target_compile_definitions(vesper_dock PRIVATE VESPER_DOCK)
target_link_libraries(vesper_dock PRIVATE vesper.panel.client)
