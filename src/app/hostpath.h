// DCam - phone paths
#ifndef HOSTPATH_H
#define HOSTPATH_H
#include <QString>
static inline QString HP(const char *p) { return QString::fromLatin1(p); }
#endif
