# The terminal lane (the roadmap's T series): the terminal as its own program,
# out of the desk's library. The static library keeps the pieces any terminal
# host needs. Only the shared keymap and Visor are needed by the client.
add_library(vesper.terminal STATIC
    host/pty.cpp
    ui/pty_source/pty_source.cpp
    ui/terminal/terminal.cpp)
# The lane's tree spells its includes the way src/ always has ("ui/terminal/...",
# "host/..."), and the fonts ride the shared assets root every terminal
# consumer already reaches them through.
target_include_directories(vesper.terminal PUBLIC ${CMAKE_SOURCE_DIR}/apps/terminal
                                        PUBLIC ${CMAKE_SOURCE_DIR}/assets)
target_link_libraries(vesper.terminal PUBLIC visor.ui vesper.input)

# The program itself: one Wayland client linked lean on purpose -- the
# protocol's client half only, so the binary carries neither the compositor
# server nor the session channel.
if(TARGET vesper.wayland)
    add_executable(vesper_terminal app/terminal_app.cpp)
    target_link_libraries(vesper_terminal PRIVATE vesper.terminal vesper.base vesper.han16
                                          PRIVATE PkgConfig::VESPER_WAYLAND_CLIENT
                                          PRIVATE vesper.wayland.protocol)
endif()
