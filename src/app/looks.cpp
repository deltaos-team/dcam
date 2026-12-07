#include "looks.h"
#include "glog.h"
#include <QDir>
#include <QFile>
#include <QTimer>
#include <QPainter>
#include <QStringList>
#include <QTextStream>
#include "hostpath.h"
#ifdef Q_OS_SYMBIAN
#include <e32std.h>
#endif

#define U(s) QString::fromUtf8(s)

#define KProfDir HP("E:/DCam/looks")
#define KState HP("E:/DCam/look.txt")

// names and lines for the looks we made ourselves (used when a folder has no info.txt)
struct Known { const char *id, *name, *desc; };
static const Known kKnown[] = {
    { "native",      "Nokia",          "the phone's own colour" },
    { "native_plus", "Natural",        "neutral colour, softer processing" },
    { "kino_a",      "Cine A",         "soft film look" },
    { "shadows",     "Shadows+",       "native colour, lifted shadows" },
    { "warm",        "Warm",           "warm evening light" },
    { "flat",        "Flat",           "low contrast for grading" },
    { "night",       "Night",          "longer exposure, lifted shadows" },
    { "bw_none",     "B&W",            "plain monochrome" },
    { "bw_red",      "B&W Red",        "red filter: dark skies" },
    { "bw_yellow",   "B&W Yellow",     "yellow filter: the classic" },
    { "bw_green",    "B&W Green",      "green filter: skin and foliage" },
    { "cine25",      "Cine A 25",      "video 25 fps, shutter 1/50" },
    { "cine24",      "Cine A 24",      "video 24 fps, shutter 1/48" },
    { "kino_500",    "Shutter 1/500",  "video: fixed 1/500 s, crisp motion" },
    { 0, 0, 0 }
};

#ifdef Q_OS_SYMBIAN
class LookRunPriv
{
public:
    RProcess proc;          // 0.1.2: no Logon() - its TRequestStatus was never waited on, so the completion at
    bool running;           // helper exit was a stray signal for the active scheduler (E32USER-CBase 46): DCam died
    LookRunPriv() : running(false) {}
};
#else
class LookRunPriv { public: bool running; LookRunPriv() : running(false) {} };
#endif

Looks::Looks(QObject *parent) : QObject(parent), m_busy(false), d(new LookRunPriv), m_pollMs(0)
{
    m_poll = new QTimer(this);
    m_poll->setInterval(40);
    connect(m_poll, SIGNAL(timeout()), this, SLOT(poll()));
}

Looks::~Looks()
{
#ifdef Q_OS_SYMBIAN
    if (d->running) d->proc.Close();
#endif
    delete d;
}

static QString readSmall(const QString &path, int max)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return QString();
    QByteArray b = f.read(max);
    if (b.startsWith("\xEF\xBB\xBF")) b = b.mid(3);
    return QString::fromUtf8(b.constData(), b.size());
}

void Looks::scan()
{
    m_list.clear();
    QStringList dirs = QDir(KProfDir).entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    QStringList order;
    order << "native";
    // the pack's own order (order.txt, one folder per line) first, then the built-in list, then anything else by name
    const QStringList packOrder = readSmall(KProfDir + "/order.txt", 2048).split('\n');
    for (int k = 0; k < packOrder.size(); k++) {
        const QString w = packOrder[k].trimmed();
        if (!w.isEmpty() && !w.startsWith('#') && dirs.contains(w, Qt::CaseInsensitive) && !order.contains(w, Qt::CaseInsensitive)) order << w;
    }
    for (int k = 1; kKnown[k].id; k++) if (dirs.contains(kKnown[k].id, Qt::CaseInsensitive) && !order.contains(kKnown[k].id, Qt::CaseInsensitive)) order << kKnown[k].id;
    for (int i = 0; i < dirs.size(); i++) {
        bool have = false;
        for (int j = 0; j < order.size(); j++) if (order[j].compare(dirs[i], Qt::CaseInsensitive) == 0) have = true;
        if (!have) order << dirs[i];
    }
    for (int i = 0; i < order.size(); i++) {
        Look l; l.id = order[i];
        for (int k = 0; kKnown[k].id; k++) if (l.id.compare(kKnown[k].id, Qt::CaseInsensitive) == 0) { l.name = U(kKnown[k].name); l.desc = U(kKnown[k].desc); }
        const QString dir = QString("%1/%2").arg(KProfDir).arg(l.id);
        QString info = readSmall(dir + "/info.txt", 600);
        if (!info.isEmpty()) {
            QStringList ln = info.split('\n');
            QString a = ln.value(0).trimmed(), b = ln.value(1).trimmed();
            if (!a.isEmpty()) l.name = a;
            if (!b.isEmpty()) l.desc = b;
        }
        if (l.name.isEmpty()) l.name = l.id;
        l.hasPreview = QFile::exists(dir + "/preview.jpg");
        m_list << l;
    }
    m_current = readSmall(KState, 64).trimmed();
    if (m_current.isEmpty() || indexOf(m_current) < 0) m_current = "native";
    GLOG(QString("LOOKS %1 found, current %2").arg(m_list.size()).arg(m_current));
}

