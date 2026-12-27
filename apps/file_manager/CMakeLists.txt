# The browser and process owner also run in the headless filesystem tests.
add_library(vesper.files STATIC browser.cpp programs.cpp)
target_include_directories(vesper.files PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)

add_executable(vesper_files window.cpp view.cpp)
target_include_directories(vesper_files SYSTEM PRIVATE ${CMAKE_SOURCE_DIR}/assets)
target_link_libraries(vesper_files PRIVATE vesper.files vesper.base vesper.input visor.ui visor.host.wayland
                                           vesper.han16 vesper.wayland.protocol PkgConfig::VESPER_WAYLAND_CLIENT)
