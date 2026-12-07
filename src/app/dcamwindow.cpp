// ΔCam - window: surfaces, drawing, touch, keys, look switching, photo modes, video, autotest.
#include "dcamwindow.h"
#include "camengine.h"
#include "videngine.h"
#include "looks.h"
#include "camsys.h"
#include "rangefix.h"
#include "tone.h"
#include "glog.h"
#include "remote.h"
#include <QPainter>
#include <QPaintEvent>
#include <QMouseEvent>
#include <QTimer>
#include <QSettings>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QPixmap>
#include <QApplication>
#include <QDesktopWidget>
#ifdef Q_OS_SYMBIAN
#include <ecam.h>
#endif
#include "hostpath.h"
#ifdef Q_OS_SYMBIAN
#include <e32std.h>
#include <e32keys.h>
#include <coemain.h>
#include <coecntrl.h>
#include <w32std.h>
#else
// build host: the few Symbian constants the window uses
struct CCamera { enum { EExposureNight = 0x1, EExposureSport = 0x8, EExposureVeryLong = 0x10, EWBDaylight = 0x1, EWBCloudy = 0x2, EWBTungsten = 0x4, EWBFluorescent = 0x8 }; };
enum { EStdKeyApplication1E = 0x1001, EStdKeyDevice7 = 0x1002, EStdKeyIncVolume = 0x1003, EStdKeyDecVolume = 0x1004, EStdKeyApplicationC = 0x1005, EStdKeyApplicationD = 0x1006 };
#endif

#define U(s) QString::fromUtf8(s)

GosClock *DCamWindow::startClock = 0;
QString g_famReg, g_famBold;            // DeltaGrid families (main.cpp)
static Tone *g_tone = 0;

// ---------------------------------------------------------------- ΔOS palette (canon 26.11: violet + cream, hard shadows, square corners)
static const QColor kInk(0x0C, 0x07, 0x20);
static const QColor kViolet(0x2B, 0x1B, 0x4A);
static const QColor kViolet2(0x3E, 0x2B, 0x66);
static const QColor kCream(0xF3, 0xE9, 0xD2);
static const QColor kYellow(0xFF, 0xC2, 0x4D);
static const QColor kRed(0xFF, 0x3B, 0x30);
static const QColor kLime(0xB6, 0xFF, 0x3B);
static const QColor kDim(0x9A, 0x8F, 0xB0);

static QFont fnt(int px, bool bold = false)
{
    QFont f(bold ? (g_famBold.isEmpty() ? g_famReg : g_famBold) : g_famReg);
    f.setPixelSize(px);
    f.setBold(bold && g_famBold.isEmpty());
    return f;
}

static void txt(QPainter &p, const QRect &r, int flags, const QString &s, int px, bool bold, const QColor &c)
{
    p.setFont(fnt(px, bold)); p.setPen(c);
    p.drawText(r, flags, s);
}

// rectangle with a hard shadow (no blur), 2 px border
static void box(QPainter &p, const QRect &r, const QColor &fill, const QColor &border, bool pressed = false, int sh = 4)
{
    QRect rr = pressed ? r.translated(sh - 1, sh) : r;
    if (!pressed) p.fillRect(r.translated(sh - 1, sh), kInk);
    p.fillRect(rr, fill);
    p.fillRect(QRect(rr.left(), rr.top(), rr.width(), 2), border);
    p.fillRect(QRect(rr.left(), rr.bottom() - 1, rr.width(), 2), border);
    p.fillRect(QRect(rr.left(), rr.top(), 2, rr.height()), border);
    p.fillRect(QRect(rr.right() - 1, rr.top(), 2, rr.height()), border);
}

// ---------------------------------------------------------------- pixel icons 12x12 (drawn with blocks, never smoothed)
enum { ILook = 0, IFlash, ITimer, IAspect, IManual, IPhoto, IVideo, INight, IBurst, ILapse, IZoom, ILight, IGear, IBack, IMic, ICount };
static const char *const kIcons[ICount][12] = {
    { "....####....", "..##....##..", ".#..##....#.", ".#.####...#.", "#..####....#", "#...##..##.#", "#......####.", "#..##..####.", ".#.##...##..", ".#.......#..", "..##...##...", "....###....." },   // look: palette
    { ".......##...", "......##....", ".....##.....", "....##......", "...######...", "......##....", ".....##.....", "....##......", "...##.......", "..##........", ".##.........", "............" },   // flash
    { "....####....", "..##....##..", ".#...##...#.", ".#...##...#.", "#....##....#", "#....####..#", "#..........#", "#..........#", ".#........#.", ".#........#.", "..##....##..", "....####...." },   // timer
    { "############", "#..........#", "#.########.#", "#.#......#.#", "#.#......#.#", "#.#......#.#", "#.#......#.#", "#.#......#.#", "#.########.#", "#..........#", "############", "............" },   // aspect
    { "..#.....#...", "..#.....#...", "..#....###..", ".###...###..", ".###....#...", "..#.....#...", "..#.....#...", "..#....#....", "..#.....#...", "..#.....#...", "..#.....#...", "............" },   // manual: two sliders
    { "............", "...####.....", "############", "#....##....#", "#...####...#", "#..##..##..#", "#..##..##..#", "#...####...#", "#....##....#", "############", "............", "............" },   // photo
    { "............", "............", "########....", "#......#..##", "#......#.###", "#......####.", "#......####.", "#......#.###", "#......#..##", "########....", "............", "............" },   // video
    { "......####..", "....##......", "...#........", "..#.........", "..#.........", ".#..........", ".#..........", "..#.........", "..#......#..", "...#....#...", "....####....", "............" },   // night: moon
    { "............", "#.#.#.......", "############", "#..#..#..#.#", "#..#..#..#.#", "#..#..#..#.#", "#..#..#..#.#", "############", "#.#.#.......", "............", "............", "............" },   // burst: film
    { "############", ".#........#.", "..#......#..", "...#....#...", "....#..#....", ".....##.....", ".....##.....", "....#..#....", "...#.##.#...", "..#.####.#..", ".#.######.#.", "############" },   // lapse: hourglass
    { "...####.....", "..#....#....", ".#......#...", ".#..##..#...", ".#.####.#...", ".#..##..#...", "..#....#....", "...####.#...", "........#...", ".........#..", "..........#.", "...........#" },   // zoom
    { "....####....", "...#....#...", "..#......#..", "..#......#..", "..#......#..", "...#....#...", "....#..#....", "....####....", "....####....", ".....##.....", "#..........#", ".#........#." },   // light: bulb
    { ".....##.....", "..#.####.#..", ".##########.", "..###..###..", ".###....###.", "###......###", "###......###", ".###....###.", "..###..###..", ".##########.", "..#.####.#..", ".....##....." },   // gear
    { "............", "....#.......", "...##.......", "..###.......", ".##########.", "###########.", ".##########.", "..###.......", "...##.......", "....#.......", "............", "............" },   // back arrow
    { "....####....", "...#....#...", "...#....#...", "...#....#...", "...#....#...", "...#....#...", ".#.#....#.#.", ".#..####..#.", "..#......#..", "...######...", ".....##.....", "...######..." },   // mic
};
static void icon(QPainter &p, int x, int y, int id, int px, const QColor &c)
{
    for (int r = 0; r < 12; r++) {
        const char *row = kIcons[id][r];
        for (int k = 0; k < 12; k++) if (row[k] == '#') p.fillRect(x + k * px, y + r * px, px, px, c);
    }
}

// pixel Δ outline (equilateral rows: half width r*0.58), blocks of px
static void pixDelta(QPainter &p, int cx, int top, int rows, int px, const QColor &c, bool filled)
{
    for (int r = 0; r < rows; r++) {
        int half = (int)(r * 0.58 + 0.5);
        if (filled || r == rows - 1) { p.fillRect(cx - half * px - px / 2, top + r * px, (2 * half + 1) * px, px, c); continue; }
        p.fillRect(cx - half * px - px / 2, top + r * px, px, px, c);
        p.fillRect(cx + half * px - px / 2, top + r * px, px, px, c);
        if (r > 0) { int ph = (int)((r - 1) * 0.58 + 0.5); for (int k = ph + 1; k < half; k++) { p.fillRect(cx - k * px - px / 2, top + r * px, px, px, c); p.fillRect(cx + k * px - px / 2, top + r * px, px, px, c); } }
    }
}

static const char *kModeName[DCamWindow::MCount] = { "PHOTO", "VIDEO", "NIGHT", "BURST", "TIMELAPSE", "PUREVIEW" };
static const char *kModeSub[DCamWindow::MCount] = { "full resolution, look in-sensor", "1080p / 4:3 · 24/25/30", "Night look, long exposure", "several frames in a row, 5 MP", "a frame every N seconds", "5 MP + lossless crop zoom" };
static const int kModeIcon[DCamWindow::MCount] = { IPhoto, IVideo, INight, IBurst, ILapse, IZoom };