QImage Looks::stub(const QString &id, int w, int h)
{
    // stub: violet field, pixel Δ (blocks of 3 px, no smoothing), the folder name in cream
    QImage im(w, h, QImage::Format_RGB32);
    im.fill(QColor(0x2B, 0x1B, 0x4A).rgb());
    QPainter p(&im);
    const QColor cream(0xF3, 0xE9, 0xD2), dot(0x3E, 0x2B, 0x66);
    for (int y = 4; y < h; y += 8) for (int x = 4; x < w; x += 8) p.fillRect(x, y, 1, 1, dot);
    const int px = 3, rows = 9, cx = w / 2, top = 12;
    for (int r = 0; r < rows; r++) {
        int half = (int)(r * 0.58 + 0.5);
        for (int c = -half; c <= half; c++) {
            bool edge = (c == -half || c == half || r == rows - 1);
            if (edge) p.fillRect(cx + c * px - px / 2, top + r * px, px, px, cream);
        }
    }
    QFont f = p.font(); f.setPixelSize(12); f.setBold(true); p.setFont(f);
    p.setPen(cream);
    p.drawText(QRect(0, h - 26, w, 20), Qt::AlignCenter, id.toUpper());
    return im;
}

void Looks::loadThumbs()
{
    for (int i = 0; i < m_list.size(); i++) {
        Look &l = m_list[i];
        if (l.thumbLoaded) continue;
        l.thumbLoaded = true;
        if (l.hasPreview) {
            QImage im(QString("%1/%2/preview.jpg").arg(KProfDir).arg(l.id));
            if (!im.isNull()) {
                if (im.width() != 160 || im.height() != 90) im = im.scaled(160, 90, Qt::IgnoreAspectRatio, Qt::FastTransformation);
                l.thumb = im.convertToFormat(QImage::Format_RGB32);
                continue;
            }
        }
        l.thumb = stub(l.name, 160, 90);
    }
}

int Looks::indexOf(const QString &id) const
{
    for (int i = 0; i < m_list.size(); i++) if (m_list[i].id.compare(id, Qt::CaseInsensitive) == 0) return i;
    return -1;
}

QString Looks::nameOf(const QString &id) const
{
    int i = indexOf(id);
    return i >= 0 ? m_list[i].name : id;
}

bool Looks::apply(const QString &id)
{
    if (m_busy) return false;
    for (int i = 0; i < id.size(); i++) if (id[i].unicode() > 0x7e || id[i].unicode() < 0x21) {
        GLOG("LOOK " + id + ": folder name is not ASCII - look paths must be ASCII, not switched");
        emit applied(id, -6);
        return false;
    }
    if (id != "native" && !QFile::exists(QString("%1/%2").arg(KProfDir).arg(id))) { emit applied(id, -1); return false; }
    QDir().mkpath(HP("E:/DCam"));
    QFile stf(KState);
    if (stf.open(QIODevice::WriteOnly | QIODevice::Truncate)) { stf.write(id.toLatin1() + "\r\n"); stf.close(); }
#ifdef Q_OS_SYMBIAN
    TInt r = d->proc.Create(_L("dcamfsctl.exe"), _L("load"));
    if (r != KErrNone) { emit applied(id, r); return false; }
    d->proc.Resume();                     // exit is polled with ExitType() in poll()
    d->running = true;
#endif
    m_busy = true; m_pending = id; m_pollMs = 0;
    m_poll->start();
    GLOG("LOOK switching to " + id);
    return true;
}

void Looks::poll()
{
    m_pollMs += 40;
    int err = 0;
#ifdef Q_OS_SYMBIAN
    if (d->running && d->proc.ExitType() == EExitPending && m_pollMs < 8000) return;
    m_poll->stop();
    if (d->running) {
        TExitType et = d->proc.ExitType();
        if (et == EExitPending) err = KErrTimedOut;           // left running, only our handle is closed
        else if (et == EExitPanic) err = -1000;
        else err = d->proc.ExitReason();
        d->proc.Close();
        d->running = false;
    }
#else
    m_poll->stop();
#endif
    m_busy = false;
    if (err == 0) m_current = m_pending;
    GLOG(QString("LOOK %1 published in %2 ms -> %3").arg(m_pending).arg(m_pollMs).arg(err));
    emit applied(m_pending, err);
}
