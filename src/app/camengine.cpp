// GOS Camera - native ECam engine. Pattern proven by AN1Probe / DN1 Bridge on the 808:
// New2L -> (orientation override, use-case hint) -> Reserve -> PowerOn -> PrepareImageCaptureL -> viewfinder -> CaptureImage.
// PrepareImageCaptureL must come BEFORE the viewfinder is started (after it, the 808 answers KErrNotReady).
#include "camengine.h"
#include "glog.h"
#include "wd.h"
#include <QTimer>
#include <QFile>
#include "gosclock.h"
#include <QCoreApplication>
#include <QEventLoop>
#include <QMetaObject>
#include <QStringList>

#include <e32std.h>
#include <e32base.h>
#include <ecam.h>
#include <ecamadvsettings.h>
#include <ecamimageprocessing.h>
#include <ecamusecasehintcustomapi.h>
#include <ecamuiorientationoverridecustomapi.h>
#include <ecamusageorientation.h>
#include <fbs.h>
#include <coemain.h>
#include <w32std.h>

static void waitMs(int ms)
{
    GosClock t; t.start();
    while (t.elapsed() < ms)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
}

// real pixel size from the JPEG SOF marker (requested vs delivered check)
static QSize jpegDims(const uchar *p, int n)
{
    if (n < 4 || p[0] != 0xFF || p[1] != 0xD8) return QSize();
    int i = 2;
    while (i + 9 < n) {
        if (p[i] != 0xFF) { i++; continue; }
        int m = p[i + 1];
        if (m == 0xFF) { i++; continue; }
        if (m == 0xD8 || (m >= 0xD0 && m <= 0xD7) || m == 0x01) { i += 2; continue; }
        int len = (p[i + 2] << 8) | p[i + 3];
        if ((m >= 0xC0 && m <= 0xCF) && m != 0xC4 && m != 0xC8 && m != 0xCC)
            return QSize((p[i + 7] << 8) | p[i + 8], (p[i + 5] << 8) | p[i + 6]);
        if (m == 0xDA) break;
        i += 2 + len;
    }
    return QSize();
}

// exposure time / ISO / bias from the EXIF block of a JPEG (what the camera really did)
static void exifExposure(const uchar *p, int n, int *expUs, int *iso, int *bias100)
{
    *expUs = 0; *iso = 0; *bias100 = 0;
    if (n < 16 || p[0] != 0xFF || p[1] != 0xD8) return;
    int i = 2; const uchar *t = 0; int tl = 0;
    while (i + 10 < n && p[i] == 0xFF) {
        int m = p[i + 1], len = (p[i + 2] << 8) | p[i + 3];
        if (m == 0xE1 && len > 14 && !memcmp(p + i + 4, "Exif\0\0", 6)) { t = p + i + 10; tl = qMin(len - 8, n - i - 10); break; }
        if (m == 0xDA) break;
        i += 2 + len;
    }
    if (!t || tl < 16) return;
    const bool le = t[0] == 'I';
#define R16(o) (le ? (t[o] | (t[(o) + 1] << 8)) : ((t[o] << 8) | t[(o) + 1]))
#define R32(o) (le ? (uint)(t[o] | (t[(o) + 1] << 8) | (t[(o) + 2] << 16) | (t[(o) + 3] << 24)) : (uint)((t[o] << 24) | (t[(o) + 1] << 16) | (t[(o) + 2] << 8) | t[(o) + 3]))
    uint ifd = R32(4), sub = 0;
    if (ifd + 2 > (uint)tl) return;
    int cnt = R16(ifd);
    for (int k = 0; k < cnt && ifd + 2 + k * 12 + 12 <= (uint)tl; k++) { uint e = ifd + 2 + k * 12; if (R16(e) == 0x8769) sub = R32(e + 8); }
    if (!sub || sub + 2 > (uint)tl) return;
    cnt = R16(sub);
    for (int k = 0; k < cnt && sub + 2 + k * 12 + 12 <= (uint)tl; k++) {
        uint e = sub + 2 + k * 12; int tag = R16(e); uint v = R32(e + 8);
        if (tag == 0x8827) *iso = R16(e + 8);
        else if ((tag == 0x829A || tag == 0x9204) && v + 8 <= (uint)tl) {
            double num = (tag == 0x9204) ? (double)(int)R32(v) : (double)R32(v), den = (tag == 0x9204) ? (double)(int)R32(v + 4) : (double)R32(v + 4);
            if (den != 0) { if (tag == 0x829A) *expUs = (int)(num * 1e6 / den + 0.5); else *bias100 = (int)(num * 100.0 / den + (num * den >= 0 ? 0.5 : -0.5)); }
        }
    }
#undef R16
#undef R32
}

class CamEnginePriv : public MCameraObserver2
{
public:
    CamEnginePriv(CamEngine *qq) : q(qq), cam(0), adv(0), ip(0), fmt(CCamera::EFormatExif), uo(0),
        evLogged(0), vfErrLogged(0), vfBadMode(false), gateTimer(0), gated(false), gateStarvedMs(0), gateFrames(0) {}
    CamEngine *q;
    CCamera *cam;
    CCamera::CCameraAdvancedSettings *adv;
    CCamera::CCameraImageProcessing *ip;
    CCamera::TFormat fmt;
    CCamera::CCameraUsageOrientation *uo;
    QString capPath;
    GosClock capClock, fpsClock;
    QTimer *openTimer, *afTimer, *capTimer, *vfTimer;
    int evLogged, vfErrLogged;
    bool vfBadMode;
    // v0.7: native 0.5 s timer above the camera's own active objects. It tells the watchdog that the active
    // scheduler is alive and trips the "viewfinder gate" when viewfinder frames keep coming but Qt's own events
    // (timers, posted events, paint) are not dispatched any more - see README_v7 "The hang".
    CPeriodic *gateTimer;
    bool gated;
    unsigned gateStarvedMs, gateFrames;
    static TInt gateTickS(TAny *self) { static_cast<CamEnginePriv *>(self)->gateTick(); return 1; }
    void gateTick();

    void HandleEvent(const TECAMEvent &e);
    void ViewFinderReady(MCameraBuffer &b, TInt err);
    void ImageBufferReady(MCameraBuffer &b, TInt err);
    void VideoBufferReady(MCameraBuffer &b, TInt) { b.Release(); }

    void orientationOverride();
    void preHint(const QSize &want);
};

