# ΔCam - camera for Nokia 808 PureView (Symbian Belle, Qt 4.7.4 SDK / 4.8 on device).
TEMPLATE = app
TARGET = DCam
QT += core gui network
CONFIG += release
CONFIG -= debug
HEADERS += dcamwindow.h looks.h camengine.h videngine.h glog.h camsys.h gosclock.h wd.h tone.h rangefix.h remote.h
SOURCES += main.cpp dcamwindow.cpp looks.cpp camengine.cpp videngine.cpp glog.cpp camsys_symbian.cpp wd.cpp tone.cpp rangefix.c remote.cpp
RESOURCES += dcam_icons.qrc
isEmpty(GOS_CAPS): GOS_CAPS = NetworkServices LocalServices ReadUserData WriteUserData UserEnvironment
symbian {
    QMAKE_LINK = /toolchain/bin/symbian-gcce-link
    TARGET.UID3 = 0xE0DC0A01
    TARGET.CAPABILITY = $$GOS_CAPS
    TARGET.EPOCSTACKSIZE = 0x14000
    TARGET.EPOCHEAPSIZE = 0x100000 0x8000000
    DEPLOYMENT.display_name = DCam
    QMAKE_CFLAGS += -march=armv6 -O2
    QMAKE_CXXFLAGS += -fpermissive
    QMAKE_ELF2E32_FLAGS -= --compressionmethod bytepair
    QMAKE_ELF2E32_FLAGS += --compressionmethod inflate
    LIBS += -lecam -lecamadvsettings -lecamusageorientation -lmediaclientaudio -lmediaclientvideo -limagingconfigmanager -lmmfcontrollerframework -lfbscli -lefsrv -lcone -lws32 -lbafl -lhal
    INCLUDEPATH += /toolchain/sdk/epoc32/include/platform /toolchain/sdk/epoc32/include/platform/mw /toolchain/sdk/epoc32/include/mmf/common
}
