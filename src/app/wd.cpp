// DCam release build: the watchdog is not started; these keep the engine's calls valid and return "no stall".
#include "wd.h"
void wdStart(const QString &) {}
void wdCrumb(const char *) {}
void wdCrumbHot(const char *) {}
void wdQtTick() {}
void wdNativeTick() {}
void wdVfFrame() {}
void wdGateTrip() {}
void wdWork(int, int, int) {}
unsigned wdNowMs() { return 0; }
unsigned wdMsSinceQtTick() { return 0; }
unsigned wdVfFramesSinceQtTick() { return 0; }
int wdStalls() { return 0; }
QString wdCrumbText(int) { return QString(); }