// ------------------------------------------------------------------------------------------ observer
void CamEnginePriv::HandleEvent(const TECAMEvent &e)
{
    TUid u = e.iEventType;
    WD(u == KUidECamEventCameraSettingsOptimalFocus ? "ECam event OptimalFocus" : (u == KUidECamEventReserveComplete ? "ECam event ReserveComplete"
       : (u == KUidECamEventPowerOnComplete ? "ECam event PowerOnComplete" : "ECam event (other)")));
    if (u == KUidECamEventReserveComplete) {
        GLOG("ECAM ReserveComplete " + errName(e.iErrorCode));
        if (e.iErrorCode != KErrNone) {      // never tear the camera down inside its own callback
            q->m_failWhat = "reserve"; q->m_failErr = e.iErrorCode;
            QMetaObject::invokeMethod(q, "onAsyncFail", Qt::QueuedConnection); return; }
        if (cam) cam->PowerOn();
    } else if (u == KUidECamEventPowerOnComplete) {
        GLOG("ECAM PowerOnComplete " + errName(e.iErrorCode));
        if (e.iErrorCode != KErrNone) {
            q->m_failWhat = "poweron"; q->m_failErr = e.iErrorCode;
            QMetaObject::invokeMethod(q, "onAsyncFail", Qt::QueuedConnection); return; }
        QMetaObject::invokeMethod(q, "onPowered", Qt::QueuedConnection);
    } else if (u == KUidECamEventCameraNoLongerReserved) {
        GLOG("ECAM CameraNoLongerReserved " + errName(e.iErrorCode));
        QMetaObject::invokeMethod(q, "onLost", Qt::QueuedConnection);
    } else if (u == KUidECamEventCameraSettingsOptimalFocus) {
        GLOG("ECAM OptimalFocus " + errName(e.iErrorCode));
        if (q->m_afPending) {
            q->m_afPending = false;
            afTimer->stop();
            emit q->afDone(e.iErrorCode == KErrNone);
        }
    } else {
        if (evLogged < 400) { evLogged++; GLOG(QString("ECAM event 0x%1 err %2").arg((uint)u.iUid, 0, 16).arg(e.iErrorCode)); }
    }
}

void CamEnginePriv::ViewFinderReady(MCameraBuffer &b, TInt err)
{
    if (err != KErrNone) {
        if (vfErrLogged < 10) { vfErrLogged++; GLOG("VF frame error " + errName(err)); }
        b.Release();
        return;
    }
    CFbsBitmap *bmp = 0;
    WDHOT("VF frame: BitmapL/copy/Release");
    wdVfFrame();
    TRAPD(e1, bmp = &b.BitmapL(0));
    if (e1 == KErrNone && bmp) {
        TSize sz = bmp->SizeInPixels();
        TDisplayMode dm = bmp->DisplayMode();
        QImage::Format f = QImage::Format_Invalid;
        if (dm == EColor16MU || dm == EColor16MA || dm == EColor16MAP) f = QImage::Format_RGB32;
        else if (dm == EColor64K) f = QImage::Format_RGB16;
        if (f == QImage::Format_Invalid) {
            if (!vfBadMode) { vfBadMode = true; GLOG(QString("VF unsupported display mode %1").arg((int)dm)); }
        } else {
            if (q->m_frame.width() != sz.iWidth || q->m_frame.height() != sz.iHeight || q->m_frame.format() != f) {
                q->m_frame = QImage(sz.iWidth, sz.iHeight, f);
                GLOG(QString("VF first frame %1x%2 displaymode %3").arg(sz.iWidth).arg(sz.iHeight).arg((int)dm));
            }
            int stride = CFbsBitmap::ScanLineLength(sz.iWidth, dm);
            int rowBytes = qMin(stride, q->m_frame.bytesPerLine());
            bmp->BeginDataAccess();
            const uchar *src = (const uchar *)bmp->DataAddress();
            if (src) {
                for (int y = 0; y < sz.iHeight; y++)
                    memcpy(q->m_frame.scanLine(y), src + y * stride, rowBytes);
            }
            bmp->EndDataAccess(ETrue);
            q->m_frames++;
            if (q->m_frames == 1) fpsClock.start();
            if (q->m_frames == 30 || (q->m_frames % 600) == 0) {
                qint64 ms = fpsClock.elapsed();
                GLOG(QString("VF frames=%1 avg fps=%2").arg(q->m_frames).arg(ms > 0 ? (q->m_frames - 1) * 1000.0 / ms : 0.0, 0, 'f', 1));
            }
        }
    } else if (vfErrLogged < 10) { vfErrLogged++; GLOG("VF BitmapL " + errName(e1)); }
    b.Release();
    WDHOT("VF frame: -> window onFrame");
    emit q->frameReady();
    WDHOT("VF frame: returned to the scheduler");
}

// Runs from its own high-priority active object every 0.5 s (never inside a camera callback).
void CamEnginePriv::gateTick()
{
    wdNativeTick();
    if (!cam || !q->optVfGate || gated || q->m_state != CamEngine::Ready) return;
    const unsigned starved = wdMsSinceQtTick(), frames = wdVfFramesSinceQtTick();
    if (starved < 1500 || frames < 6) return;
    if (!cam->ViewFinderActive()) return;
    WD("VF gate: StopViewFinder (Qt loop starved)");
    cam->StopViewFinder();
    gated = true; gateStarvedMs = starved; gateFrames = frames;
    q->m_gateTrips++;
    wdGateTrip();
    QMetaObject::invokeMethod(q, "onVfGate", Qt::QueuedConnection);      // delivered as soon as Qt's loop turns again
    WD("VF gate: viewfinder stopped");
}

void CamEnginePriv::ImageBufferReady(MCameraBuffer &b, TInt err)
{
    WD("ImageBufferReady: file write");
    capTimer->stop();
    int bytes = 0;
    int rc = err;
    if (err == KErrNone) {
        TDesC8 *dsc = 0;
        TRAPD(e1, dsc = b.DataL(0));
        if (e1 == KErrNone && dsc && dsc->Length() > 0) {
            q->m_delivered = jpegDims(dsc->Ptr(), dsc->Length());
            exifExposure(dsc->Ptr(), dsc->Length(), &q->lastExpUs, &q->lastIso, &q->lastBias);
            if (q->m_hasNextEv) {           // HDR series: next exposure starts settling while this file is written
                q->m_hasNextEv = false;
                q->setEv(q->m_nextEv);
            }
            QFile f(capPath);
            if (f.open(QIODevice::WriteOnly)) {
                qint64 w = f.write(reinterpret_cast<const char *>(dsc->Ptr()), dsc->Length());
                f.close();
                bytes = (int)w;
                if (w != dsc->Length()) rc = KErrDiskFull;
            } else rc = KErrAccessDenied;
        } else rc = e1 ? e1 : KErrGeneral;
    }
    b.Release();
    q->m_hasNextEv = false;
    int ms = (int)capClock.elapsed();
    GLOG(QString("CAPTURE done err=%1 bytes=%2 ms=%3 requested=%4x%5 delivered=%6x%7 %8 -> %9").arg(errName(rc)).arg(bytes).arg(ms)
         .arg(q->m_capSize.width()).arg(q->m_capSize.height()).arg(q->m_delivered.width()).arg(q->m_delivered.height())
         .arg(q->m_delivered == q->m_capSize ? "MATCH" : "MISMATCH").arg(capPath)
         + QString(" exif t=%1us iso=%2 bias=%3").arg(q->lastExpUs).arg(q->lastIso).arg(q->lastBias));
    if (q->m_state == CamEngine::Capturing) q->setState(CamEngine::Ready);
    QMetaObject::invokeMethod(q, "afterCapture", Qt::QueuedConnection);
    WD("ImageBufferReady: -> window onCaptured");
    emit q->captured(capPath, bytes, rc, ms);
    WD("ImageBufferReady: returned to the scheduler");
}

