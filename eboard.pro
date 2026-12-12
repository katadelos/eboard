TEMPLATE = lib
TARGET = eboard
QT += quick
CONFIG += c++17 unversioned_libname unversioned_soname
macx {
    QMAKE_SONAME_PREFIX = @rpath
    CONFIG += nostrip
}
contains(CONFIG, kindle): DEFINES += EBOARD_X11

HEADERS = src/eboard.h src/keyboard.h
SOURCES = src/display.cpp src/keyboard.cpp
RESOURCES = eboard.qrc

isEmpty(PREFIX): PREFIX = /usr/local
target.path = $$PREFIX/lib
headers.files = src/eboard.h
headers.path = $$PREFIX/include
INSTALLS += target headers