// ================================================================ construction / settings
DCamWindow::DCamWindow(bool direct, QWidget *parent) : QWidget(parent),
    m_remote(0), m_direct(direct), m_surf(SMain), m_mode(MPhoto), m_manual(false), m_manualAnim(0), m_fg(true), m_keys(false),
    m_flash(0), m_timer(0), m_aspect(0), m_iso(0), m_scene(0), m_ev(0), m_wb(0), m_focus(0), m_burstN(5), m_lapseSec(5), m_zoomStep(0), m_sound(0),
    m_vfps(30), m_vbr(20), m_vcine(0), m_vflat(0), m_vmic(-1), m_vres(1080), m_vlight(0),
    m_af(0), m_shootAfterAf(false), m_halfDown(false), m_fileNo(0), m_vidNo(0), m_shots(0), m_burstLeft(0),
    m_lapseOn(false), m_lapseCount(0), m_count(0), m_shutFrame(0), m_free(-1), m_bat(-1), m_batChg(0), m_lastBytes(0),
    m_switching(false), m_lookScroll(0), m_lookSel(-1), m_pressId(0), m_drag(false), m_scroll0(0),
    m_railDirty(true), m_barDirty(true), m_stripDirty(true), m_firstPaintLogged(false), m_readyLogged(false), m_autoPos(0), m_autoWait(0), m_triedBaseline(false)
{
    setAttribute(Qt::WA_TranslucentBackground, m_direct);
    setAttribute(Qt::WA_OpaquePaintEvent, !m_direct);
    setAttribute(Qt::WA_NoSystemBackground);
    setAutoFillBackground(false);
    for (int i = 0; i < 4; i++) m_keyH[i] = -1;
    m_cam = new CamEngine(this);
    m_cam->vfRequest = QSize(480, 360);
    connect(m_cam, SIGNAL(stateChanged(int)), this, SLOT(onCamState(int)));
    connect(m_cam, SIGNAL(frameReady()), this, SLOT(onFrame()));
    connect(m_cam, SIGNAL(afDone(bool)), this, SLOT(onAfDone(bool)));
    connect(m_cam, SIGNAL(captured(QString,int,int,int)), this, SLOT(onCaptured(QString,int,int,int)));
    m_vid = new VidEngine(this);
    m_vid->vfRequest = QSize(480, 270);
    connect(m_vid, SIGNAL(stateChanged(int)), this, SLOT(onVidState(int)));
    connect(m_vid, SIGNAL(frameReady()), this, SLOT(onFrame()));
    connect(m_vid, SIGNAL(afDone(bool)), this, SLOT(onAfDone(bool)));
    connect(m_vid, SIGNAL(recStarted(int)), this, SLOT(onRecStarted(int)));
    connect(m_vid, SIGNAL(recStopped(QString,qint64,int,int)), this, SLOT(onRecStopped(QString,qint64,int,int)));
    m_looks = new Looks(this);
    connect(m_looks, SIGNAL(applied(QString,int)), this, SLOT(onLookApplied(QString,int)));
    m_anim = new QTimer(this); m_anim->setInterval(70); connect(m_anim, SIGNAL(timeout()), this, SLOT(onAnim()));
    m_countT = new QTimer(this); m_countT->setInterval(1000); connect(m_countT, SIGNAL(timeout()), this, SLOT(onCountdown()));
    m_lapseT = new QTimer(this); connect(m_lapseT, SIGNAL(timeout()), this, SLOT(onLapse()));
    m_tick = new QTimer(this); m_tick->setInterval(10000); connect(m_tick, SIGNAL(timeout()), this, SLOT(onTick()));
    m_msgT = new QTimer(this); m_msgT->setSingleShot(true); m_msgT->setInterval(4000); connect(m_msgT, SIGNAL(timeout()), this, SLOT(msgClear()));
    m_autoT = new QTimer(this); m_autoT->setInterval(100); connect(m_autoT, SIGNAL(timeout()), this, SLOT(autoStep()));

    loadSettings();
    {   // remote camera server: opt-in only (dcam.ini server=1), lives as long as the window
        QSettings s(HP("E:/DCam/dcam.ini"), QSettings::IniFormat);
        if (s.value("server", 0).toInt() == 1) { m_remote = new RemoteServer(this); m_remote->start(); }
    }
    m_looks->scan();
    if (m_photoLook.isEmpty()) m_photoLook = m_looks->current();
    if (m_sound) { g_tone = new Tone; g_tone->prepare("Z:/system/sounds/digital/capture.wav"); }
    m_tick->start();
    refreshInfo();
    GLOG(QString("STARTUP window built at %1 ms (vf %2)").arg(startClock ? startClock->elapsed() : -1).arg(m_direct ? "direct" : "bitmap"));
    QTimer::singleShot(120, this, SLOT(openEngine()));
}

static int iniInt(QSettings &s, const char *k, int def) { bool ok; int v = s.value(k, def).toInt(&ok); return ok ? v : def; }

void DCamWindow::loadSettings()
{
    QSettings s(HP("E:/DCam/dcam.ini"), QSettings::IniFormat);
    m_mode = qBound(0, iniInt(s, "mode", 0), MCount - 1);
    m_flash = iniInt(s, "flash", 0); m_timer = iniInt(s, "timer", 0); m_aspect = iniInt(s, "aspect", 0);
    m_iso = iniInt(s, "iso", 0); m_scene = iniInt(s, "scene", 0); m_ev = iniInt(s, "ev", 0); m_wb = iniInt(s, "wb", 0);
    m_focus = iniInt(s, "focus", 0); m_burstN = iniInt(s, "burst", 5); m_lapseSec = iniInt(s, "lapse", 5); m_zoomStep = 0;
    m_sound = iniInt(s, "sound", 0);                        // shutter tone: off unless asked for
    m_vfps = iniInt(s, "vfps", 30); m_vbr = iniInt(s, "vbr", 20); m_vcine = iniInt(s, "vcine", 0); m_vflat = iniInt(s, "vflat", 0);
    m_vmic = iniInt(s, "vmic", -1); m_vres = iniInt(s, "vres", 1080); m_vlight = 0;
    if (m_vmic != 0) m_vmic = -1;
    if (m_vres != 1080 && m_vres != 1440 && m_vres != 720) m_vres = 1080;
    if (m_vcine != 0 && m_vcine != 24 && m_vcine != 25 && m_vcine != 500) m_vcine = 0;
    m_fileNo = iniInt(s, "fileno", 0); m_vidNo = iniInt(s, "vidno", 0);
    m_photoLook = s.value("look", "").toString();
    if (m_mode == MVideo) m_mode = MPhoto;                  // always start as a photo camera: fastest to a picture
}

void DCamWindow::saveSettings()
{
    QSettings s(HP("E:/DCam/dcam.ini"), QSettings::IniFormat);
    s.setValue("mode", m_mode); s.setValue("flash", m_flash); s.setValue("timer", m_timer); s.setValue("aspect", m_aspect);
    s.setValue("iso", m_iso); s.setValue("scene", m_scene); s.setValue("ev", m_ev); s.setValue("wb", m_wb); s.setValue("focus", m_focus);
    s.setValue("burst", m_burstN); s.setValue("lapse", m_lapseSec); s.setValue("sound", m_sound);
    s.setValue("vfps", m_vfps); s.setValue("vbr", m_vbr); s.setValue("vcine", m_vcine); s.setValue("vflat", m_vflat); s.setValue("vmic", m_vmic); s.setValue("vres", m_vres);
    s.setValue("fileno", m_fileNo); s.setValue("vidno", m_vidNo); s.setValue("look", m_photoLook);
}

// ================================================================ engines
bool DCamWindow::camLive() const
{
    if (isVideo()) return m_vid->state() == VidEngine::Ready || m_vid->state() == VidEngine::Recording || m_vid->state() == VidEngine::Preparing || m_vid->state() == VidEngine::Stopping;
    return m_cam->state() == CamEngine::Ready || m_cam->state() == CamEngine::Capturing;
}

QString DCamWindow::wantedLook() const
{
    if (m_mode == MVideo) {
        if (m_vcine == 25 && m_looks->indexOf("cine25") >= 0) return "cine25";
        if (m_vcine == 24 && m_looks->indexOf("cine24") >= 0) return "cine24";
        if (m_vcine == 500 && m_looks->indexOf("kino_500") >= 0) return "kino_500";
        if (m_vflat && m_looks->indexOf("flat") >= 0) return "flat";
    }
    if (m_mode == MNight && m_looks->indexOf("night") >= 0) return "night";
    return (m_photoLook.isEmpty() || m_looks->indexOf(m_photoLook) < 0) ? QString("native") : m_photoLook;
}

QSize DCamWindow::resFor() const
{
    QList<QSize> s = m_cam->sizes();
    if (s.isEmpty()) return QSize(0, 0);                    // first open: the engine takes the largest
    const bool small = (m_mode == MBurst || m_mode == MZoom || m_aspect == 2);
    const bool wide = (m_aspect == 1);
    QSize best; qint64 ba = 0;
    for (int i = 0; i < s.size(); i++) {
        const double r = (double)s[i].width() / qMax(1, s[i].height());
        const bool isWide = r > 1.6;
        if (isWide != wide) continue;
        qint64 a = (qint64)s[i].width() * s[i].height();
        if (small && a > 5200000) continue;                 // 5 Mp class
        if (a > ba) { ba = a; best = s[i]; }
    }
    return best.isValid() ? best : QSize(0, 0);
}

void DCamWindow::closeEngines()
{
    captureKeys(false);
    if (m_cam->state() != CamEngine::Closed) m_cam->close();
    if (m_vid->state() != VidEngine::Closed) m_vid->close();
}