// stock cxengine forces the landscape CamSpecs before Reserve; portrait CamSpecs lack the full-sensor sizes
void CamEnginePriv::orientationOverride()
{
    CCoeEnv *env = CCoeEnv::Static();
    if (!env) { GLOG("ORIENT no CCoeEnv"); return; }
    CWsScreenDevice *sd = env->ScreenDevice();
    int n = sd->NumScreenModes(), cur = sd->CurrentScreenMode(), land = -1, wide = -1;
    for (int i = 0; i < n; i++) {
        TPixelsAndRotation pr;
        sd->GetScreenModeSizeAndRotation(i, pr);
        GLOG(QString("ORIENT mode %1 %2x%3 rot=%4%5").arg(i).arg(pr.iPixelSize.iWidth).arg(pr.iPixelSize.iHeight)
             .arg((int)pr.iRotation).arg(i == cur ? " (current)" : ""));
        if (land < 0 && pr.iRotation == CFbsBitGc::EGraphicsOrientationRotated90) land = i;
        if (wide < 0 && pr.iPixelSize.iWidth > pr.iPixelSize.iHeight) wide = i;
    }
    if (land < 0) land = wide;
    if (q->optOrientMode >= 0) land = q->optOrientMode;
    MCameraUIOrientationOverride *o =
        static_cast<MCameraUIOrientationOverride *>(cam->CustomInterface(KCameraUIOrientationOverrideUid));
    if (!o) { GLOG("ORIENT override interface 0x2001E2AE absent"); return; }
    if (land < 0) { GLOG("ORIENT no landscape screen mode found"); return; }
    TRAPD(e, o->SetOrientationModeL(land));
    GLOG(QString("ORIENT SetOrientationModeL(%1) -> %2").arg(land).arg(errName(e)));
}

void CamEnginePriv::preHint(const QSize &want)
{
    TCameraInfo ci; cam->CameraInfo(ci);
    CCamera::TFormat f = (ci.iImageFormatsSupported & CCamera::EFormatExif) ? CCamera::EFormatExif : CCamera::EFormatJpeg;
    if (q->optFormat) f = (CCamera::TFormat)q->optFormat;
    QStringList l; int idx = -1; qint64 best = 0;
    for (int i = 0; i < ci.iNumImageSizesSupported && i < 64; i++) {
        TSize s(0, 0); cam->EnumerateCaptureSizes(s, i, f);
        if (s.iWidth <= 0) continue;
        l << QString("%1:%2x%3").arg(i).arg(s.iWidth).arg(s.iHeight);
        if (want.isValid() && s.iWidth == want.width() && s.iHeight == want.height()) { idx = i; best = Q_INT64_C(1) << 60; }
        else if ((qint64)s.iWidth * s.iHeight > best) { best = (qint64)s.iWidth * s.iHeight; idx = i; }
    }
    GLOG(QString("PRE-RESERVE sizes n=%1: %2").arg(ci.iNumImageSizesSupported).arg(l.join(" ")));
    if (!q->optUseCaseHint) return;
    MCameraUseCaseHint *h = static_cast<MCameraUseCaseHint *>(cam->CustomInterface(KCameraUseCaseHintUid));
    if (!h) { GLOG("HINT interface 0x2002EA1A absent"); return; }
    if (q->optSizeIdx >= 0) idx = q->optSizeIdx;
    if (q->optHintIdx >= 0) idx = q->optHintIdx;
    if (idx < 0) { GLOG("HINT skipped (no size enumerated before reserve)"); return; }
    TRAPD(e, h->HintStillCaptureL(f, idx));
    GLOG(QString("HINT HintStillCaptureL(fmt 0x%1, idx %2) -> %3").arg((uint)f, 0, 16).arg(idx).arg(errName(e)));
}

// ------------------------------------------------------------------------------------------ engine
CamEngine::CamEngine(QObject *parent) : QObject(parent),
    optOrientOverride(true), optUseCaseHint(true), vfRequest(480, 360),
    optOrientMode(-1), optUsageOrient(false), optAutoRot(-1), optPriority(0), optCamIndex(0), optHintIdx(-1),
    optFormat(0), optSizeIdx(-1), optVf(true), optPrepareAfterVf(false), optBurst(0),
    d(new CamEnginePriv(this)), m_state(Closed),
    m_flashModes(0), m_wbModes(0), m_sceneModes(0), m_focusRanges(0), m_maxZoom(0),
    m_iso(0), m_ev(0), m_wb(0), m_flash(0), m_scene(0), m_focusRange(0), m_zoom(0), m_jpegq(95),
    m_sharp(0), m_contrast(0), m_sat(0), m_afLight(-1),
    m_frames(0), m_afPending(false), m_openSerial(0), m_nextEv(0), m_hasNextEv(false)
{
    optVfGate = true; m_vfPaused = false; m_gateTrips = 0; m_gateRun = 0;
    optDirect = false; directWindow = 0; m_vfDirect = false;
    m_evClock.start();
    m_focusModes = 0; m_afLightSup = -1; lastExpUs = lastIso = lastBias = 0;
    d->openTimer = new QTimer(this); d->openTimer->setSingleShot(true);
    d->afTimer = new QTimer(this);   d->afTimer->setSingleShot(true);
    d->capTimer = new QTimer(this);  d->capTimer->setSingleShot(true);
    connect(d->openTimer, SIGNAL(timeout()), this, SLOT(onOpenTimeout()));
    connect(d->afTimer, SIGNAL(timeout()), this, SLOT(onAfTimeout()));
    connect(d->capTimer, SIGNAL(timeout()), this, SLOT(onCaptureTimeout()));
    d->vfTimer = new QTimer(this); d->vfTimer->setInterval(3000);
    connect(d->vfTimer, SIGNAL(timeout()), this, SLOT(onVfWatch()));
    m_vfLastFrames = 0; m_vfRestarts = 0;
    TRAPD(eg, d->gateTimer = CPeriodic::NewL(CActive::EPriorityHigh + 40));
    if (eg == KErrNone && d->gateTimer) d->gateTimer->Start(500000, 500000, TCallBack(CamEnginePriv::gateTickS, d));
    else { d->gateTimer = 0; GLOG("VF gate timer NewL " + errName(eg)); }
}

// viewfinder watchdog: Ready but no new frame for 3 s -> restart the viewfinder (at most 5 times in a row)
void CamEngine::onVfWatch()
{
    WD("onVfWatch");
    if (!d->cam || m_state != Ready || !optVf || m_vfPaused || d->gated) return;
    if (m_vfDirect) return;                 // direct viewfinder: the frames never come through us
    if (m_frames != m_vfLastFrames) { m_vfLastFrames = m_frames; m_vfRestarts = 0; return; }
    if (m_vfRestarts >= 5) return;
    m_vfRestarts++;
    GLOG(QString("VF watchdog: no frames for 3 s (total %1) - checking the viewfinder").arg(m_frames));
    WD("VF watchdog ViewFinderActive/StopViewFinder");
    GLOG(QString("VF watchdog: no frames for 3 s (total %1, active=%2) - restart %3/5").arg(m_frames).arg((int)d->cam->ViewFinderActive()).arg(m_vfRestarts));
    if (d->cam->ViewFinderActive()) d->cam->StopViewFinder();
    startVf();
}

