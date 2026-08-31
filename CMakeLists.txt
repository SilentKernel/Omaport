cmake_minimum_required(VERSION 3.24)
project(omaport VERSION 0.2.0 LANGUAGES CXX)
include(GNUInstallDirs)
include(CTest)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

find_package(Qt6 6.5 REQUIRED COMPONENTS
  Core Gui Qml Quick QuickControls2 DBus Network Svg Test)

# The Secret Service client, and OpenSSL for the encrypted bookmark export.
# Both are already runtime dependencies of the package; found through
# pkg-config because both ship a .pc file on Arch and a hand-written finder is
# a thing that goes stale.
find_package(PkgConfig REQUIRED)
pkg_check_modules(SECRET REQUIRED IMPORTED_TARGET libsecret-1)
pkg_check_modules(CRYPTO REQUIRED IMPORTED_TARGET libcrypto)

# Everything testable lives in the core library, compiled once. The executable
# is a thin shell over it, and so is every suite in tests/ -- which is the whole
# point: fifteen .pro files each rebuilding all of src/ was the slowest thing
# about this repository.
add_library(omaport-core STATIC
  src/backend.cpp        src/backend.h
  src/bookmarkexport.cpp src/bookmarkexport.h
  src/bookmarks.cpp      src/bookmarks.h
  src/fileeditor.cpp     src/fileeditor.h
  src/fileinfo.cpp       src/fileinfo.h
  src/folderpicker.cpp   src/folderpicker.h
  src/keychain.cpp       src/keychain.h
  src/listing.cpp        src/listing.h
  src/localpane.cpp      src/localpane.h
  src/navigator.cpp      src/navigator.h
  src/protocols.cpp      src/protocols.h
  src/rcclient.cpp       src/rcclient.h
  src/rcdaemon.cpp       src/rcdaemon.h
  src/settings.cpp       src/settings.h
  src/sshagent.cpp       src/sshagent.h
  src/theme.cpp          src/theme.h
  src/transfers.cpp      src/transfers.h
  src/vault.cpp          src/vault.h
)

# The QML, compiled by rcc into an OBJECT library that omaport-core hands to
# whatever links it, rather than into the static library itself.
#
# Nothing in the program references a resource initialiser by name, so inside a
# .a it is an object no symbol pulls in and the linker drops it. That does not
# fail the build -- it just makes qrc:/Main.qml stop existing at runtime, which
# is how the theme and ui suites first failed here. Handed over as an object
# file through INTERFACE sources below, it is linked whole and cannot go
# missing.
#
# src/resources.qrc is used as it stands and stays the one place a new QML file
# is registered -- its alias= entries are what let a file in src/ be addressed
# as qrc:/Main.qml.
qt_add_resources(OMAPORT_QML_SOURCES src/resources.qrc)
add_library(omaport-qml OBJECT ${OMAPORT_QML_SOURCES})
target_link_libraries(omaport-qml PRIVATE Qt6::Core)

target_compile_options(omaport-core PRIVATE -Wall -Wextra)
target_include_directories(omaport-core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(omaport-core PUBLIC
  Qt6::Core
  Qt6::Gui
  Qt6::Qml
  Qt6::Quick
  Qt6::QuickControls2
  Qt6::DBus
  Qt6::Network
)
# PRIVATE: libsecret is included by src/keychain.cpp alone and libcrypto by
# src/vault.cpp alone. A PUBLIC link would put a GLib header on every
# consumer's include path for no reason.
target_link_libraries(omaport-core PRIVATE PkgConfig::SECRET PkgConfig::CRYPTO)

# INTERFACE, so the rcc object is linked into each executable rather than into
# the archive it would be dropped from. Every consumer of omaport-core -- the
# app and all fifteen suites -- gets the QML by linking the one library.
target_sources(omaport-core INTERFACE $<TARGET_OBJECTS:omaport-qml>)

add_executable(omaport src/main.cpp)
target_compile_options(omaport PRIVATE -Wall -Wextra)
target_link_libraries(omaport PRIVATE omaport-core)

install(TARGETS omaport RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES pkgbuild/omaport.desktop
        DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(FILES pkgbuild/omaport.svg
        DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps)
install(FILES LICENSE
        DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/omaport)

if(BUILD_TESTING)
  add_subdirectory(tests)
endif()