void DCamWindow::openEngine()
{
    if (!m_fg && m_auto.isEmpty()) return;
    const QString want = wantedLook();
    if (want != m_looks->current() && !m_looks->busy()) { ensureLook(); return; }
    if (m_switching || m_looks->busy()) return;
    void *win = 0;
#ifdef Q_OS_SYMBIAN
    if (winId()) win = winId()->DrawableWindow();
#endif
    const QPoint g = mapToGlobal(QPoint(0, 0));
    if (isVideo()) {
        if (m_cam->state() != CamEngine::Closed) m_cam->close();
        m_vid->optDirect = m_direct; m_vid->directWindow = win;
        m_vid->directRect = QRect(g.x(), g.y() + 45, 480, 270);
        m_vid->micGainPct = -1;
        m_vid->optRecPriority = 0;
        m_vid->optRecPref = 0;
        if (m_vid->state() == VidEngine::Closed || m_vid->state() == VidEngine::Failed) m_vid->open();
    } else {
        if (m_vid->state() != VidEngine::Closed) m_vid->close();
        m_cam->optDirect = m_direct; m_cam->directWindow = win;
        m_cam->directRect = QRect(g.x(), g.y(), 480, 360);
        applyPhotoSettings();
        QSize want = resFor();
        if (m_cam->state() == CamEngine::Ready && (want == m_cam->captureSize() || !want.isValid())) return;
        m_cam->open(want);
    }
    dirtyAll();
}

void DCamWindow::ensureLook()
{
    const QString want = wantedLook();
    if (want == m_looks->current()) { openEngine(); return; }
    m_switching = true; m_wantLook = want;
    closeEngines();                         // the sensor reads its profile at power-on
    setMsg(U("LOOK: ") + m_looks->nameOf(want) + U("…"));
    if (!m_looks->apply(want)) { m_switching = false; QTimer::singleShot(10, this, SLOT(openEngine())); }
    dirtyAll();
}

void DCamWindow::onLookApplied(const QString &id, int err)
{
    m_switching = false;
    m_stripDirty = true;
    if (err) setMsg(QString(U("LOOK NOT CHANGED (%1)")).arg(err));
    else setMsg(U("LOOK: ") + m_looks->nameOf(id));
    if (err && id == wantedLook()) {    // do not loop on a broken look: fall back to what is active
        if (!isVideo() && m_mode != MNight) m_photoLook = m_looks->current();
    }
    QTimer::singleShot(30, this, SLOT(openEngine()));
}

void DCamWindow::applyPhotoSettings()
{
    m_cam->setFlash(m_flash);
    m_cam->setIso(m_iso);
    m_cam->setEv(m_ev);
    m_cam->setWb(m_wb);
    m_cam->setScene(m_mode == MNight ? (int)CCamera::EExposureNight : m_scene);
    m_cam->setFocusRange(m_focus);
    m_cam->setAfLight(0);
    if (m_mode != MZoom) m_cam->setZoom(0);
}

void DCamWindow::onCamState(int st)
{
    if (m_remote) m_remote->cameraState(st);
    if (st == CamEngine::Ready) {
        captureKeys(true);
        if (!m_readyLogged && startClock) { m_readyLogged = true; GLOG(QString("STARTUP camera ready (viewfinder %1) at %2 ms").arg(m_cam->vfDirect() ? "DIRECT" : "bitmap").arg(startClock->elapsed())); }
        if (m_mode == MZoom) m_cam->setZoom(m_cam->maxDigitalZoom() * m_zoomStep / 4);
        refreshInfo();
    } else if (st == CamEngine::Failed && !m_triedBaseline && (m_cam->optOrientOverride || m_cam->optUsageOrient || m_cam->optUseCaseHint)) {
        m_triedBaseline = true;
        GLOG("FALLBACK: open failed with levers (" + m_cam->lastError() + ") - retrying without orientation override / usage orientation / hint");
        m_cam->optOrientOverride = false; m_cam->optUsageOrient = false; m_cam->optUseCaseHint = false;
        QTimer::singleShot(600, this, SLOT(openEngine()));
    } else if (st == CamEngine::Failed) {
        setMsg(U("ERROR: ") + m_cam->lastError());
        if (m_cam->optDirect == false && m_direct) GLOG("direct viewfinder was refused earlier in this run");
    }
    if (st != CamEngine::Capturing && st != CamEngine::Ready) { m_af = 0; }
    dirtyAll();
}

void DCamWindow::onVidState(int st)
{
    if (st == VidEngine::Ready) captureKeys(true);
    if (st == VidEngine::Failed) setMsg(U("VIDEO ERROR: ") + m_vid->lastError());
    dirtyAll();
}

void DCamWindow::onFrame()
{
    if (m_remote) m_remote->frameArrived();
    if (!m_firstPaintLogged) return;
    update(vfRect());                       // bitmap viewfinder only: the viewfinder area, never the whole screen
}

void DCamWindow::captureKeys(bool on)
{
#ifndef Q_OS_SYMBIAN
    m_keys = on;
#else
    CCoeEnv *env = CCoeEnv::Static();
    if (!env) return;
    RWindowGroup &g = env->RootWin();
    if (on && !m_keys) {
        m_keyH[0] = g.CaptureKeyUpAndDowns(EStdKeyDevice7, 0, 0, 1);
        m_keyH[1] = g.CaptureKeyUpAndDowns(EStdKeyApplication1E, 0, 0, 1);
        m_keyH[2] = g.CaptureKey(EKeyDevice7, 0, 0, 1);
        m_keyH[3] = g.CaptureKey(EKeyApplication1E, 0, 0, 1);
        m_keys = true;
    } else if (!on && m_keys) {
        if (m_keyH[0] >= 0) g.CancelCaptureKeyUpAndDowns(m_keyH[0]);
        if (m_keyH[1] >= 0) g.CancelCaptureKeyUpAndDowns(m_keyH[1]);
        if (m_keyH[2] >= 0) g.CancelCaptureKey(m_keyH[2]);
        if (m_keyH[3] >= 0) g.CancelCaptureKey(m_keyH[3]);
        m_keys = false;
    }
#endif
}

void DCamWindow::setForeground(bool fg)
{
    if (fg == m_fg) return;
    m_fg = fg;
    GLOG(QString("FOREGROUND %1").arg(fg));
    if (!m_auto.isEmpty() && m_autoPos < m_auto.size()) return;        // a test run keeps the camera
    if (!fg) {
        if (m_vid->state() == VidEngine::Recording) m_vid->stopRec();
        m_lapseT->stop(); m_lapseOn = false; m_countT->stop(); m_count = 0;
        closeEngines();
        saveSettings();
    } else QTimer::singleShot(250, this, SLOT(openEngine()));
}

void DCamWindow::refreshInfo()
{
    m_free = camFreeBytes('E');
    m_bat = camBatteryPct(&m_batChg);
    m_railDirty = true;
}

void DCamWindow::onTick() { refreshInfo(); update(QRect(480, 0, 160, 360)); }

void DCamWindow::setMsg(const QString &s) { m_msg = s; m_msgT->start(); update(vfRect()); }
void DCamWindow::msgClear() { m_msg.clear(); update(vfRect()); }

// ================================================================ shooting
void DCamWindow::shutter()
{
    if (isVideo()) { toggleRec(); return; }
    if (m_lapseOn) { m_lapseT->stop(); m_lapseOn = false; setMsg(QString(U("TIMELAPSE: %1 FRAMES")).arg(m_lapseCount)); dirtyAll(); return; }
    if (m_count > 0) { m_countT->stop(); m_count = 0; setMsg(U("TIMER CANCELLED")); update(vfRect()); return; }
    if (m_cam->state() != CamEngine::Ready || m_burstLeft > 0) return;
    if (m_timer > 0 && m_mode != MLapse) { m_count = m_timer; m_countT->start(); update(vfRect()); return; }
    shootNow();
}

void DCamWindow::onCountdown()
{
    if (--m_count <= 0) { m_countT->stop(); m_count = 0; shootNow(); }
    update(vfRect());
}

void DCamWindow::shootNow()
{
    if (m_mode == MLapse) {
        m_lapseOn = true; m_lapseCount = 0;
        m_lapseT->start(qMax(1, m_lapseSec) * 1000);
        onLapse();
        dirtyAll();
        return;
    }
    if (m_mode == MBurst) { m_burstLeft = qMax(2, m_burstN); }
    if (m_af == 2 || m_focus == 0x20 || m_focus == 0x40) { captureOne(); return; }
    m_shootAfterAf = true;
    startAf(m_afPt.isNull() ? vfRect().center() : m_afPt);
}

void DCamWindow::onLapse()
{
    if (m_cam->state() != CamEngine::Ready) return;     // still saving the last one: skip this beat
    m_lapseCount++;
    captureOne();
}

void DCamWindow::burstNext() { if (m_burstLeft > 0) captureOne(); }

void DCamWindow::captureOne()
{
    QString path;
    QDir().mkpath(HP("E:/DCIM/DCam"));
    do { m_fileNo++; path = QString(HP("E:/DCIM/DCam/DCM_%1.jpg")).arg(m_fileNo, 4, 10, QChar('0')); } while (QFile::exists(path));
    GLOG(QString("CAPTURE %1 af=%2 range=0x%3").arg(path).arg(m_af == 2 ? "locked" : (m_af == 3 ? "FAILED" : (m_af == 1 ? "running" : "none"))).arg(m_focus, 0, 16));
    if (!m_cam->capture(path)) { GLOG("capture refused"); m_burstLeft = 0; return; }
    if (m_sound && g_tone) g_tone->play();
    m_shutFrame = 1; m_anim->start();
    update(vfRect());
}