// ---- v0.7 viewfinder gate / pause
// Queued by gateTick(): Qt's loop is turning again because the viewfinder is off. Leave it off for a moment (longer
// after every trip in a row), then start it again.
void CamEngine::onVfGate()
{
    WD("onVfGate");
    m_gateRun = (m_gateClock.isValid() && m_gateClock.elapsed() < 15000) ? m_gateRun + 1 : 1;
    m_gateClock.start();
    int off = qMin(5000, 500 << qMin(m_gateRun - 1, 4));
    GLOG(QString("VF GATE trip %1 (run %2): Qt event loop got no turn for %3 ms while %4 viewfinder frames arrived - viewfinder stopped, back in %5 ms")
         .arg(m_gateTrips).arg(m_gateRun).arg(d->gateStarvedMs).arg(d->gateFrames).arg(off));
    QTimer::singleShot(off, this, SLOT(onVfGateRestart()));
}

void CamEngine::onVfGateRestart()
{
    WD("onVfGateRestart");
    d->gated = false;
    if (!d->cam || m_state != Ready || !optVf || m_vfPaused) return;
    m_vfLastFrames = m_frames; m_vfRestarts = 0;
    startVf();
}

// the window pauses the viewfinder while a merge runs and nobody uses the camera (capture, AF and settings still work)
void CamEngine::setVfPaused(bool on)
{
    if (m_vfPaused == on) return;
    m_vfPaused = on;
    if (!d->cam || !optVf) return;
    if (on) {
        WD("setVfPaused: StopViewFinder");
        if (d->cam->ViewFinderActive()) d->cam->StopViewFinder();
        GLOG(QString("VF paused (frames so far %1)").arg(m_frames));
    } else if (m_state == Ready && !d->gated) {
        m_vfLastFrames = m_frames; m_vfRestarts = 0;
        bool ok = startVf();
        GLOG(QString("VF resumed -> %1").arg(ok));
    }
    WD("setVfPaused done");
}

CamEngine::~CamEngine()
{
    if (d->gateTimer) { d->gateTimer->Cancel(); delete d->gateTimer; d->gateTimer = 0; }
    teardown();
    delete d;
}

void CamEngine::setState(State s)
{
    if (m_state == s) return;
    m_state = s;
    static const char *names[] = { "Closed", "Opening", "Ready", "Capturing", "Failed" };
    GLOG(QString("STATE %1").arg(names[s]));
    emit stateChanged((int)s);
}

void CamEngine::fail(const QString &what, int err)
{
    m_lastError = what + " " + errName(err);
    GLOG("FAIL " + m_lastError);
    teardown();
    setState(Failed);
}

void CamEngine::teardown()
{
    d->openTimer->stop(); d->afTimer->stop(); d->capTimer->stop(); d->vfTimer->stop();
    m_afPending = false;
    m_hasNextEv = false;
    m_vfPaused = false; d->gated = false;
    WD("teardown: cancel/stop/PowerOff/Release/delete");
    if (d->cam) {
        if (m_state == Capturing) d->cam->CancelCaptureImage();
        if (d->cam->ViewFinderActive()) d->cam->StopViewFinder();
    }
    m_vfDirect = false;
    delete d->uo;  d->uo = 0;
    delete d->ip;  d->ip = 0;
    delete d->adv; d->adv = 0;
    if (d->cam) {
        d->cam->PowerOff();
        d->cam->Release();
        delete d->cam; d->cam = 0;
        GLOG("camera released");
    }
    WD("teardown done");
}

void CamEngine::close()
{
    teardown();
    setState(Closed);
}

void CamEngine::open(const QSize &wantSize)
{
    if (d->cam) teardown();
    m_want = wantSize;
    m_frames = 0; d->vfErrLogged = 0; d->vfBadMode = false;
    m_openSerial++;
    m_state = Closed;
    setState(Opening);
    m_delivered = QSize();
    GLOG(QString("OPEN want=%1x%2 cam=%3 priority=%4 orient=%5 orientmode=%6 usageorient=%7 autorot=%8 hint=%9")
         .arg(wantSize.width()).arg(wantSize.height()).arg(optCamIndex).arg(optPriority).arg(optOrientOverride)
         .arg(optOrientMode).arg(optUsageOrient).arg(optAutoRot).arg(optUseCaseHint));
    GLOG(QString("OPEN hintidx=%1 format=0x%2 sizeidx=%3 vf=%4 prepareaftervf=%5 burst=%6")
         .arg(optHintIdx).arg(optFormat, 0, 16).arg(optSizeIdx).arg(optVf).arg(optPrepareAfterVf).arg(optBurst));
    WD("open: CCamera::New2L");
    TRAPD(e, d->cam = CCamera::New2L(*d, optCamIndex, optPriority));
    if (e != KErrNone || !d->cam) { d->cam = 0; fail("New2L", e ? e : KErrGeneral); return; }
    if (optUsageOrient || optAutoRot >= 0) {
        TRAPD(eu, d->uo = CCamera::CCameraUsageOrientation::NewL(*d->cam));
        if (eu != KErrNone || !d->uo) { d->uo = 0; GLOG("USAGEORIENT NewL " + errName(eu)); }
        else {
            GLOG(QString("USAGEORIENT supported=0x%1 current=0x%2 autoRotSupported=%3").arg((uint)d->uo->SupportedCameraUsageOrientations(), 0, 16)
                 .arg((uint)d->uo->CameraUsageOrientation(), 0, 16).arg((int)d->uo->IsAutomaticStillRotationSupported()));
            if (optUsageOrient) {
                d->uo->SetCameraUsageOrientation(CCamera::CCameraUsageOrientation::EOrientationLandscape);
                GLOG("USAGEORIENT SetCameraUsageOrientation(Landscape) called");
            }
        }
    }
    if (optOrientOverride) d->orientationOverride();
    d->preHint(wantSize);
    d->openTimer->start(20000);
    WD("open: Reserve");
    d->cam->Reserve();
    WD("open: Reserve issued");
}

void CamEngine::onAsyncFail()
{
    if (m_state == Opening) fail(m_failWhat, m_failErr);
}

void CamEngine::onOpenTimeout()
{
    if (m_state == Opening) fail("open timeout", KErrTimedOut);
}

void CamEngine::onLost()
{
    if (m_state == Closed) return;
    m_lastError = "camera taken by another app";
    teardown();
    setState(Failed);
}

