# The eyeball lane: built when X11 is present, run by hand, never by CTest.
if(X11_FOUND)
    add_executable(x11_desktop x11_desktop.cpp)
    target_link_libraries(x11_desktop PRIVATE vesper.runtime vesper.software vesper.shell
                                              vesper.terminal vesper.base visor.host.x11)
else()
    message(STATUS "X11 not found: the eyeball example is skipped")
endif()

# The Wayland eyeball lane: the X11 desk's same scene on the second real host.
# Same treatment -- built when the pieces are there, run by hand, never by
# CTest.
if(VESPER_WAYLAND_FOUND)
    add_executable(wayland_desktop wayland_desktop.cpp)
    target_link_libraries(wayland_desktop PRIVATE vesper.runtime vesper.software vesper.shell
                                                  vesper.terminal vesper.base vesper.remote
                                                  visor.host.wayland visor.host.posix)
else()
    message(STATUS "wayland pieces not found: the wayland eyeball example is skipped")
endif()

# The D6a minimal child: the bouncing square speaking the private channel,
# a standalone binary with no desk and no canvas -- run by hand, spawned by
# the desk's example lane.
add_executable(d6_block_child d6_block_child.cpp)
target_link_libraries(d6_block_child PRIVATE vesper.session)

# The VM lane: the bare-framebuffer desk the initramfs runs under QEMU. It
# needs no display server, only Linux fbdev/evdev headers, so it builds on
# every Linux host even where no /dev/fb0 exists to run it against.
if(VESPER_BACKEND STREQUAL "all" OR VESPER_BACKEND STREQUAL "fbdev")
    add_executable(fbdev_desktop fbdev_desktop.cpp)
    target_link_libraries(fbdev_desktop PRIVATE vesper.runtime vesper.software vesper.shell
                                                vesper.host vesper.terminal vesper.han16)
endif()

# The C5 live judgment's X guest: a real X11 program against the bridge.
# Xlib is the eyeball lane's own system library.
if(X11_FOUND)
    add_executable(xhello xhello.cpp)
    target_link_libraries(xhello PRIVATE X11::X11)
endif()

# The compositor eyeball lane (the C series): the desk as a Wayland client
# of its host and a Wayland server for its own guests, one window. Needs
# the wayland client pieces for the output side, so it rides the same
# optional gate the wayland eyeball lane does.
if(VESPER_WAYLAND_FOUND)
    add_executable(compositor_desktop compositor_desktop.cpp)
    add_dependencies(compositor_desktop vesper_panel vesper_dock vesper_files vesper_terminal)
    target_link_libraries(compositor_desktop PRIVATE vesper.wayland.runtime vesper.software vesper.shell
                                                     vesper.input visor.host.wayland visor.host.posix)
else()
    message(STATUS "wayland pieces not found: the compositor eyeball example is skipped")
endif()

# The compositor lane's living guest: a small Wayland client that bounces
# on whatever desk carries it -- run it with WAYLAND_DISPLAY pointing at
# the compositor example's printed socket.
if(VESPER_WAYLAND_FOUND)
    add_executable(wl_block wl_block.cpp)
    target_compile_definitions(wl_block PRIVATE _GNU_SOURCE) # memfd_create
    target_link_libraries(wl_block PRIVATE PkgConfig::VESPER_WAYLAND_CLIENT
                                          vesper.wayland.protocol)

    # The clipboard lane's two demo cars (A1's first riders): one process
    # puts a word on the desk's selection when clicked, one takes it off.
    # Run the pair beside the compositor example, one shell each:
    #   WAYLAND_DISPLAY=<socket> clip_pair copy
    #   WAYLAND_DISPLAY=<socket> clip_pair paste
    add_executable(clip_pair clip_pair.cpp)
    target_compile_definitions(clip_pair PRIVATE _GNU_SOURCE) # memfd_create
    target_link_libraries(clip_pair PRIVATE PkgConfig::VESPER_WAYLAND_CLIENT
                                            vesper.wayland.protocol)
endif()