void DCamWindow::startAf(const QPoint &pt)
{
    m_afPt = pt;
    if (isVideo()) { m_af = 1; m_vid->startAf(); update(vfRect()); return; }
    if (m_cam->state() != CamEngine::Ready) return;
    m_af = 1; m_cam->startAf();
    update(vfRect());
}

void DCamWindow::onAfDone(bool ok)
{
    m_af = ok ? 2 : 3;
    GLOG(QString("AF %1 (focus range 0x%2)").arg(ok ? "LOCKED" : "FAILED").arg(m_focus, 0, 16));
    if (m_shootAfterAf) { m_shootAfterAf = false; captureOne(); }
    if (m_remote) m_remote->afResult(ok);
    update(vfRect());
}

void DCamWindow::onCaptured(const QString &path, int bytes, int err, int ms)
{
    if (err == 0) {
        m_shots++; m_lastBytes = bytes;
        setMsg(QString("%1  %2 MB  %3 s").arg(QFileInfo(path).fileName()).arg(bytes / 1048576.0, 0, 'f', 1).arg(ms / 1000.0, 0, 'f', 1));
        GLOG(QString("SHOT %1 %2 B %3 ms look=%4 mode=%5").arg(path).arg(bytes).arg(ms).arg(m_looks->current()).arg(U(kModeName[m_mode])));
    } else { setMsg(U("CAPTURE FAILED, ") + errName(err)); m_burstLeft = 0; }
    if (m_burstLeft > 0 && --m_burstLeft > 0) QTimer::singleShot(30, this, SLOT(burstNext()));
    if (!m_halfDown && m_burstLeft == 0 && !m_lapseOn) { m_af = 0; m_cam->cancelAf(); }
    refreshInfo();
    saveSettings();
    dirtyAll();
    if (m_remote) m_remote->captureResult(path, bytes, err);
}

void DCamWindow::toggleRec()
{
    if (m_vid->state() == VidEngine::Recording) { m_vid->stopRec(); return; }
    if (m_vid->state() != VidEngine::Ready) return;
    VidMode m; m.w = m_vres == 1440 ? 1440 : (m_vres == 1080 ? 1920 : 1280); m.h = m_vres == 720 ? 720 : 1088;
    m.fps = (m_vcine == 24 || m_vcine == 25) ? m_vcine : m_vfps;
    VidCfg c = VidEngine::stockCfg(m);
    QString path;
    QDir().mkpath(HP("E:/DCIM/DCam"));
    do { m_vidNo++; path = QString(HP("E:/DCIM/DCam/DCM_V%1.mp4")).arg(m_vidNo, 4, 10, QChar('0')); } while (QFile::exists(path));
    qint64 fr = camFreeBytes('E');
    if (fr >= 0 && fr < Q_INT64_C(60) * 1048576) { setMsg(U("NO SPACE LEFT")); return; }
    m_vid->micGainPct = -1;
    m_vid->optRecPriority = 0;
    if (!m_vid->startRec(path, c, m_vbr * 1000000, m_vmic != 0, fr > 0 ? fr - Q_INT64_C(50) * 1048576 : 0)) { setMsg(U("RECORDING DID NOT START")); return; }
    setMsg(U("RECORDING…"));
    dirtyAll();
}

void DCamWindow::onRecStarted(int err)
{
    if (err) setMsg(U("RECORDING FAILED, ") + errName(err)); else m_recClock.start();
    dirtyAll();
}

void DCamWindow::onRecStopped(const QString &path, qint64 bytes, int ms, int err)
{
    int fix = err == 0 ? dv_fix_range_flag(QFile::encodeName(path).constData()) : 0;
    GLOG(QString("CLIP %1 %2 B %3 ms err %4 rangefix %5 look=%6").arg(path).arg(bytes).arg(ms).arg(err).arg(fix).arg(m_looks->current()));
    setMsg(QString("%1  %2 MB  %3 s").arg(QFileInfo(path).fileName()).arg(bytes / 1048576.0, 0, 'f', 1).arg(ms / 1000));
    saveSettings();
    dirtyAll();
}

// ================================================================ hardware keys
void DCamWindow::hwKey(int scan, bool down)
{
    if (scan == EStdKeyApplication1E) {             // camera key, half press: focus
        m_halfDown = down;
        if (down && camLive() && m_af != 1) startAf(vfRect().center());
        else if (!down && !m_shootAfterAf && !isVideo() && m_cam->state() == CamEngine::Ready) { m_cam->cancelAf(); m_af = 0; update(vfRect()); }
    } else if (scan == EStdKeyDevice7) {            // full press
        if (down) shutter();
    } else if (down && (scan == EStdKeyIncVolume || scan == EStdKeyApplicationC || scan == EStdKeyDecVolume || scan == EStdKeyApplicationD)) {
        const bool in = (scan == EStdKeyIncVolume || scan == EStdKeyApplicationC);
        if (isVideo()) { int st = qMax(1, m_vid->maxZoom() / 14); m_vid->setZoom(qBound(0, m_vid->zoom() + (in ? st : -st), m_vid->maxZoom())); }
        else { m_zoomStep = qBound(0, m_zoomStep + (in ? 1 : -1), 4); m_cam->setZoom(m_cam->maxDigitalZoom() * m_zoomStep / 4); setMsg(QString(U("ZOOM %1/4")).arg(m_zoomStep)); }
        m_barDirty = true; update();
    }
}

// ================================================================ surfaces and taps
void DCamWindow::setMode(int m)
{
    if (m == m_mode) { openSurface(SMain); return; }
    if (m_vid->state() == VidEngine::Recording) return;
    m_lapseT->stop(); m_lapseOn = false; m_burstLeft = 0; m_count = 0; m_countT->stop();
    const bool engineSwap = (m == MVideo) != (m_mode == MVideo);
    m_mode = m; m_zoomStep = (m == MZoom) ? 2 : 0;
    GLOG(QString("MODE %1").arg(U(kModeName[m])));
    saveSettings();
    m_surf = SMain; m_manual = false;
    if (engineSwap) closeEngines();
    ensureLook();
    dirtyAll();
}

void DCamWindow::openSurface(Surface s)
{
    m_surf = s; m_manual = false; m_manualAnim = 0;
    if (s == SLooks) {
        m_looks->scan();                    // someone may have added looks meanwhile: cheap folder list
        m_looks->loadThumbs();
        m_stripDirty = true;
        int cur = m_looks->indexOf(m_looks->current());
        m_lookScroll = qBound(0, cur * 176 - 240, qMax(0, m_looks->count() * 176 + 8 - 640));
    }
    dirtyAll();
}

QString DCamWindow::barLabel(int slot) const
{
    if (isVideo()) { static const char *v[5] = { "LOOK", "LIGHT", "FPS", "BITRATE", "VIDEO" }; return U(v[slot]); }
    static const char *a[5] = { "LOOK", "FLASH", "TIMER", "SIZE", "MANUAL" };
    if (slot == 2 && m_mode == MBurst) return U("BURST");
    if (slot == 2 && m_mode == MLapse) return U("INTERVAL");
    if (slot == 2 && m_mode == MZoom) return U("ZOOM");
    return U(a[slot]);
}

QString DCamWindow::barValue(int slot) const
{
    if (slot == 0) return m_looks->nameOf(m_looks->current());
    if (isVideo()) {
        if (slot == 1) return m_vlight ? U("ON") : U("OFF");
        if (slot == 2) return m_vcine == 500 ? QString("%1 1/500").arg(m_vfps) : (m_vcine ? QString("%1 CINE").arg(m_vcine) : QString::number(m_vfps));
        if (slot == 3) return QString(U("%1 Mbit")).arg(m_vbr);
        return U("SETUP ▸");
    }
    if (slot == 1) return m_flash == 0 ? U("OFF") : (m_flash == 1 ? U("AUTO") : U("ON"));
    if (slot == 2) {
        if (m_mode == MBurst) return QString(U("×%1")).arg(m_burstN);
        if (m_mode == MLapse) return QString(U("%1 s")).arg(m_lapseSec);
        if (m_mode == MZoom) return QString(U("%1/4")).arg(m_zoomStep);
        return m_timer ? QString(U("%1 s")).arg(m_timer) : U("OFF");
    }
    if (slot == 3) {
        QSize s = m_cam->captureSize();
        QString mp = s.isValid() ? QString(U("%1M")).arg((s.width() * (qint64)s.height() + 500000) / 1000000) : QString("…");
        return QString("%1 %2").arg(mp).arg(m_aspect == 1 ? "16:9" : "4:3");
    }
    return m_manual ? U("HIDE") : U("ISO EV WB");
}

int DCamWindow::barIcon(int slot) const
{
    if (isVideo()) { static const int v[5] = { ILook, ILight, IVideo, IGear, IGear }; return v[slot]; }
    if (slot == 2 && m_mode == MBurst) return IBurst;
    if (slot == 2 && m_mode == MLapse) return ILapse;
    if (slot == 2 && m_mode == MZoom) return IZoom;
    static const int a[5] = { ILook, IFlash, ITimer, IAspect, IManual };
    return a[slot];
}

