# Optional guest protocols. No renderer or desktop policy is linked here.
# vesper grows into a Wayland server beside its host-table output. The server
# speaks the system libwayland and generates its protocol code with the
# system wayland-scanner from the system's protocol XML -- the same line the
# eyeball lane above draws: nothing vendored, third_party grows by nothing.
#
# Unlike the eyeball lanes this one is mainline: the C-series judgments run
# headless inside vesper.tests, so missing pieces are configure errors rather
# than quietly skipped lanes.
find_package(PkgConfig REQUIRED)
pkg_check_modules(VESPER_WAYLAND_SERVER REQUIRED IMPORTED_TARGET wayland-server>=1.26)
pkg_check_modules(VESPER_WAYLAND_CLIENT REQUIRED IMPORTED_TARGET wayland-client>=1.26)
pkg_check_modules(VESPER_XCB REQUIRED IMPORTED_TARGET xcb xcb-composite)
pkg_check_modules(VESPER_WAYLAND_PROTOCOLS REQUIRED wayland-protocols>=1.30)
pkg_get_variable(VESPER_WAYLAND_PROTOCOLS_DATADIR wayland-protocols pkgdatadir)
# Some distributions keep the scanner beside libwayland in sbin, which
# find_program does not search by default, so the package prefix hints it.
find_program(VESPER_WAYLAND_SCANNER REQUIRED NAMES wayland-scanner
             HINTS "${VESPER_WAYLAND_SERVER_PREFIX}/bin"
                   "${VESPER_WAYLAND_SERVER_PREFIX}/../sbin"
                   "${VESPER_WAYLAND_SERVER_PREFIX}/sbin")

set(VESPER_COMPOSITOR_GEN ${CMAKE_BINARY_DIR}/generated/compositor)
set(VESPER_COMPOSITOR_XDG_XML
    ${VESPER_WAYLAND_PROTOCOLS_DATADIR}/stable/xdg-shell/xdg-shell.xml)
add_custom_command(
    OUTPUT ${VESPER_COMPOSITOR_GEN}/xdg-shell-protocol.c
           ${VESPER_COMPOSITOR_GEN}/xdg-shell-server-protocol.h
           ${VESPER_COMPOSITOR_GEN}/xdg-shell-client-protocol.h
    COMMAND ${CMAKE_COMMAND} -E make_directory ${VESPER_COMPOSITOR_GEN}
    COMMAND ${VESPER_WAYLAND_SCANNER} server-header ${VESPER_COMPOSITOR_XDG_XML}
            ${VESPER_COMPOSITOR_GEN}/xdg-shell-server-protocol.h
    COMMAND ${VESPER_WAYLAND_SCANNER} client-header ${VESPER_COMPOSITOR_XDG_XML}
            ${VESPER_COMPOSITOR_GEN}/xdg-shell-client-protocol.h
    COMMAND ${VESPER_WAYLAND_SCANNER} private-code ${VESPER_COMPOSITOR_XDG_XML}
            ${VESPER_COMPOSITOR_GEN}/xdg-shell-protocol.c
    DEPENDS ${VESPER_COMPOSITOR_XDG_XML}
    COMMENT "wayland-scanner 生成 xdg-shell 服务端与客户端代码"
    VERBATIM)
set_source_files_properties(${VESPER_COMPOSITOR_GEN}/xdg-shell-protocol.c
                            PROPERTIES LANGUAGE C)

# One protocol library serves both sides: the private code carries the
# interface tables the server and the client headers both name, so compiling
# it once keeps every symbol single while the compositor and the sparring
# test client each bring their own header. Generated code is a guest, not
# house code: SYSTEM keeps the check lanes from reading it as vesper's own.
set(VESPER_SHELL_XML ${CMAKE_CURRENT_LIST_DIR}/../src/protocol/wayland/vesper-shell-v1.xml)
set(VESPER_SHELL_GEN ${VESPER_COMPOSITOR_GEN}/vesper-shell-v1)
add_custom_command(
    OUTPUT ${VESPER_SHELL_GEN}-protocol.c ${VESPER_SHELL_GEN}-server-protocol.h
           ${VESPER_SHELL_GEN}-client-protocol.h
    COMMAND ${CMAKE_COMMAND} -E make_directory ${VESPER_COMPOSITOR_GEN}
    COMMAND ${VESPER_WAYLAND_SCANNER} server-header ${VESPER_SHELL_XML} ${VESPER_SHELL_GEN}-server-protocol.h
    COMMAND ${VESPER_WAYLAND_SCANNER} client-header ${VESPER_SHELL_XML} ${VESPER_SHELL_GEN}-client-protocol.h
    COMMAND ${VESPER_WAYLAND_SCANNER} private-code ${VESPER_SHELL_XML} ${VESPER_SHELL_GEN}-protocol.c
    DEPENDS ${VESPER_SHELL_XML}
    VERBATIM)
add_library(vesper.wayland.protocol STATIC ${VESPER_COMPOSITOR_GEN}/xdg-shell-protocol.c
                                          ${VESPER_SHELL_GEN}-protocol.c)
target_include_directories(vesper.wayland.protocol SYSTEM INTERFACE ${VESPER_COMPOSITOR_GEN})

# _GNU_SOURCE supplies memfd_create for the seat keymap.
add_library(vesper.wayland STATIC
    src/protocol/wayland/server.cpp
    src/protocol/wayland/panel_channel.cpp
    src/protocol/wayland/shell.cpp
    src/protocol/wayland/shm.cpp
    src/protocol/wayland/seat.cpp
    src/protocol/wayland/surface.cpp
    src/protocol/wayland/selection.cpp)
target_include_directories(vesper.wayland PUBLIC ${CMAKE_SOURCE_DIR}/src)
target_compile_definitions(vesper.wayland PRIVATE _GNU_SOURCE)
target_link_libraries(vesper.wayland PUBLIC visor.core vesper.wayland.protocol
                                           PkgConfig::VESPER_WAYLAND_SERVER)

add_library(vesper.xwayland STATIC src/protocol/xwayland/xwayland.cpp)
target_link_libraries(vesper.xwayland PUBLIC vesper.wayland PRIVATE PkgConfig::VESPER_XCB vesper.host.operations)
