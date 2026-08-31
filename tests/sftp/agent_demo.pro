# The ssh-agent proof (phase 08). Outside tests/*.pro like its sibling: it
# needs Docker and a live ssh-agent, and ./bin/test must need neither.
QT += core network dbus
QT -= gui
CONFIG += c++17 console
CONFIG -= app_bundle
TARGET = agent_demo
TEMPLATE = app

INCLUDEPATH += $$PWD/../../src

HEADERS += \
    $$PWD/../../src/protocols.h \
    $$PWD/../../src/keychain.h \
    $$PWD/../../src/bookmarks.h \
    $$PWD/../../src/listing.h \
    $$PWD/../../src/navigator.h \
    $$PWD/../../src/rcclient.h \
    $$PWD/../../src/rcdaemon.h \
    $$PWD/../../src/sshagent.h

SOURCES += \
    $$PWD/agent_demo.cpp \
    $$PWD/../../src/protocols.cpp \
    $$PWD/../../src/keychain.cpp \
    $$PWD/../../src/bookmarks.cpp \
    $$PWD/../../src/listing.cpp \
    $$PWD/../../src/navigator.cpp \
    $$PWD/../../src/rcclient.cpp \
    $$PWD/../../src/rcdaemon.cpp \
    $$PWD/../../src/sshagent.cpp

CONFIG += link_pkgconfig
PKGCONFIG += libsecret-1
