// GOS Camera - hard watchdog for the UI thread (v0.7).
// The UI thread leaves "breadcrumbs" (static strings, two cheap ring buffers: ordinary steps and the hot per-frame ones)
// at the entry of every callback / slot and around every synchronous camera call. Qt's event loop proves it is turning
// with wdQtTick() (a 250 ms QTimer); a native active object proves the active scheduler is turning with wdNativeTick().
// A separate thread writes E:\AN1\logs\goscam_watchdog.log when Qt has not ticked for 5 s: the last 5 breadcrumbs of
// each ring with their age, how many viewfinder frames and native ticks arrived during the stall, the worker state,
// and which of the two cases it is: "blocked inside <crumb>" or "event loop starved by native callbacks".
#ifndef WD_H
#define WD_H
#include <QString>

void wdStart(const QString &logPath);   // once, from the UI thread
void wdCrumb(const char *tag);          // UI thread only; tag must be a string literal
void wdCrumbHot(const char *tag);       // same, for per-frame steps (own ring, so they do not push the others out)
void wdQtTick();                        // from a QTimer slot
void wdNativeTick();                    // from a native active object
void wdVfFrame();                       // one viewfinder frame delivered
void wdGateTrip();
void wdWork(int kind, int percent, int pending);   // kind 0 = HDR merge, 1 = LUT grade (any thread)
unsigned wdNowMs();                     // monotonic milliseconds (nanokernel tick on the phone)
unsigned wdMsSinceQtTick();             // 0 until the first tick
unsigned wdVfFramesSinceQtTick();
int wdStalls();                         // stalls reported so far in this run
QString wdCrumbText(int n);             // newest n ordinary crumbs, for the main log

#define WD(s) ((void)0)
#define WDHOT(s) ((void)0)
#endif
