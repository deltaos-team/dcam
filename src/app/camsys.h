// GOS Camera - the two system values of the status line. camsys_symbian.cpp = the phone, host/camhost.cpp = fake values.
#ifndef CAMSYS_H
#define CAMSYS_H
#include <QtGlobal>
#include <QChar>
int camBatteryPct(int *charging);       // 0..100 in 7 steps, -1 unknown
qint64 camFreeBytes(QChar drive);       // free space on the drive, -1 unknown
#endif
