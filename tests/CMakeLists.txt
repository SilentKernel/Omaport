# Every suite links omaport-core and runs offscreen, so `make smoke` needs no
# compositor. Add a new suite by naming it here; the file is tests/<name>.cpp.
#
# Suites were auto-discovered from tests/*.pro before, which cost a full rebuild
# of all of src/ per suite. One list and one shared library is the trade: a new
# suite is one line here instead of a fifty-line .pro nobody reads.
set(OMAPORT_TEST_SUITES
  icon_tests
  keychain_tests
  localpane_tests
  navigator_tests
  settings_tests
  sshagent_tests
  theme_tests
  ui_tests
  vault_tests
)

# The six that drive a real rclone rcd through the shared harness in
# tests/rctestserver.cpp. Real listings and real byte-for-byte copies against
# rclone's own :local: and :memory: backends -- no mocks, no network, no Docker.
set(OMAPORT_SERVER_SUITES
  bookmark_tests
  fileeditor_tests
  fileinfo_tests
  listing_tests
  rcclient_tests
  transfer_tests
)

foreach(SUITE IN LISTS OMAPORT_TEST_SUITES OMAPORT_SERVER_SUITES)
  if(SUITE IN_LIST OMAPORT_SERVER_SUITES)
    add_executable(${SUITE} ${SUITE}.cpp rctestserver.cpp rctestserver.h)
  else()
    add_executable(${SUITE} ${SUITE}.cpp)
  endif()
  target_compile_options(${SUITE} PRIVATE -Wall -Wextra)
  target_include_directories(${SUITE} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
  target_link_libraries(${SUITE} PRIVATE omaport-core Qt6::Test)
  add_test(NAME ${SUITE} COMMAND ${SUITE})
  # Offscreen because the suites build real QQuickWindows and must not need a
  # compositor. The timeout is far above the slowest suite; it exists so a hung
  # rclone child cannot hang the whole run.
  set_tests_properties(${SUITE} PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
    TIMEOUT 300)
endforeach()

# The only suite that rasterises the shipped icon, and the only one that needs
# the SVG module for it. The icon is not in resources.qrc -- it installs as a
# file -- so the suite is told where it is rather than looking it up in a qrc.
target_link_libraries(icon_tests PRIVATE Qt6::Svg)
target_compile_definitions(icon_tests PRIVATE
  OMAPORT_ICON="${CMAKE_CURRENT_SOURCE_DIR}/../pkgbuild/omaport.svg")

# No RESOURCE_LOCK anywhere, deliberately: nothing here is shared between
# suites. RcDaemon::spawn() binds port 0 and lets the kernel pick, every suite
# redirects HOME/XDG_CONFIG_HOME into its own QTemporaryDir, and keychain_tests
# files its entries under the omaport-test application attribute with a fresh
# QUuid per test. The suites were always independent; only the runner was
# serial.