void CamEngine::onPowered()
{
    WD("onPowered: info/sizes/settings");
    if (!d->cam || m_state != Opening) return;
    int serial = m_openSerial;
    CCamera *cam = d->cam;
    TCameraInfo ci; cam->CameraInfo(ci);
    d->fmt = (ci.iImageFormatsSupported & CCamera::EFormatExif) ? CCamera::EFormatExif : CCamera::EFormatJpeg;
    if (optFormat) d->fmt = (CCamera::TFormat)optFormat;
    if (d->uo) GLOG(QString("USAGEORIENT after power-on: current=0x%1").arg((uint)d->uo->CameraUsageOrientation(), 0, 16));
    m_flashModes = (unsigned)ci.iFlashModesSupported;
    m_wbModes = (unsigned)ci.iWhiteBalanceModesSupported;
    m_sceneModes = (unsigned)ci.iExposureModesSupported;
    m_maxZoom = ci.iMaxDigitalZoom;
    GLOG(QString("INFO sizes=%1 formats=0x%2 options=0x%3 flash=0x%4 wb=0x%5 exposure=0x%6 maxDigitalZoom=%7")
         .arg(ci.iNumImageSizesSupported).arg((uint)ci.iImageFormatsSupported, 0, 16).arg((uint)ci.iOptionsSupported, 0, 16)
         .arg(m_flashModes, 0, 16).arg(m_wbModes, 0, 16).arg(m_sceneModes, 0, 16).arg(m_maxZoom));

    m_sizes.clear(); m_sizeIdx.clear();
    QStringList l;
    for (int i = 0; i < ci.iNumImageSizesSupported && i < 64; i++) {
        TSize s(0, 0); cam->EnumerateCaptureSizes(s, i, d->fmt);
        if (s.iWidth <= 0 || s.iHeight <= 0) continue;
        m_sizes << QSize(s.iWidth, s.iHeight); m_sizeIdx << i;
        l << QString("%1:%2x%3").arg(i).arg(s.iWidth).arg(s.iHeight);
    }
    GLOG("SIZES " + l.join(" "));
    if (m_sizes.isEmpty()) { fail("no capture sizes", KErrNotSupported); return; }

    // advanced settings + image processing (both optional)
    TRAPD(ea, d->adv = CCamera::CCameraAdvancedSettings::NewL(*cam));
    if (ea != KErrNone) { d->adv = 0; GLOG("AdvancedSettings NewL " + errName(ea)); }
    TRAPD(ei, d->ip = CCamera::CCameraImageProcessing::NewL(*cam));
    if (ei != KErrNone) { d->ip = 0; GLOG("ImageProcessing NewL " + errName(ei)); }
    m_isoRates.clear(); m_evSteps.clear(); m_focusRanges = 0;
    if (d->adv) {
        RArray<TInt> a;
        TRAPD(e1, d->adv->GetSupportedIsoRatesL(a));
        if (e1 == KErrNone) for (TInt i = 0; i < a.Count(); i++) m_isoRates << a[i];
        a.Reset();
        TValueInfo vi = ENotActive;
        TRAPD(e2, d->adv->GetExposureCompensationStepsL(a, vi));
        if (e2 == KErrNone) for (TInt i = 0; i < a.Count(); i++) m_evSteps << a[i];
        a.Close();
        m_focusRanges = (unsigned)d->adv->SupportedFocusRanges();
        if (d->adv->SupportedFocusModes() & CCamera::CCameraAdvancedSettings::EFocusModeAuto)
            d->adv->SetFocusMode(CCamera::CCameraAdvancedSettings::EFocusModeAuto);
        m_focusModes = d->adv->SupportedFocusModes();
        { TInt sup = 0; TRAPD(es, d->adv->GetSupportedAFAssistantLightL(sup)); m_afLightSup = es == KErrNone ? sup : -1;
          GLOG(QString("ADV focusModes=0x%1 SupportedAFAssistantLight=0x%2 (%3) current=%4").arg(m_focusModes, 0, 16).arg((uint)sup, 0, 16).arg(errName(es)).arg(afLightReadback())); }
        GLOG(QString("ADV iso=%1 (%2) evSteps=%3 (%4) focusRanges=0x%5 afTypes=0x%6 flashAdv=0x%7")
             .arg(m_isoRates.size()).arg(errName(e1)).arg(m_evSteps.size()).arg(errName(e2))
             .arg(m_focusRanges, 0, 16).arg((uint)d->adv->SupportedAutoFocusTypes(), 0, 16)
             .arg((uint)d->adv->SupportedFlashModes(), 0, 16));
    }

    // choose the size: exact match, else the largest
    int pick = -1; qint64 best = 0;
    for (int i = 0; i < m_sizes.size(); i++) {
        if (m_want.isValid() && m_sizes[i] == m_want) { pick = i; break; }
        qint64 a = (qint64)m_sizes[i].width() * m_sizes[i].height();
        if (a > best) { best = a; pick = i; }
    }

    applyAll();
    if (d->uo && optAutoRot >= 0) {
        TRAPD(er, d->uo->SetAutomaticStillRotationL(optAutoRot ? ETrue : EFalse));
        GLOG(QString("SetAutomaticStillRotationL(%1) -> %2").arg(optAutoRot).arg(errName(er)));
    }
    if (optBurst > 0 && d->adv) {
        d->adv->SetDriveMode(CCamera::CCameraAdvancedSettings::EDriveModeBurst);
        d->adv->SetBurstImages(optBurst);
        GLOG(QString("DRIVE burst n=%1 (readback mode 0x%2 n %3)").arg(optBurst).arg((uint)d->adv->DriveMode(), 0, 16).arg(d->adv->BurstImages()));
    }
    if (optSizeIdx >= 0) {          // forced raw index: make it a list entry even if it enumerated as 0x0
        int at = m_sizeIdx.indexOf(optSizeIdx);
        if (at < 0) { TSize s(0, 0); cam->EnumerateCaptureSizes(s, optSizeIdx, d->fmt); m_sizes << QSize(s.iWidth, s.iHeight); m_sizeIdx << optSizeIdx; at = m_sizes.size() - 1; }
        pick = at;
        GLOG(QString("forced sizeidx %1 -> %2x%3").arg(optSizeIdx).arg(m_sizes[at].width()).arg(m_sizes[at].height()));
    }
    if (optPrepareAfterVf && optVf) startVf();

    // prepare (before the viewfinder). On failure walk down to smaller sizes.
    QList<int> order; order << pick;
    for (int i = 0; i < m_sizes.size(); i++) if (i != pick) order << i;
    TInt pe = KErrGeneral; int used = -1;
    for (int k = 0; k < order.size() && k < 4 && used < 0; k++) {
        int i = order[k];
        for (int tries = 0; tries < 5; tries++) {
            WD("onPowered: PrepareImageCaptureL");
            TRAP(pe, cam->PrepareImageCaptureL(d->fmt, m_sizeIdx[i]));
            WD("onPowered: PrepareImageCaptureL returned");
            GLOG(QString("PREPARE %1x%2 idx %3 try %4 -> %5").arg(m_sizes[i].width()).arg(m_sizes[i].height())
                 .arg(m_sizeIdx[i]).arg(tries).arg(errName(pe)));
            if (pe != KErrNotReady && pe != KErrInUse) break;
            waitMs(500);
            if (serial != m_openSerial || !d->cam || m_state != Opening) return;   // closed/reopened while waiting
        }
        if (pe == KErrNone) used = i;
    }
    if (used < 0) { fail("prepare", pe); return; }
    m_capSize = m_sizes[used];
    TRAP_IGNORE(cam->SetJpegQuality(m_jpegq));
    GLOG(QString("JPEG quality set %1 -> %2").arg(m_jpegq).arg(cam->JpegQuality()));

    if (optVf) { startVf(); m_vfLastFrames = 0; m_vfRestarts = 0; d->vfTimer->start(); }
    d->openTimer->stop();
    WD("onPowered: -> Ready");
    setState(Ready);
    WD("onPowered done");
}

