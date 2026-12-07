// Monotonic stopwatch for the 808. QElapsedTimer on this phone (Qt 4.8.1 / Symbian) keeps its 64-bit time in two
// unprotected static words (qelapsedtimer_symbian.cpp, getMicrosecondFromTick): when two threads read the clock at
// the same moment the high word is bumped by mistake and elapsed() of every running timer jumps by 2^32 ms (seen in the
// log as a timestamp of 4295009 s). This class reads the nanokernel tick itself with modular arithmetic: no shared
// state, right across a wrap of the tick count (49 days).
#ifndef GOSCLOCK_H
#define GOSCLOCK_H
#include <QtGlobal>
#ifdef Q_OS_SYMBIAN
#include <e32std.h>
#include <hal.h>

class GosClock
{
public:
    GosClock() : m_t0(0), m_valid(false) {}
    void start() { m_t0 = User::NTickCount(); m_valid = true; }
    qint64 restart() { qint64 e = elapsed(); start(); return e; }
    bool isValid() const { return m_valid; }
    qint64 elapsed() const
    {
        if (!m_valid) return 0;
        TUint32 d = User::NTickCount() - m_t0;          // unsigned: right across a wrap of the tick count
        return (qint64)d * tickUs() / 1000;
    }
private:
    static int tickUs()
    {
        static int us = 0;
        if (!us) { TInt p = 0; us = (HAL::Get(HAL::ENanoTickPeriod, p) == KErrNone && p > 0) ? p : 1000; }
        return us;
    }
    TUint32 m_t0;
    bool m_valid;
};
#else
#include <QElapsedTimer>
// build host
class GosClock
{
public:
    GosClock() : m_valid(false) {}
    void start() { m_t.start(); m_valid = true; }
    qint64 restart() { qint64 e = elapsed(); start(); return e; }
    bool isValid() const { return m_valid; }
    qint64 elapsed() const { return m_valid ? m_t.elapsed() : 0; }
private:
    QElapsedTimer m_t;
    bool m_valid;
};
#endif
#endif