void DCamWindow::barTap(int slot)
{
    if (slot == 0) { openSurface(m_surf == SLooks ? SMain : SLooks); return; }
    if (isVideo()) {
        if (slot == 1) { m_vlight = !m_vlight; m_vid->setLight(m_vlight != 0); }
        else if (slot == 2) { if (m_vcine) m_vcine = 0; else m_vfps = m_vfps == 30 ? 25 : (m_vfps == 25 ? 24 : 30); ensureLook(); }
        else if (slot == 3) m_vbr = m_vbr == 12 ? 20 : (m_vbr == 20 ? 30 : 12);
        else openSurface(SVideo);
        saveSettings(); dirtyAll(); return;
    }
    if (slot == 1) { m_flash = (m_flash + 1) % 3; m_cam->setFlash(m_flash); }
    else if (slot == 2) {
        if (m_mode == MBurst) m_burstN = m_burstN == 3 ? 5 : (m_burstN == 5 ? 10 : 3);
        else if (m_mode == MLapse) m_lapseSec = m_lapseSec == 2 ? 5 : (m_lapseSec == 5 ? 10 : (m_lapseSec == 10 ? 30 : 2));
        else if (m_mode == MZoom) { m_zoomStep = (m_zoomStep + 1) % 5; m_cam->setZoom(m_cam->maxDigitalZoom() * m_zoomStep / 4); }
        else m_timer = m_timer == 0 ? 2 : (m_timer == 2 ? 10 : 0);
    } else if (slot == 3) {
        if (m_mode == MBurst || m_mode == MZoom) m_aspect = m_aspect == 1 ? 0 : 1;
        else m_aspect = (m_aspect + 1) % 3;
        saveSettings(); openEngine();
    } else if (slot == 4) { m_manual = !m_manual; m_manualAnim = 0; m_anim->start(); m_surf = SMain; }
    saveSettings(); dirtyAll();
}

QString DCamWindow::manualLabel(int row) const
{
    static const char *l[6] = { "ISO", "EXPOSURE", "EV COMPENSATION", "WHITE BALANCE", "FOCUS", "SHUTTER SOUND" };
    return U(l[row]);
}

QString DCamWindow::manualValue(int row) const
{
    switch (row) {
    case 0: return m_iso ? QString::number(m_iso) : U("AUTO");
    case 1: return m_scene == (int)CCamera::EExposureSport ? U("SHORT") : (m_scene == (int)CCamera::EExposureNight ? U("LONG") : (m_scene == (int)CCamera::EExposureVeryLong ? U("VERY LONG") : U("AUTO")));
    case 2: return m_ev == 0 ? QString("0") : QString("%1%2").arg(m_ev > 0 ? "+" : "").arg(m_ev / 100.0, 0, 'f', 1);
    case 3: return m_wb == (int)CCamera::EWBDaylight ? U("SUNNY") : (m_wb == (int)CCamera::EWBCloudy ? U("CLOUDY") : (m_wb == (int)CCamera::EWBTungsten ? U("TUNGSTEN") : (m_wb == (int)CCamera::EWBFluorescent ? U("FLUORESC.") : U("AUTO"))));
    case 4: return m_focus == 1 ? U("MACRO") : (m_focus == 0x20 ? U("HYPERFOCAL") : (m_focus == 0x40 ? U("INFINITY") : U("TOUCH")));
    default: return m_sound ? U("ON") : U("OFF");
    }
}

static int stepIn(const QList<int> &vals, int cur, int dir)
{
    if (vals.isEmpty()) return cur;
    int i = vals.indexOf(cur);
    if (i < 0) i = 0;
    return vals[qBound(0, i + dir, vals.size() - 1)];
}

void DCamWindow::manualStep(int row, int dir)
{
    QList<int> v;
    switch (row) {
    case 0: v << 0; v += m_cam->isoRates(); m_iso = stepIn(v, m_iso, dir); m_cam->setIso(m_iso); break;
    case 1: { v << 0; unsigned sm = m_cam->sceneModes();
              if (sm & CCamera::EExposureSport) v << (int)CCamera::EExposureSport;
              if (sm & CCamera::EExposureNight) v << (int)CCamera::EExposureNight;
              if (sm & CCamera::EExposureVeryLong) v << (int)CCamera::EExposureVeryLong;
              m_scene = stepIn(v, m_scene, dir); if (m_mode != MNight) m_cam->setScene(m_scene); break; }
    case 2: v = m_cam->evSteps(); if (v.isEmpty()) v << -200 << -100 << 0 << 100 << 200; m_ev = stepIn(v, m_ev, dir); m_cam->setEv(m_ev); break;
    case 3: { v << 0; unsigned wm = m_cam->wbModes();
              if (wm & CCamera::EWBDaylight) v << (int)CCamera::EWBDaylight;
              if (wm & CCamera::EWBCloudy) v << (int)CCamera::EWBCloudy;
              if (wm & CCamera::EWBTungsten) v << (int)CCamera::EWBTungsten;
              if (wm & CCamera::EWBFluorescent) v << (int)CCamera::EWBFluorescent;
              m_wb = stepIn(v, m_wb, dir); m_cam->setWb(m_wb); break; }
    case 4: v << 0x40 << 0x20 << 0 << 1; m_focus = stepIn(v, m_focus, dir); m_cam->setFocusRange(m_focus); if (m_focus == 1 || m_focus == 0) startAf(vfRect().center()); break;
    default: m_sound = !m_sound; if (m_sound && !g_tone) { g_tone = new Tone; g_tone->prepare("Z:/system/sounds/digital/capture.wav"); } break;
    }
    GLOG(QString("MANUAL %1 -> %2").arg(manualLabel(row)).arg(manualValue(row)));
    saveSettings(); dirtyAll();
}

// manual panel geometry: slides in from the right edge of the viewfinder in 3 frames
static QRect manualRect(int frame) { const int w = 290; return QRect(480 - w * qMin(frame, 3) / 3, 48, w, 312); }
static QRect manualRow(int i, int frame) { QRect r = manualRect(frame); return QRect(r.left() + 6, r.top() + 4 + i * 51, r.width() - 12, 48); }

void DCamWindow::modesTap(const QPoint &pt)
{
    if (QRect(0, 0, 120, 44).contains(pt)) { openSurface(SMain); return; }
    for (int i = 0; i < MCount; i++) {
        QRect t(13 + (i % 3) * 209, 54 + (i / 3) * 150, 196, 140);
        if (t.contains(pt)) { setMode(i); return; }
    }
}

void DCamWindow::videoTap(const QPoint &pt)
{
    if (QRect(0, 0, 120, 44).contains(pt)) { openSurface(SMain); return; }
    const int row = (pt.y() - 48) / 52;
    if (pt.y() < 48 || row > 5) return;
    const int seg = (pt.x() - 210) / 106;
    if (pt.x() < 210 || seg > 3) return;
    bool look = false;
    if (row == 5 && seg < 2) {                              // sound: on / off
        m_vmic = seg == 0 ? -1 : 0;
        if (isVideo() && m_vid->state() == VidEngine::Ready) { closeEngines(); QTimer::singleShot(50, this, SLOT(openEngine())); }
    }
    else if (row == 0 && seg < 3) { static const int f[3] = { 24, 25, 30 }; m_vfps = f[seg]; if ((m_vcine == 24 || m_vcine == 25) && m_vcine != m_vfps) { m_vcine = 0; look = true; } }
    else if (row == 1 && seg < 3) { static const int b[3] = { 12, 20, 30 }; m_vbr = b[seg]; }
    else if (row == 2 && seg < 4) { static const int c[4] = { 0, 25, 24, 500 }; m_vcine = c[seg]; if (m_vcine == 24 || m_vcine == 25) m_vfps = m_vcine; look = true; }
    else if (row == 3 && seg < 2) { m_vflat = seg; look = true; }
    else if (row == 4 && seg < 3) { static const int v[3] = { 1080, 1440, 720 }; m_vres = v[seg]; }
    saveSettings();
    if (look && isVideo()) ensureLook();
    dirtyAll();
}

void DCamWindow::pickLook(int idx)
{
    if (idx < 0 || idx >= m_looks->count()) return;
    const QString id = m_looks->at(idx).id;
    GLOG("LOOK picked " + id);
    if (isVideo()) { m_vcine = 0; m_vflat = 0; }       // a look picked by hand wins over the video shortcuts
    m_photoLook = id;
    if (m_mode == MNight && id != "night") m_mode = MPhoto;
    m_stripDirty = true;
    saveSettings();
    ensureLook();
}

void DCamWindow::looksTap(const QPoint &pt)
{
    if (QRect(560, 150, 80, 32).contains(pt)) { openSurface(SMain); return; }
    if (pt.y() < 184) return;
    pickLook((pt.x() + m_lookScroll - 8) / 176);
}

// ---------------------------------------------------------------- touch routing
static const int kRailX = 480;
static int railHit(const QPoint &p)
{
    if (p.x() < kRailX) return 0;
    QPoint q(p.x() - kRailX, p.y());
    if (QRect(8, 26, 144, 58).contains(q)) return 1;
    if (QRect(8, 90, 144, 142).contains(q)) return 2;
    if (QRect(8, 296, 144, 60).contains(q)) return 4;
    return 0;
}

void DCamWindow::mousePressEvent(QMouseEvent *e)
{
    m_press = m_last = e->pos(); m_drag = false; m_scroll0 = m_lookScroll; m_pressId = 0;
    if (m_surf == SMain || m_surf == SLooks) {
        int r = railHit(e->pos());
        if (r && !(m_surf == SLooks && e->pos().y() >= 150)) { m_pressId = r; m_railDirty = true; update(QRect(480, 0, 160, 360)); }
    }
}

