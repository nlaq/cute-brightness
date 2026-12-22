cmake_minimum_required(VERSION 3.22)

project(cute-brightness
    VERSION 1.0
    DESCRIPTION "Ambient-light auto brightness for Cutefish (top-bar item)"
    LANGUAGES CXX
)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

include(GNUInstallDirs)

find_package(CutefishToolkit REQUIRED)

# CutefishClients (the installed framework clients) is linked when
# present, as the suite's apps do; the manager's own display list is
# what this app actually reads, so it also builds without it.
find_package(CutefishClients QUIET COMPONENTS display)

add_executable(cute-brightness
    src/main.cpp
    src/autobrightness.cpp
    src/status_icon.cpp
)
target_include_directories(cute-brightness PRIVATE src)
target_link_libraries(cute-brightness PRIVATE Cutefish::Toolkit)
if(CutefishClients_FOUND AND TARGET Cutefish::DisplayClient)
    target_link_libraries(cute-brightness PRIVATE Cutefish::DisplayClient)
    target_compile_definitions(cute-brightness PRIVATE CUTE_BRIGHTNESS_HAVE_DISPLAY_CLIENT=1)
endif()

# The toolkit's installed translation helper. No DESKTOP_FILES: this app
# has no launcher entry and installs no icons -- it is a top-bar item,
# started as a service. (When msgfmt/configure would write a
# .desktop into the build dir it is simply never installed.)
find_package(CutefishToolkit REQUIRED)
cutefish_add_translations(cute-brightness SOURCES src)

install(TARGETS cute-brightness RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES share/org.cutefish.AutoBrightness.xml
    DESTINATION ${CMAKE_INSTALL_DATADIR}/dbus-1/interfaces)
# NOT installed system-wide: install.sh substitutes the binary path and
# copies this into the user's ~/.config/systemd/user/ (per-user service,
# no root, no system unit). Shipped under share/ for that copy only.
configure_file(share/cute-brightness.service.in
    ${CMAKE_CURRENT_BINARY_DIR}/cute-brightness.service @ONLY)
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/cute-brightness.service
    DESTINATION ${CMAKE_INSTALL_DATADIR}/cute-brightness)
