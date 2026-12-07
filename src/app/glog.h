// DCam release build: no log file. GLOG(...) compiles to nothing, so no diagnostic text ends up in the binary.
#ifndef GLOG_H
#define GLOG_H
#include <QString>
#define GLOG(...) ((void)0)
static inline void glogInit(const QString &) {}
static inline void glogFlush() {}
static inline void glogAsync() {}
QString errName(int e);                   // "error -18"
#define U(s) QString::fromUtf8(s)
#endif