void DCamWindow::mouseMoveEvent(QMouseEvent *e)
{
    m_last = e->pos();
    if ((m_last - m_press).manhattanLength() > 14) m_drag = true;
    if (m_surf == SLooks && m_press.y() >= 184 && m_drag) {
        m_lookScroll = qBound(0, m_scroll0 - (m_last.x() - m_press.x()), qMax(0, m_looks->count() * 176 + 8 - 640));
        update(QRect(0, 150, 640, 210));
    } else if (m_surf == SMain && m_manual && m_drag) {
        // drag across a manual row = several steps (every 40 px)
    }
}

void DCamWindow::mouseReleaseEvent(QMouseEvent *e)
{
    const QPoint pt = e->pos();
    const int pid = m_pressId; m_pressId = 0;
    if (pid) { m_railDirty = true; update(QRect(480, 0, 160, 360)); }
    // edge swipe from the left = back (as in Android, what Павел asked for every ΔOS program)
    if (m_press.x() < 18 && pt.x() - m_press.x() > 90) {
        if (m_surf != SMain) openSurface(SMain);
        else if (m_manual) { m_manual = false; dirtyAll(); }
#ifdef Q_OS_SYMBIAN
        else { CCoeEnv *env = CCoeEnv::Static(); if (env) env->RootWin().SetOrdinalPosition(-1); }
#endif
        return;
    }
    if (m_surf == SModes) { if (!m_drag) modesTap(pt); return; }
    if (m_surf == SVideo) { if (!m_drag || pt.y() > 300) videoTap(pt); return; }
    if (m_surf == SLooks && m_press.y() >= 150) { if (!m_drag) looksTap(pt); return; }
    if (m_drag) {
        // horizontal swipe on the viewfinder = next / previous look, without opening the carousel
        if (m_surf == SMain && !m_manual && m_press.x() < 480 && qAbs(pt.x() - m_press.x()) > 120 && qAbs(pt.y() - m_press.y()) < 60) {
            int i = m_looks->indexOf(m_looks->current()) + (pt.x() < m_press.x() ? 1 : -1);
            if (i < 0) i = m_looks->count() - 1;
            if (i >= m_looks->count()) i = 0;
            pickLook(i);
        }
        return;
    }
    if (pid && pid == railHit(pt)) {
        if (pid == 1) openSurface(SModes);
        else if (pid == 2) shutter();
        else if (pid == 4) openSurface(m_surf == SLooks ? SMain : SLooks);
        return;
    }
    if (pt.x() < 480 && pt.y() < 48) { barTap(pt.x() / 96); return; }
    if (m_manual && manualRect(3).contains(pt)) {
        for (int i = 0; i < 6; i++) {
            QRect r = manualRow(i, 3);
            if (!r.contains(pt)) continue;
            if (pt.x() < r.left() + 64) manualStep(i, -1);
            else if (pt.x() > r.right() - 64) manualStep(i, 1);
            else manualStep(i, 1);
            return;
        }
        return;
    }
    if (pt.x() < 480 && camLive()) {
        if (m_surf == SLooks) { openSurface(SMain); return; }
        if (m_focus == 0x20 || m_focus == 0x40) { m_focus = 0; m_cam->setFocusRange(0); }
        startAf(pt);                    // focus by touch: AF runs, the bracket stands where the finger was
    }
}

// ================================================================ animation
void DCamWindow::onAnim()
{
    bool more = false;
    if (m_shutFrame > 0) { if (++m_shutFrame > 5) m_shutFrame = 0; else more = true; }
    if (m_manual && m_manualAnim < 3) { m_manualAnim++; more = true; update(QRect(180, 48, 300, 312)); }
    if (!more) m_anim->stop();
    update(vfRect());
}

// ================================================================ drawing
void DCamWindow::paintEvent(QPaintEvent *ev)
{
    QPainter p(this);
    p.setClipRegion(ev->region());
    if (m_surf == SModes) drawModes(p);
    else if (m_surf == SVideo) drawVideo(p);
    else {
        if (ev->region().intersects(vfRect())) { drawVf(p); drawOverlays(p); }
        if (m_barDirty) buildBar();
        p.drawImage(0, 0, m_bar);
        if (m_railDirty) buildRail();
        p.drawImage(480, 0, m_rail);
        if (m_manual) drawManual(p);
        if (m_surf == SLooks) drawLooks(p);
    }
    if (!m_firstPaintLogged && startClock) {
        m_firstPaintLogged = true;
        GLOG(QString("STARTUP first paint at %1 ms").arg(startClock->elapsed()));
    }
}

void DCamWindow::drawVf(QPainter &p)
{
    const QRect vf = vfRect();
    const bool live = camLive() && !m_switching;
    const bool direct = isVideo() ? m_vid->vfDirect() : m_cam->vfDirect();
    if (live && direct) {
        // the camera paints this area itself (surface behind the window): make our pixels fully transparent there
        QRect hole = isVideo() ? QRect(0, 45, 480, 270) : m_cam->directShown().translated(-mapToGlobal(QPoint(0, 0)));
        if (!hole.isValid() || !vf.contains(hole.center())) hole = vf;
        p.fillRect(vf, kInk);
        p.setCompositionMode(QPainter::CompositionMode_Source);
        p.fillRect(hole, Qt::transparent);
        p.setCompositionMode(QPainter::CompositionMode_SourceOver);
        return;
    }
    p.fillRect(vf, kInk);
    const QImage &img = isVideo() ? m_vid->frame() : m_cam->frame();
    if (live && !img.isNull()) {
        int w = vf.width(), h = w * img.height() / qMax(1, img.width());
        if (h > vf.height()) { h = vf.height(); w = h * img.width() / qMax(1, img.height()); }
        QRect t(vf.left() + (vf.width() - w) / 2, vf.top() + (vf.height() - h) / 2, w, h);
        if (img.size() == t.size()) p.drawImage(t.topLeft(), img); else p.drawImage(t, img);
        return;
    }
    // no picture: dotted raster + pixel Δ + what is happening
    for (int y = 60; y < 360; y += 12) for (int x = 6; x < 480; x += 12) p.fillRect(x, y, 2, 2, kViolet);
    pixDelta(p, 240, 120, 12, 6, kViolet2, false);
    QString s = m_switching ? U("CHANGING LOOK…") : (isVideo() ? (m_vid->state() == VidEngine::Failed ? m_vid->lastError() : U("STARTING VIDEO…"))
                                                 : (m_cam->state() == CamEngine::Failed ? m_cam->lastError() : U("STARTING SENSOR…")));
    txt(p, QRect(0, 210, 480, 30), Qt::AlignCenter, s, 16, true, kCream);
}

void DCamWindow::drawOverlays(QPainter &p)
{
    const QRect vf = vfRect();
    const bool live = camLive() && !m_switching;
    if (live && m_shutFrame == 0) {
        // focus bracket: square corners, cream idle/focusing, lime locked, red failed
        const QColor c = m_af == 2 ? kLime : (m_af == 3 ? kRed : kCream);
        QPoint c0 = m_afPt.isNull() ? vf.center() : m_afPt;
        c0.setX(qBound(60, c0.x(), 420)); c0.setY(qBound(90, c0.y(), 320));
        const int bw = 40, bh = 30, k = 12, t = (m_af == 2 || m_af == 3) ? 3 : 2;
        if (m_af != 0 || !m_afPt.isNull()) {
            int xs[2] = { c0.x() - bw, c0.x() + bw - k }, ys[2] = { c0.y() - bh, c0.y() + bh - t };
            for (int i = 0; i < 2; i++) for (int j = 0; j < 2; j++) {
                p.fillRect(xs[i], ys[j], k, t, c);
                p.fillRect(i ? c0.x() + bw - t : c0.x() - bw, j ? c0.y() + bh - k : c0.y() - bh, t, k, c);
            }
        }
        // rule-of-thirds dots (pixel crosses, not lines: the picture stays clean)
        for (int i = 1; i < 3; i++) for (int j = 1; j < 3; j++) { int x = i * 160, y = 48 + j * 104; p.fillRect(x - 3, y, 7, 1, QColor(243, 233, 210, 150)); p.fillRect(x, y - 3, 1, 7, QColor(243, 233, 210, 150)); }
    }
    // Δ shutter: a pixel triangle closes over the frame and opens again (5 frames, 70 ms, blocks of 8 px, no smoothing)
    if (m_shutFrame > 0) {
        static const int rowsFor[6] = { 0, 8, 22, 46, 22, 8 };
        const int rows = rowsFor[m_shutFrame], px = 8;
        if (m_shutFrame == 3) p.fillRect(vf, kInk);
        pixDelta(p, 240, 180 - rows * px / 2, rows, px, m_shutFrame == 3 ? kViolet : kInk, true);
        if (m_shutFrame == 3) pixDelta(p, 240, 180 - rows * px / 2, rows, px, kCream, false);
    }
    if (m_count > 0) {                      // self-timer: big pixel number
        QRect r(190, 130, 100, 100);
        box(p, r, kViolet, kCream);
        txt(p, r, Qt::AlignCenter, QString::number(m_count), 64, true, kYellow);
    }
    if (isVideo() && m_vid->state() == VidEngine::Recording) {
        p.fillRect(QRect(0, 48, 480, 3), kRed); p.fillRect(QRect(0, 357, 480, 3), kRed);
        int s = m_recClock.elapsed() / 1000;
        QRect r(8, 58, 120, 28);
        p.fillRect(r, kInk);
        p.fillRect(QRect(r.left() + 8, r.top() + 9, 10, 10), (s & 1) ? kRed : QColor(0x80, 0x10, 0x10));
        txt(p, r.adjusted(26, 0, 0, 0), Qt::AlignVCenter | Qt::AlignLeft, QString("%1:%2").arg(s / 60, 2, 10, QChar('0')).arg(s % 60, 2, 10, QChar('0')), 16, true, kCream);
        QTimer::singleShot(500, this, SLOT(onTick()));
    }
    if (m_lapseOn) {
        QRect r(8, 58, 170, 28); p.fillRect(r, kInk);
        txt(p, r, Qt::AlignCenter, QString(U("TIMELAPSE · %1")).arg(m_lapseCount), 14, true, kYellow);
    }
    if (m_mode == MZoom && m_zoomStep > 0) {
        QRect r(392, 58, 80, 26); p.fillRect(r, kInk);
        txt(p, r, Qt::AlignCenter, QString(U("ZOOM %1/4")).arg(m_zoomStep), 13, true, kCream);
    }
    if (!m_msg.isEmpty() && m_surf != SLooks) {
        QFontMetrics fm(fnt(14, true));
        int w = qMin(464, fm.width(m_msg) + 20);
        QRect r(8, 322, w, 28);
        p.fillRect(r.translated(2, 3), kInk);
        p.fillRect(r, kViolet);
        txt(p, r, Qt::AlignCenter, m_msg, 14, true, kCream);
    }
}