bool CamEngine::startVf()
{
    if (!d->cam) return false;
    if (d->cam->ViewFinderActive()) return true;
    // match the viewfinder aspect to the capture aspect
    int w = vfRequest.width(), h = vfRequest.height();
    if (m_capSize.isValid()) {
        int hh = w * m_capSize.height() / m_capSize.width();
        if (hh <= h) h = hh; else w = h * m_capSize.width() / m_capSize.height();
    }
    TSize s(w & ~1, h & ~1);
    if (optDirect && directWindow && directRect.isValid()) {
        // ΔCam: the viewfinder goes straight to the display (ECam + GCE surface behind our translucent window): no frame
        // copies, no Qt repaint per frame. The rect keeps the capture aspect inside directRect.
        CCoeEnv *env = CCoeEnv::Static();
        QRect r = directRect;
        if (m_capSize.isValid()) {
            int rw = r.width(), rh = rw * m_capSize.height() / m_capSize.width();
            if (rh > r.height()) { rh = r.height(); rw = rh * m_capSize.width() / m_capSize.height(); }
            r = QRect(r.left() + (r.width() - rw) / 2, r.top() + (r.height() - rh) / 2, rw, rh);
        }
        TRect tr(r.left(), r.top(), r.left() + r.width(), r.top() + r.height());
        WD("StartViewFinderDirectL");
        TRAPD(ed, d->cam->StartViewFinderDirectL(env->WsSession(), *env->ScreenDevice(), *(RWindowBase *)directWindow, tr));
        WD("StartViewFinderDirectL returned");
        GLOG(QString("VF start DIRECT rect %1,%2 %3x%4 -> %5 (screen rect back %6,%7 %8x%9)").arg(r.left()).arg(r.top()).arg(r.width()).arg(r.height())
             .arg(errName(ed)).arg(tr.iTl.iX).arg(tr.iTl.iY).arg(tr.Width()).arg(tr.Height()));
        if (ed == KErrNone) { m_vfDirect = true; m_directShown = QRect(tr.iTl.iX, tr.iTl.iY, tr.Width(), tr.Height()); return true; }
        GLOG("VF direct refused - falling back to bitmaps for this run");
        optDirect = false;
    }
    m_vfDirect = false;
    WD("StartViewFinderBitmapsL");
    TRAPD(e, d->cam->StartViewFinderBitmapsL(s));
    WD("StartViewFinderBitmapsL returned");
    GLOG(QString("VF start bitmaps req %1x%2 -> %3x%4 : %5").arg(w).arg(h).arg(s.iWidth).arg(s.iHeight).arg(errName(e)));
    return e == KErrNone;
}

void CamEngine::afterCapture()
{
    if (!d->cam || m_state != Ready) return;
    WD("afterCapture: ViewFinderActive");
    if (optVf && !m_vfPaused && !d->gated && !d->cam->ViewFinderActive()) {
        GLOG("VF inactive after capture - restarting");
        if (!startVf()) {
            waitMs(300);
            if (d->cam && m_state == Ready) startVf();
        }
    }
    WD("afterCapture done");
}

// ------------------------------------------------------------------------------------------ settings
void CamEngine::applyAll()
{
    setFlash(m_flash); setWb(m_wb); setScene(m_scene); setIso(m_iso); setEv(m_ev);
    setFocusRange(m_focusRange); setZoom(m_zoom); setImageAdjust(m_sharp, m_contrast, m_sat);
    if (m_afLight >= 0) setAfLight(m_afLight);
}

void CamEngine::setIso(int iso)
{
    m_iso = iso;
    if (!d->cam || !d->adv) return;
    TInt e = KErrNone;
    WD("SetISORateL");
    if (iso > 0) { TRAP(e, d->adv->SetISORateL(CCamera::CCameraAdvancedSettings::EISOManual, iso)); }
    else { TRAP(e, d->adv->SetISORateL(CCamera::CCameraAdvancedSettings::EISOAutoUnPrioritised, 0)); }
    GLOG(QString("SET iso %1 -> %2").arg(iso).arg(errName(e)));
}

void CamEngine::setEv(int step)
{
    m_ev = step;
    if (!d->cam || !d->adv) return;
    WD("SetExposureCompensationStep");
    d->adv->SetExposureCompensationStep(step);
    WD("after SetExposureCompensationStep");
    m_evClock.restart();
    GLOG(QString("SET ev %1 (readback %2)").arg(step).arg(d->adv->ExposureCompensationStep()));
}

int CamEngine::msSinceEv() const
{
    return (int)m_evClock.elapsed();
}

void CamEngine::setWb(int wb)
{
    m_wb = wb;
    if (!d->cam) return;
    WD("SetWhiteBalanceL");
    TRAPD(e, d->cam->SetWhiteBalanceL((CCamera::TWhiteBalance)wb));
    GLOG(QString("SET wb 0x%1 -> %2 (readback 0x%3)").arg(wb, 0, 16).arg(errName(e)).arg((uint)d->cam->WhiteBalance(), 0, 16));
}

void CamEngine::setFlash(int flash)
{
    m_flash = flash;
    if (!d->cam) return;
    WD("SetFlashL");
    TRAPD(e, d->cam->SetFlashL((CCamera::TFlash)flash));
    GLOG(QString("SET flash 0x%1 -> %2 (readback 0x%3)").arg(flash, 0, 16).arg(errName(e)).arg((uint)d->cam->Flash(), 0, 16));
}

void CamEngine::setScene(int scene)
{
    m_scene = scene;
    if (!d->cam) return;
    WD("SetExposureL");
    TRAPD(e, d->cam->SetExposureL((CCamera::TExposure)scene));
    GLOG(QString("SET scene 0x%1 -> %2 (readback 0x%3)").arg(scene, 0, 16).arg(errName(e)).arg((uint)d->cam->Exposure(), 0, 16));
}

void CamEngine::setFocusRange(int range)
{
    m_focusRange = range;
    if (!d->cam || !d->adv) return;
    WD("SetFocusRange");
    d->adv->SetFocusRange((CCamera::CCameraAdvancedSettings::TFocusRange)range);
    GLOG(QString("SET focusRange 0x%1").arg(range, 0, 16));
}

