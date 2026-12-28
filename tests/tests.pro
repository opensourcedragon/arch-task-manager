include(../task-manager.pro)
TARGET = tests
QT += testlib
INCLUDEPATH += ../src
SOURCES -= src/main.cpp
SOURCES = $$replace(SOURCES, ^src/, ../src/)
HEADERS = $$replace(HEADERS, ^src/, ../src/)
SOURCES += test.cpp
OBJECTS_DIR = obj
MOC_DIR = obj