void DCamWindow::buildBar()
{
    m_barDirty = false;
    m_bar = QImage(480, 48, QImage::Format_ARGB32_Premultiplied);
    m_bar.fill(0);
    QPainter p(&m_bar);
    p.fillRect(QRect(0, 0, 480, 46), QColor(0x2B, 0x1B, 0x4A, 225));
    p.fillRect(QRect(0, 46, 480, 2), kInk);
    for (int i = 0; i < 5; i++) {
        const int x = i * 96;
        const bool on = (i == 0 && m_surf == SLooks) || (i == 4 && !isVideo() && m_manual) || (i == 1 && !isVideo() && m_flash) || (i == 1 && isVideo() && m_vlight)
                        || (i == 2 && !isVideo() && m_mode == MPhoto && m_timer) || (i == 2 && isVideo() && m_vcine);
        icon(p, x + 8, 9, barIcon(i), 2, on ? kYellow : kCream);
        txt(p, QRect(x + 36, 4, 58, 14), Qt::AlignLeft | Qt::AlignVCenter, barLabel(i), 10, false, kDim);
        txt(p, QRect(x + 36, 18, 58, 24), Qt::AlignLeft | Qt::AlignVCenter, QFontMetrics(fnt(14, true)).elidedText(barValue(i), Qt::ElideRight, 58), 14, true, on ? kYellow : kCream);
        if (i) for (int y = 8; y < 40; y += 4) p.fillRect(x, y, 1, 2, kDim);
        if (on) p.fillRect(QRect(x + 4, 42, 88, 3), kYellow);
    }
}

void DCamWindow::buildRail()
{
    m_railDirty = false;
    m_rail = QImage(160, 360, QImage::Format_RGB32);
    QPainter p(&m_rail);
    p.fillRect(m_rail.rect(), kViolet);
    for (int y = 30; y < 360; y += 10) for (int x = 4; x < 160; x += 10) p.fillRect(x, y, 1, 1, kViolet2);
    // trusted strip: the camera-on mark is drawn from the engine state only, nothing else writes here
    p.fillRect(QRect(0, 0, 160, 22), kInk);
    const bool on = camLive();
    const bool mic = isVideo() && m_vid->state() == VidEngine::Recording && m_vmic != 0;
    p.fillRect(QRect(6, 7, 8, 8), on ? kLime : kDim);
    txt(p, QRect(18, 0, 80, 22), Qt::AlignVCenter | Qt::AlignLeft, on ? U("CAMERA") : U("OFF"), 11, true, on ? kLime : kDim);
    if (mic) { p.fillRect(QRect(84, 7, 8, 8), kRed); txt(p, QRect(95, 0, 30, 22), Qt::AlignVCenter | Qt::AlignLeft, U("MIC"), 11, true, kRed); }
    if (m_bat >= 0) txt(p, QRect(110, 0, 46, 22), Qt::AlignVCenter | Qt::AlignRight, QString("%1%2%").arg(m_batChg ? "+" : "").arg(m_bat), 11, false, m_bat < 20 ? kRed : kCream);
    // mode button
    QRect mr(8, 28, 144, 54);
    box(p, mr, kViolet2, kCream, m_pressId == 1, 3);
    QPoint o = m_pressId == 1 ? QPoint(2, 3) : QPoint(0, 0);
    txt(p, QRect(16, 31, 100, 14).translated(o), Qt::AlignLeft | Qt::AlignVCenter, U("MODE ▸"), 10, false, kDim);
    txt(p, QRect(16, 45, 104, 32).translated(o), Qt::AlignLeft | Qt::AlignVCenter, U(kModeName[m_mode]), m_mode == MLapse || m_mode == MZoom ? 15 : 20, true, kCream);
    icon(p, 122 + o.x(), 44 + o.y(), kModeIcon[m_mode], 2, kYellow);
    // shutter: cream square, pixel Δ inside (red Δ for video, red square while recording)
    QRect sr(12, 92, 136, 136);
    const bool rec = isVideo() && m_vid->state() == VidEngine::Recording;
    const bool ready = isVideo() ? (m_vid->state() == VidEngine::Ready || rec) : m_cam->state() == CamEngine::Ready;
    box(p, sr, ready ? kCream : kDim, kInk, m_pressId == 2, 5);
    QPoint so = m_pressId == 2 ? QPoint(4, 5) : QPoint(0, 0);
    if (rec) p.fillRect(QRect(52, 132, 56, 56).translated(so), kRed);
    else pixDelta(p, 80 + so.x(), 116 + so.y(), 15, 6, isVideo() ? kRed : kViolet, isVideo() || m_lapseOn);
    if (m_burstLeft > 0) txt(p, sr.translated(so), Qt::AlignBottom | Qt::AlignHCenter, QString(U("%1 more")).arg(m_burstLeft), 12, true, kViolet);
    // frame counter on film: perforations, frame number, shots left
    QRect fr(8, 238, 144, 50);
    p.fillRect(fr.translated(2, 3), kInk);
    p.fillRect(fr, QColor(0x1A, 0x10, 0x30));
    for (int x = fr.left() + 4; x < fr.right() - 4; x += 10) { p.fillRect(x, fr.top() + 3, 5, 4, kCream); p.fillRect(x, fr.bottom() - 6, 5, 4, kCream); }
    const int num = isVideo() ? m_vidNo : m_fileNo;
    txt(p, QRect(fr.left() + 6, fr.top() + 9, 84, 32), Qt::AlignLeft | Qt::AlignVCenter, QString(U("№%1")).arg(num, 4, 10, QChar('0')), 18, true, kYellow);
    int per = m_lastBytes > 0 ? m_lastBytes : (m_cam->captureSize().width() * (qint64)m_cam->captureSize().height() > 20000000 ? 9000000 : 1600000);
    QString left = m_free >= 0 ? (isVideo() ? QString(U("%1 min")).arg(m_free / ((qint64)m_vbr * 125000 * 60)) : QString(U("%1 left")).arg(m_free / qMax(1, per))) : QString("--");
    txt(p, QRect(fr.left() + 82, fr.top() + 9, 58, 32), Qt::AlignRight | Qt::AlignVCenter, left, 11, false, kCream);
    // look tag
    QRect lr(8, 298, 144, 54);
    box(p, lr, m_surf == SLooks ? kYellow : kViolet2, kCream, m_pressId == 4, 3);
    QPoint lo = m_pressId == 4 ? QPoint(2, 3) : QPoint(0, 0);
    const QColor lc = m_surf == SLooks ? kInk : kCream;
    txt(p, QRect(16, 301, 120, 14).translated(lo), Qt::AlignLeft | Qt::AlignVCenter, m_switching ? U("LOOK · CHANGING…") : U("LOOK ▸"), 10, false, m_surf == SLooks ? kInk : kDim);
    txt(p, QRect(16, 315, 130, 32).translated(lo), Qt::AlignLeft | Qt::AlignVCenter, QFontMetrics(fnt(16, true)).elidedText(m_looks->nameOf(m_looks->current()), Qt::ElideRight, 128), 16, true, lc);
}

void DCamWindow::drawManual(QPainter &p)
{
    const QRect r = manualRect(m_manualAnim);
    p.fillRect(r.translated(-4, 4), kInk);
    p.fillRect(r, QColor(0x2B, 0x1B, 0x4A, 238));
    p.fillRect(QRect(r.left(), r.top(), 3, r.height()), kYellow);
    for (int i = 0; i < 6; i++) {
        QRect row = manualRow(i, m_manualAnim);
        txt(p, QRect(row.left() + 66, row.top() + 1, row.width() - 132, 14), Qt::AlignCenter, manualLabel(i), 10, false, kDim);
        txt(p, QRect(row.left() + 66, row.top() + 14, row.width() - 132, 32), Qt::AlignCenter, manualValue(i), 17, true, kCream);
        QRect a(row.left(), row.top() + 4, 56, 40), b(row.right() - 56, row.top() + 4, 56, 40);
        box(p, a, kViolet2, kCream, false, 3); box(p, b, kViolet2, kCream, false, 3);
        // pixel arrows
        for (int k = 0; k < 6; k++) { p.fillRect(a.center().x() - 6 + k * 2, a.center().y() - k, 2, 2 * k + 1, kCream); p.fillRect(b.center().x() + 6 - k * 2, b.center().y() - k, 2, 2 * k + 1, kCream); }
        if (i < 5) for (int x = row.left() + 60; x < row.right() - 60; x += 4) p.fillRect(x, row.bottom() + 2, 2, 1, kViolet2);
    }
}

