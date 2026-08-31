# The end-to-end SFTP demo (proof 7). Deliberately outside tests/*.pro so
# ./bin/test never picks it up: the suite must run with no Docker.
QT += core network dbus
QT -= gui
CONFIG += c++17 console
CONFIG -= app_bundle
TARGET = sftp_demo
TEMPLATE = app

INCLUDEPATH += $$PWD/../../src

HEADERS += \
    $$PWD/../../src/protocols.h \
    $$PWD/../../src/keychain.h \
    $$PWD/../../src/bookmarks.h \
    $$PWD/../../src/listing.h \
    $$PWD/../../src/navigator.h \
    $$PWD/../../src/transfers.h \
    $$PWD/../../src/fileeditor.h \
    $$PWD/../../src/rcclient.h \
    $$PWD/../../src/rcdaemon.h

SOURCES += \
    $$PWD/sftp_demo.cpp \
    $$PWD/../../src/protocols.cpp \
    $$PWD/../../src/keychain.cpp \
    $$PWD/../../src/bookmarks.cpp \
    $$PWD/../../src/listing.cpp \
    $$PWD/../../src/navigator.cpp \
    $$PWD/../../src/transfers.cpp \
    $$PWD/../../src/fileeditor.cpp \
    $$PWD/../../src/rcclient.cpp \
    $$PWD/../../src/rcdaemon.cpp

CONFIG += link_pkgconfig
PKGCONFIG += libsecret-1
