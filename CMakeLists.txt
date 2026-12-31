cmake_minimum_required(VERSION 3.21)
project(elve-shell VERSION 2.0.0 LANGUAGES CXX C)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

find_package(Qt6 6.6 REQUIRED COMPONENTS Widgets DBus Network)
find_package(LayerShellQt REQUIRED)
find_package(PkgConfig REQUIRED)
pkg_check_modules(WAYLAND REQUIRED IMPORTED_TARGET wayland-client)
find_program(WAYLAND_SCANNER wayland-scanner REQUIRED)

file(GLOB SOURCES CONFIGURE_DEPENDS src/*.h src/*.cpp src/*/*.h src/*/*.cpp)

set(GEN ${CMAKE_CURRENT_BINARY_DIR}/protocols)
file(MAKE_DIRECTORY ${GEN})
set(PROTO_SOURCES)
foreach(PROTO wlr-foreign-toplevel-management-unstable-v1 ext-background-effect-v1 kde-blur)
  set(XML ${CMAKE_CURRENT_SOURCE_DIR}/protocols/${PROTO}.xml)
  add_custom_command(OUTPUT ${GEN}/${PROTO}.h ${GEN}/${PROTO}.c
    COMMAND ${WAYLAND_SCANNER} client-header ${XML} ${GEN}/${PROTO}.h
    COMMAND ${WAYLAND_SCANNER} private-code ${XML} ${GEN}/${PROTO}.c
    DEPENDS ${XML} VERBATIM)
  list(APPEND PROTO_SOURCES ${GEN}/${PROTO}.c)
endforeach()

add_executable(elve-shell ${SOURCES} ${PROTO_SOURCES} resources.qrc)
target_include_directories(elve-shell PRIVATE src ${GEN})
target_link_libraries(elve-shell PRIVATE Qt6::Widgets Qt6::DBus Qt6::Network Qt6::GuiPrivate
  LayerShellQt::Interface PkgConfig::WAYLAND)

include(GNUInstallDirs)
install(TARGETS elve-shell DESTINATION ${CMAKE_INSTALL_BINDIR})
install(PROGRAMS scripts/elve-session DESTINATION ${CMAKE_INSTALL_BINDIR})
install(DIRECTORY gnome-extension/elve-shell@elve DESTINATION ${CMAKE_INSTALL_DATADIR}/gnome-shell/extensions)
# GNOME only reads a compiled schema; without it the extension cannot register its shortcuts.
find_program(GLIB_COMPILE_SCHEMAS glib-compile-schemas REQUIRED)
add_custom_command(OUTPUT ${CMAKE_BINARY_DIR}/gschemas.compiled
  COMMAND ${GLIB_COMPILE_SCHEMAS} --targetdir=${CMAKE_BINARY_DIR} ${CMAKE_SOURCE_DIR}/gnome-extension/elve-shell@elve/schemas
  DEPENDS gnome-extension/elve-shell@elve/schemas/org.gnome.shell.extensions.elve-shell.gschema.xml VERBATIM)
add_custom_target(gnome-schemas ALL DEPENDS ${CMAKE_BINARY_DIR}/gschemas.compiled)
install(FILES ${CMAKE_BINARY_DIR}/gschemas.compiled
  DESTINATION ${CMAKE_INSTALL_DATADIR}/gnome-shell/extensions/elve-shell@elve/schemas)
configure_file(scripts/org.elve.Shell.desktop.in ${CMAKE_BINARY_DIR}/org.elve.Shell.desktop @ONLY)
install(FILES ${CMAKE_BINARY_DIR}/org.elve.Shell.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(FILES scripts/elve-shell.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/wayland-sessions)

# "cpack -G DEB" in the build directory makes an installable package.
set(CPACK_PACKAGE_NAME elve-shell)
set(CPACK_PACKAGE_CONTACT "ElveShell")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Elve desktop shell (Qt port)")
set(CPACK_DEBIAN_FILE_NAME DEB-DEFAULT)
set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)
set(CPACK_DEBIAN_PACKAGE_DEPENDS "layer-shell-qt, qt6-wayland, qt6-svg-plugins, wl-clipboard")
set(CPACK_DEBIAN_PACKAGE_RECOMMENDS "pulseaudio-utils, network-manager, unzip, fonts-noto-color-emoji")
set(CPACK_PACKAGING_INSTALL_PREFIX /usr)
include(CPack)