void DCamWindow::buildStrip()
{
    m_stripDirty = false;
    const int n = m_looks->count();
    m_strip = QImage(qMax(640, n * 176 + 8), 172, QImage::Format_RGB32);
    QPainter p(&m_strip);
    p.fillRect(m_strip.rect(), kInk);
    const QString cur = m_looks->current();
    for (int i = 0; i < n; i++) {
        const Look &l = m_looks->at(i);
        const bool sel = l.id == cur, pend = m_switching && l.id == m_wantLook;
        QRect c(8 + i * 176, 4, 168, 160);
        box(p, c, sel ? kYellow : kCream, sel ? kYellow : kCream, false, 4);
        p.fillRect(QRect(c.left() + 4, c.top() + 4, 160, 90), kInk);
        if (!l.thumb.isNull()) p.drawImage(c.left() + 4, c.top() + 4, l.thumb);
        if (sel) { p.fillRect(QRect(c.left() + 4, c.top() + 4, 62, 18), kYellow); txt(p, QRect(c.left() + 4, c.top() + 4, 62, 18), Qt::AlignCenter, U("● ACTIVE"), 10, true, kInk); }
        if (pend) { p.fillRect(QRect(c.left() + 4, c.top() + 4, 160, 90), QColor(0x0C, 0x07, 0x20)); txt(p, QRect(c.left() + 4, c.top() + 4, 160, 90), Qt::AlignCenter, U("CHANGING…"), 14, true, kYellow); }
        txt(p, QRect(c.left() + 6, c.top() + 96, 158, 22), Qt::AlignLeft | Qt::AlignVCenter, QFontMetrics(fnt(15, true)).elidedText(l.name, Qt::ElideRight, 156), 15, true, kInk);
        txt(p, QRect(c.left() + 6, c.top() + 118, 158, 38), Qt::AlignLeft | Qt::AlignTop | Qt::TextWordWrap, l.desc, 11, false, kViolet);
    }
}

void DCamWindow::drawLooks(QPainter &p)
{
    if (m_stripDirty) buildStrip();
    p.fillRect(QRect(0, 150, 640, 34), kViolet);
    p.fillRect(QRect(0, 150, 640, 2), kYellow);
    icon(p, 8, 160, ILook, 2, kYellow);
    txt(p, QRect(36, 152, 400, 30), Qt::AlignLeft | Qt::AlignVCenter, QString(U("LOOKS · %1 · swipe ←→, tap to pick")).arg(m_looks->count()), 13, true, kCream);
    QRect x(560, 154, 76, 26);
    box(p, x, kViolet2, kCream, false, 2);
    txt(p, x, Qt::AlignCenter, U("✕ CLOSE"), 10, true, kCream);
    p.drawImage(QPoint(0, 184), m_strip, QRect(m_lookScroll, 0, 640, 172));
    // scroll position as pixel dots
    const int n = m_looks->count();
    for (int i = 0; i < n; i++) p.fillRect(320 - n * 5 + i * 10, 354, 6, 4, (i * 176 + 88 >= m_lookScroll && i * 176 + 88 < m_lookScroll + 640) ? kYellow : kViolet2);
}

static void header(QPainter &p, const QString &title, int ic)
{
    p.fillRect(QRect(0, 0, 640, 44), kViolet);
    p.fillRect(QRect(0, 44, 640, 2), kYellow);
    box(p, QRect(6, 6, 104, 32), kViolet2, kCream, false, 3);
    icon(p, 14, 10, IBack, 2, kCream);
    txt(p, QRect(42, 6, 66, 32), Qt::AlignLeft | Qt::AlignVCenter, U("BACK"), 12, true, kCream);
    icon(p, 130, 10, ic, 2, kYellow);
    txt(p, QRect(160, 0, 470, 44), Qt::AlignLeft | Qt::AlignVCenter, title, 18, true, kCream);
    txt(p, QRect(400, 0, 232, 44), Qt::AlignRight | Qt::AlignVCenter, QString::fromUtf8("ΔCam ") + DCAM_VERSION, 14, true, kYellow);
}

void DCamWindow::drawModes(QPainter &p)
{
    p.fillRect(rect(), kInk);
    for (int y = 50; y < 360; y += 12) for (int x = 6; x < 640; x += 12) p.fillRect(x, y, 1, 1, kViolet);
    header(p, U("MODES"), IGear);
    for (int i = 0; i < MCount; i++) {
        QRect t(13 + (i % 3) * 209, 54 + (i / 3) * 150, 196, 140);
        const bool cur = i == m_mode;
        box(p, t, cur ? kYellow : kCream, kInk, false, 5);
        icon(p, t.left() + 12, t.top() + 12, kModeIcon[i], 5, cur ? kInk : kViolet);
        txt(p, QRect(t.left() + 12, t.top() + 76, t.width() - 20, 28), Qt::AlignLeft | Qt::AlignVCenter, U(kModeName[i]), 20, true, kInk);
        txt(p, QRect(t.left() + 12, t.top() + 104, t.width() - 20, 32), Qt::AlignLeft | Qt::AlignTop | Qt::TextWordWrap, U(kModeSub[i]), 11, false, kViolet);
        if (cur) txt(p, QRect(t.right() - 90, t.top() + 10, 80, 16), Qt::AlignRight, U("● CURRENT"), 10, true, kInk);
    }
}

void DCamWindow::drawVideo(QPainter &p)
{
    p.fillRect(rect(), kInk);
    header(p, U("VIDEO · SETTINGS"), IVideo);
    static const char *rows[6] = { "FPS", "BITRATE, Mbit/s", "VIDEO SHUTTER", "COLOUR", "SIZE", "SOUND (AAC 256k)" };
    static const char *segs[6][4] = { { "24", "25", "30", 0 }, { "12", "20", "30", 0 }, { "AUTO", "1/50 · 25", "1/48 · 24", "1/500" },
                                      { "PHOTO LOOK", "FLAT", 0, 0 }, { "1080p", "4:3", "720p", 0 }, { "ON", "OFF", 0, 0 } };
    for (int r = 0; r < 6; r++) {
        const int y = 52 + r * 52;
        txt(p, QRect(12, y, 190, 42), Qt::AlignLeft | Qt::AlignVCenter, U(rows[r]), 13, true, kCream);
        for (int k = 0; k < 4 && segs[r][k]; k++) {
            bool on = false;
            const bool cine = m_vcine == 24 || m_vcine == 25;
            if (r == 0) on = (cine ? m_vcine : m_vfps) == (k == 0 ? 24 : (k == 1 ? 25 : 30));
            if (r == 1) on = m_vbr == (k == 0 ? 12 : (k == 1 ? 20 : 30));
            if (r == 2) { static const int c[4] = { 0, 25, 24, 500 }; on = m_vcine == c[k]; }
            if (r == 3) on = m_vflat == k;
            if (r == 4) { static const int v[3] = { 1080, 1440, 720 }; on = m_vres == v[k]; }
            if (r == 5) on = (m_vmic == 0) == (k == 1);
            QRect b(210 + k * 106, y + 4, 98, 36);
            box(p, b, on ? kYellow : kViolet2, kCream, false, 3);
            txt(p, b, Qt::AlignCenter, U(segs[r][k]), 13, true, on ? kInk : kCream);
        }
    }
    QString note = m_vcine == 500 ? U("fixed 1/500 s, Cine A colour; gain rises in dim light")
                 : (m_vcine ? U("fixed 1/50 or 1/48 s, Cine A colour; ND filter cuts bright light")
                 : (m_vflat ? U("Flat look: low contrast for grading")
                 : (m_vres == 1440 ? U("4:3 frame; the preview stays 16:9") : U("colour = the look picked for photos"))));
    txt(p, QRect(424, 52 + 3 * 52 + 2, 208, 44), Qt::AlignLeft | Qt::AlignVCenter | Qt::TextWordWrap, note, 10, false, kDim);
}

// ================================================================ autotest: E:\AN1\dcam_auto.txt (renamed to .done when read)
void DCamWindow::grab(const QString &) {}

void DCamWindow::autoCmd(const QString &) {}

void DCamWindow::autoStep()
{
    if (m_autoWait > 0) { m_autoWait--; return; }
    if (m_autoWait < 0) {                  // waitready: up to 20 s for a live camera and no look switch
        if ((camLive() && !m_switching && !m_looks->busy() && m_cam->state() != CamEngine::Capturing) || ++m_autoWait >= 0) m_autoWait = 0; else return;
    }
    if (m_cam->state() == CamEngine::Capturing || m_af == 1 || m_shootAfterAf) return;   // AF running / shot pending
    if (m_autoPos >= m_auto.size()) { m_autoT->stop(); GLOG("AUTO done"); return; }
    autoCmd(m_auto[m_autoPos++].trimmed());
}