void CamEngine::setZoom(int z)
{
    if (z < 0) z = 0;
    if (m_maxZoom > 0 && z > m_maxZoom) z = m_maxZoom;
    m_zoom = z;
    if (!d->cam) return;
    WD("SetDigitalZoomFactorL");
    TRAPD(e, d->cam->SetDigitalZoomFactorL(z));
    if (e != KErrNone) GLOG(QString("SET zoom %1 -> %2").arg(z).arg(errName(e)));
}

void CamEngine::setJpegQuality(int qv)
{
    m_jpegq = qv;
    if (!d->cam || (m_state != Ready)) return;
    TRAP_IGNORE(d->cam->SetJpegQuality(qv));
    GLOG(QString("SET jpegq %1 (readback %2)").arg(qv).arg(d->cam->JpegQuality()));
}

void CamEngine::setImageAdjust(int sharp, int contrast, int saturation)
{
    m_sharp = sharp; m_contrast = contrast; m_sat = saturation;
    if (!d->cam || !d->ip) return;
    WD("SetTransformationValue x3");
    d->ip->SetTransformationValue(KUidECamEventImageProcessingAdjustSharpness, sharp);
    d->ip->SetTransformationValue(KUidECamEventImageProcessingAdjustContrast, contrast);
    d->ip->SetTransformationValue(KUidECamEventImageProcessingAdjustSaturation, saturation);
    GLOG(QString("SET imageAdjust sharp=%1 contrast=%2 sat=%3").arg(sharp).arg(contrast).arg(saturation));
}

void CamEngine::setAfLight(int mode)
{
    m_afLight = mode;
    if (!d->cam || !d->adv || mode < 0) return;
    WD("SetAFAssistantLightL");
    TRAPD(e, d->adv->SetAFAssistantLightL((CCamera::CCameraAdvancedSettings::TAFAssistantLight)mode));
    GLOG(QString("SET afLight %1 -> %2 (readback %3)").arg(mode).arg(errName(e)).arg(afLightReadback()));
}

// ------------------------------------------------------------------------------------------ AF / capture
void CamEngine::startAf()
{
    if (!d->cam || !d->adv || m_state != Ready) { emit afDone(false); return; }
    m_afPending = true;
    d->afTimer->start(4000);
    WD("SetAutoFocusType(Single)");
    d->adv->SetAutoFocusType(CCamera::CCameraAdvancedSettings::EAutoFocusTypeSingle);
    WD("after SetAutoFocusType(Single)");
    GLOG("AF start");
}

void CamEngine::cancelAf()
{
    if (!d->cam || !d->adv) return;
    m_afPending = false;
    d->afTimer->stop();
    WD("SetAutoFocusType(Off)");
    if (m_state == Ready) d->adv->SetAutoFocusType(CCamera::CCameraAdvancedSettings::EAutoFocusTypeOff);
    WD("after SetAutoFocusType(Off)");
}

void CamEngine::onAfTimeout()
{
    WD("onAfTimeout");
    if (!m_afPending) return;
    m_afPending = false;
    GLOG("AF timeout (no OptimalFocus event in 4 s)");
    emit afDone(false);
}

bool CamEngine::capture(const QString &path)
{
    if (!d->cam || m_state != Ready) return false;
    d->capPath = path;
    d->capClock.start();
    setState(Capturing);
    d->capTimer->start(45000);
    GLOG(QString("CAPTURE start %1x%2 -> %3").arg(m_capSize.width()).arg(m_capSize.height()).arg(path));
    WD("CaptureImage");
    d->cam->CaptureImage();
    WD("after CaptureImage");
    return true;
}

void CamEngine::onCaptureTimeout()
{
    WD("onCaptureTimeout");
    if (m_state != Capturing || !d->cam) return;
    GLOG("CAPTURE timeout 45 s - cancelling");
    m_hasNextEv = false;
    d->cam->CancelCaptureImage();
    setState(Ready);
    afterCapture();
    emit captured(d->capPath, 0, KErrTimedOut, 45000);
}

// ------------------------------------------------------------------------------------------ ND filter (experimental)
static const TUid KGosAdvSettings5Uid = { 0x2003E147 };
class MGosCameraAdvancedSettings5
{
public:
    virtual void Release() = 0;                                                              // slot 0 (never called)
    virtual void GetSupportedNDFilterL(TUint &aSupported) const = 0;                         // slot 1
    virtual void GetNDFilterL(CCamera::CCameraAdvancedSettings::TNDFilter &aFilter) const = 0; // slot 2
    virtual void SetNDFilterL(CCamera::CCameraAdvancedSettings::TNDFilter aFilter) = 0;      // slot 3
};

QString CamEngine::ndQuery()
{
    if (!d->cam || m_state != Ready) return "camera not ready";
    MGosCameraAdvancedSettings5 *nd = static_cast<MGosCameraAdvancedSettings5 *>(d->cam->CustomInterface(KGosAdvSettings5Uid));
    if (!nd) return "present=0";
    TUint sup = 0; CCamera::CCameraAdvancedSettings::TNDFilter cur = CCamera::CCameraAdvancedSettings::ENDFilterNone;
    TRAPD(e1, nd->GetSupportedNDFilterL(sup));
    TRAPD(e2, nd->GetNDFilterL(cur));
    return QString("present=1 supported=0x%1 (%2) current=0x%3 (%4)").arg(sup, 0, 16).arg(errName(e1)).arg((uint)cur, 0, 16).arg(errName(e2));
}

int CamEngine::ndSet(int mode)
{
    if (!d->cam || m_state != Ready) return KErrNotReady;
    MGosCameraAdvancedSettings5 *nd = static_cast<MGosCameraAdvancedSettings5 *>(d->cam->CustomInterface(KGosAdvSettings5Uid));
    if (!nd) return KErrNotSupported;
    TRAPD(e, nd->SetNDFilterL((CCamera::CCameraAdvancedSettings::TNDFilter)mode));
    GLOG(QString("SET nd 0x%1 -> %2").arg(mode, 0, 16).arg(errName(e)));
    return e;
}

// ------------------------------------------------------------------------------------------ v0.6 probes / manual controls
static QString arr(const RArray<TInt> &a, int max = 40)
{
    QStringList l;
    for (TInt i = 0; i < a.Count() && i < max; i++) l << QString::number(a[i]);
    if (a.Count() > max) l << QString("... (%1)").arg(a.Count());
    return l.join(",");
}

void CamEngine::probe()
{
    if (!d->cam || !d->adv || m_state != Ready) { GLOG("PROBE skipped: camera not ready"); return; }
    CCamera::CCameraAdvancedSettings *a = d->adv;
    GLOG(QString("MF probe SupportedFocusModes=0x%1 FocusMode=0x%2 SupportedFocusRanges=0x%3 FocusRange=0x%4")
         .arg((uint)a->SupportedFocusModes(), 0, 16).arg((uint)a->FocusMode(), 0, 16)
         .arg((uint)a->SupportedFocusRanges(), 0, 16).arg((uint)a->FocusRange(), 0, 16));
    GLOG(QString("MF probe FocusDistance=%1 MinFocalLength=%2 AFtypes=0x%3 AFtype=0x%4 AFareas=0x%5 AFlock=%6")
         .arg(a->FocusDistance()).arg(a->GetMinFocalLength()).arg((uint)a->SupportedAutoFocusTypes(), 0, 16)
         .arg((uint)a->AutoFocusType(), 0, 16).arg((uint)a->SupportedAutoFocusAreas(), 0, 16).arg((int)a->AutoFocusLockOn()));
    {
        RArray<TInt> s; TValueInfo vi = ENotActive;
        TRAPD(e, a->GetCurrentFocusModeStepsL(s, vi));
        GLOG(QString("MF probe GetCurrentFocusModeStepsL -> %1 info=%2 n=%3: %4").arg(errName(e)).arg((int)vi).arg(s.Count()).arg(arr(s)));
        s.Close();
        TInt mn = 0, cur = 0, mx = 0;
        TRAPD(e2, a->GetFocalLengthInfoL(mn, cur, mx));
        GLOG(QString("MF probe GetFocalLengthInfoL -> %1 min=%2 cur=%3 max=%4").arg(errName(e2)).arg(mn).arg(cur).arg(mx));
    }
    GLOG(QString("PROBE SupportedExposureModes=0x%1 ExposureMode=0x%2 metering=0x%3 drive=0x%4 bracketModes=0x%5 bracketParams=0x%6 bracketSteps=0x%7 stabil=0x%8")
         .arg((uint)a->SupportedExposureModes(), 0, 16).arg((uint)a->ExposureMode(), 0, 16).arg((uint)a->SupportedMeteringModes(), 0, 16)
         .arg((uint)a->SupportedDriveModes(), 0, 16).arg((uint)a->SupportedBracketModes(), 0, 16).arg((uint)a->SupportedBracketParameters(), 0, 16)
         .arg((uint)a->SupportedBracketSteps(), 0, 16).arg((uint)a->SupportedStabilizationModes(), 0, 16));
    {
        RArray<TInt> s; TValueInfo vi = ENotActive;
        TRAPD(e, a->GetShutterSpeedsL(s, vi));
        GLOG(QString("PROBE GetShutterSpeedsL -> %1 info=%2 n=%3: %4").arg(errName(e)).arg((int)vi).arg(s.Count()).arg(arr(s)));
        s.Reset(); vi = ENotActive;
        TRAPD(e2, a->GetAperturesL(s, vi));
        GLOG(QString("PROBE GetAperturesL -> %1 info=%2 n=%3: %4").arg(errName(e2)).arg((int)vi).arg(s.Count()).arg(arr(s)));
        s.Reset(); vi = ENotActive;
        TRAPD(e3, a->GetExposureCompensationStepsL(s, vi));
        GLOG(QString("PROBE evSteps -> %1 info=%2 n=%3: %4").arg(errName(e3)).arg((int)vi).arg(s.Count()).arg(arr(s)));
        s.Reset();
        TRAPD(e4, a->GetSupportedIsoRatesL(s));
        GLOG(QString("PROBE isoRates -> %1 n=%2: %3").arg(errName(e4)).arg(s.Count()).arg(arr(s)));
        s.Close();
        TInt types = 0;
        TRAPD(e5, a->GetSupportedISORateTypeL(types));
        GLOG(QString("PROBE isoRateTypes -> %1 0x%2").arg(errName(e5)).arg((uint)types, 0, 16));
    }
    {
        TInt sup = 0; CCamera::CCameraAdvancedSettings::TAFAssistantLight cur = CCamera::CCameraAdvancedSettings::EAFAssistantLightOff;
        TRAPD(e, a->GetSupportedAFAssistantLightL(sup));
        TRAPD(e2, a->GetAFAssistantLightL(cur));
        GLOG(QString("PROBE SupportedAFAssistantLight -> %1 0x%2 ; current -> %3 0x%4").arg(errName(e)).arg((uint)sup, 0, 16).arg(errName(e2)).arg((uint)cur, 0, 16));
    }
    GLOG("PROBE now: " + expInfo());
}

QString CamEngine::expInfo()
{
    if (!d->cam || !d->adv) return "camera closed";
    CCamera::CCameraAdvancedSettings *a = d->adv;
    CCamera::CCameraAdvancedSettings::TISORateType t = CCamera::CCameraAdvancedSettings::EISONone; TInt par = 0, rate = 0;
    TRAPD(e, a->GetISORateL(t, par, rate));
    return QString("shutter=%1 iso=%2 isoL=(%3 type 0x%4 param %5 rate %6) evStep=%7 aperture=%8 expMode=0x%9 aeLock=%10 focusMode=0x%11 focusDist=%12 focusRange=0x%13")
            .arg(a->ShutterSpeed()).arg(a->IsoRate()).arg(e).arg((uint)t, 0, 16).arg(par).arg(rate)
            .arg(a->ExposureCompensationStep()).arg(a->Aperture()).arg((uint)a->ExposureMode(), 0, 16).arg((int)a->ExposureLockOn())
            .arg((uint)a->FocusMode(), 0, 16).arg(a->FocusDistance()).arg((uint)a->FocusRange(), 0, 16);
}

void CamEngine::setFocusMode(int mode)
{
    if (!d->cam || !d->adv) return;
    d->adv->SetFocusMode((CCamera::CCameraAdvancedSettings::TFocusMode)mode);
    GLOG(QString("SET focusMode 0x%1 (readback 0x%2)").arg(mode, 0, 16).arg((uint)d->adv->FocusMode(), 0, 16));
}

void CamEngine::setFocusDistance(int dist)
{
    if (!d->cam || !d->adv) return;
    d->adv->SetFocusDistance(dist);
}

int CamEngine::focusDistance()
{
    return (d->cam && d->adv) ? d->adv->FocusDistance() : -1;
}

void CamEngine::setShutter(int v)
{
    if (!d->cam || !d->adv) return;
    d->adv->SetShutterSpeed(v);
    GLOG(QString("SET shutter %1 (readback %2)").arg(v).arg(d->adv->ShutterSpeed()));
}

void CamEngine::setExposureMode(int v)
{
    if (!d->cam || !d->adv) return;
    d->adv->SetExposureMode((CCamera::TExposure)v);
    GLOG(QString("SET exposureMode 0x%1 (readback 0x%2)").arg(v, 0, 16).arg((uint)d->adv->ExposureMode(), 0, 16));
}

void CamEngine::setAeLock(int on)
{
    if (!d->cam || !d->adv) return;
    d->adv->SetExposureLockOn(on ? ETrue : EFalse);
    GLOG(QString("SET aeLock %1 (readback %2)").arg(on).arg((int)d->adv->ExposureLockOn()));
}

int CamEngine::afLightReadback()
{
    if (!d->cam || !d->adv) return -18;
    CCamera::CCameraAdvancedSettings::TAFAssistantLight cur = CCamera::CCameraAdvancedSettings::EAFAssistantLightOff;
    TRAPD(e, d->adv->GetAFAssistantLightL(cur));
    return e != KErrNone ? e : (int)cur;
}
