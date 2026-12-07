// ΔOS Video - engine. Camera part follows the GOS Camera engine (New2L -> Reserve -> PowerOn -> bitmap viewfinder);
// recording is CVideoRecorderUtility opened on the camera handle: OpenFileL -> (open complete) configure -> Prepare ->
// (prepare complete) Record ... Stop -> Close. Nothing is ever torn down inside one of its own callbacks: every observer
// callback only stores its error and queues a slot.
#include "videngine.h"
#include "glog.h"
#include <QTimer>
#include <QFile>
#include <QFileInfo>
#include <QDir>
#include <QCoreApplication>
#include <QMetaObject>

#include <e32std.h>
#include <e32base.h>
#include <badesca.h>
#include <ecam.h>
#include <ecamadvsettings.h>
#include <ecamimageprocessing.h>
#include <fbs.h>
#include <coemain.h>
#include <w32std.h>
#include <videorecorder.h>
#include <mmf/common/mmfcontrollerpluginresolver.h>
#include <mmf/common/mmffourcc.h>
#include <mmf/common/mmfcontrollerframeworkbase.h>
#include <imagingconfigmanager.h>
#include <QThread>

// Watchdog: a call into the recorder that never returns (v0.1: RecordTimeAvailable after a failed Prepare) must not leave
// a dead process holding the camera. WD() names the call about to be made; a helper thread ends the process when the
// Qt event loop has not ticked for too long and writes which call it was.
static const char *volatile gWdMarker = "";
static volatile int gWdBeat = 0;
static volatile int gWdLimitSec = 300;
#define WD(s) do { gWdMarker = ""; } while (0)
#define WDQ(s) do { gWdMarker = ""; } while (0)
class DvWatchdog : public QThread
{
protected:
    void run()
    {
        int last = -1, stale = 0;
        for (;;) {
            sleep(5);
            if (gWdBeat != last) { last = gWdBeat; stale = 0; continue; }
            stale += 5;
            if (stale >= gWdLimitSec) {
                GLOG(QString("WATCHDOG: main thread blocked for %1 s, last call '%2' - ending the process").arg(stale).arg(gWdMarker));
                GLOG("exit rc=WATCHDOG");
                RProcess().Terminate(3);
            }
        }
    }
};

static const TUid KVidMediaTypeVideo = { 0x101F5D08 };
// S60 camcorder controller and its MP4 record format: used when the controller listing gives nothing better
static const int KDefCtrlUid = 0x101F8503, KDefFmtMp4Uid = 0x101F873D, KDefFmt3gpUid = 0x101F8504;

static QString d8(const TDesC8 &s) { return QString::fromLatin1((const char *)s.Ptr(), s.Length()); }
static QString d16(const TDesC &s) { return QString::fromUtf16(s.Ptr(), s.Length()); }
static QString fourcc(TUint32 c)
{
    char b[5]; b[0] = (char)(c & 0xff); b[1] = (char)((c >> 8) & 0xff); b[2] = (char)((c >> 16) & 0xff); b[3] = (char)((c >> 24) & 0xff); b[4] = 0;
    return QString("'%1'(0x%2)").arg(QString::fromLatin1(b, 4)).arg((uint)c, 0, 16);
}
static QString arr(const RArray<TInt> &a, int max = 48)
{
    QStringList l;
    for (TInt i = 0; i < a.Count() && i < max; i++) l << QString::number(a[i]);
    if (a.Count() > max) l << QString("... (%1)").arg(a.Count());
    return l.join(",");
}
static QString arru(const RArray<TUint> &a)
{
    QStringList l;
    for (TInt i = 0; i < a.Count() && i < 48; i++) l << QString::number(a[i]);
    return l.join(",");
}

class VidEnginePriv : public MCameraObserver2, public MVideoRecorderUtilityObserver
{
public:
    VidEnginePriv(VidEngine *qq) : q(qq), cam(0), adv(0), ip(0), rec(0), evLogged(0), vfErrLogged(0), vfBadMode(false),
        ctrlUid(0), fmtUid(0), capsLogged(false) {}
    VidEngine *q;
    CCamera *cam;
    CCamera::CCameraAdvancedSettings *adv;
    CCamera::CCameraImageProcessing *ip;
    CVideoRecorderUtility *rec;
    QTimer *openTimer, *afTimer, *vfTimer, *recTimer;
    GosClock fpsClock;
    int evLogged, vfErrLogged;
    bool vfBadMode;
    int ctrlUid, fmtUid;
    bool capsLogged;

    // MCameraObserver2
    void HandleEvent(const TECAMEvent &e);
    void ViewFinderReady(MCameraBuffer &b, TInt err);
    void ImageBufferReady(MCameraBuffer &b, TInt) { b.Release(); }
    void VideoBufferReady(MCameraBuffer &b, TInt) { b.Release(); }
    // MVideoRecorderUtilityObserver
    void MvruoOpenComplete(TInt aError);
    void MvruoPrepareComplete(TInt aError);
    void MvruoRecordComplete(TInt aError);
    void MvruoEvent(const TMMFEvent &aEvent);

    void listControllersL(QStringList &log);
    bool openRecorder(const QString &path, const VidCfg &cfg, bool audio);
};

// ------------------------------------------------------------------------------------------ camera observer
void VidEnginePriv::HandleEvent(const TECAMEvent &e)
{
    TUid u = e.iEventType;
    if (u == KUidECamEventReserveComplete) {
        GLOG("ECAM ReserveComplete " + errName(e.iErrorCode));
        if (e.iErrorCode != KErrNone) { q->m_failWhat = "reserve"; q->m_failErr = e.iErrorCode; QMetaObject::invokeMethod(q, "onAsyncFail", Qt::QueuedConnection); return; }
        if (cam) cam->PowerOn();
    } else if (u == KUidECamEventPowerOnComplete) {
        GLOG("ECAM PowerOnComplete " + errName(e.iErrorCode));
        if (e.iErrorCode != KErrNone) { q->m_failWhat = "poweron"; q->m_failErr = e.iErrorCode; QMetaObject::invokeMethod(q, "onAsyncFail", Qt::QueuedConnection); return; }
        QMetaObject::invokeMethod(q, "onPowered", Qt::QueuedConnection);
    } else if (u == KUidECamEventCameraNoLongerReserved) {
        GLOG("ECAM CameraNoLongerReserved " + errName(e.iErrorCode));
        QMetaObject::invokeMethod(q, "onLost", Qt::QueuedConnection);
    } else if (u == KUidECamEventCameraSettingsOptimalFocus) {
        if (q->m_afPending) {
            GLOG("ECAM OptimalFocus " + errName(e.iErrorCode));
            q->m_afPending = false;
            afTimer->stop();
            emit q->afDone(e.iErrorCode == KErrNone);
        }
    } else {
        if (evLogged < 300) { evLogged++; GLOG(QString("ECAM event 0x%1 err %2").arg((uint)u.iUid, 0, 16).arg(e.iErrorCode)); }
    }
}

void VidEnginePriv::ViewFinderReady(MCameraBuffer &b, TInt err)
{
    if (err != KErrNone) {
        if (vfErrLogged < 10) { vfErrLogged++; GLOG("VF frame error " + errName(err)); }
        b.Release();
        return;
    }
    CFbsBitmap *bmp = 0;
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
            if (src) for (int y = 0; y < sz.iHeight; y++) memcpy(q->m_frame.scanLine(y), src + y * stride, rowBytes);
            bmp->EndDataAccess(ETrue);
            q->m_frames++;
            if (q->m_frames == 1) fpsClock.start();
            if (q->m_frames == 30 || (q->m_frames % 600) == 0) {
                qint64 ms = fpsClock.elapsed();
                GLOG(QString("VF frames=%1 avg fps=%2 state=%3").arg(q->m_frames).arg(ms > 0 ? (q->m_frames - 1) * 1000.0 / ms : 0.0, 0, 'f', 1).arg((int)q->m_state));
            }
        }
    } else if (vfErrLogged < 10) { vfErrLogged++; GLOG("VF BitmapL " + errName(e1)); }
    b.Release();
    emit q->frameReady();
}

// ------------------------------------------------------------------------------------------ recorder observer
void VidEnginePriv::MvruoOpenComplete(TInt aError)
{
    GLOG("REC MvruoOpenComplete " + errName(aError));
    q->m_cbErr = aError;
    QMetaObject::invokeMethod(q, "recOpened", Qt::QueuedConnection);
}

void VidEnginePriv::MvruoPrepareComplete(TInt aError)
{
    GLOG("REC MvruoPrepareComplete " + errName(aError));
    q->m_cbErr = aError;
    QMetaObject::invokeMethod(q, "recPrepared", Qt::QueuedConnection);
}

void VidEnginePriv::MvruoRecordComplete(TInt aError)
{
    GLOG("REC MvruoRecordComplete " + errName(aError));
    q->m_cbErr = aError;
    QMetaObject::invokeMethod(q, "recCompleted", Qt::QueuedConnection);
}

void VidEnginePriv::MvruoEvent(const TMMFEvent &aEvent)
{
    GLOG(QString("REC MvruoEvent type 0x%1 err %2").arg((uint)aEvent.iEventType.iUid, 0, 16).arg(errName(aEvent.iErrorCode)));
    if (aEvent.iErrorCode != KErrNone && q->m_state == VidEngine::Recording) {
        q->m_cbErr = aEvent.iErrorCode;                 // e.g. the audio policy took the microphone (a call)
        QMetaObject::invokeMethod(q, "recCompleted", Qt::QueuedConnection);
    }
}

// all video record controllers and their formats; remembers the first one that writes .mp4 (falls back to .3gp)
void VidEnginePriv::listControllersL(QStringList &)
{
    CMMFControllerPluginSelectionParameters *cs = CMMFControllerPluginSelectionParameters::NewLC();
    CMMFFormatSelectionParameters *fs = CMMFFormatSelectionParameters::NewLC();
    RArray<TUid> ids;
    CleanupClosePushL(ids);
    ids.AppendL(KVidMediaTypeVideo);
    cs->SetMediaIdsL(ids, CMMFPluginSelectionParameters::EAllowOtherMediaIds);
    cs->SetRequiredRecordFormatSupportL(*fs);
    RMMFControllerImplInfoArray ctrls;
    CleanupResetAndDestroyPushL(ctrls);
    cs->ListImplementationsL(ctrls);
    int mp4c = 0, mp4f = 0, gpc = 0, gpf = 0;
    for (TInt i = 0; i < ctrls.Count(); i++) {
        const CMMFControllerImplementationInformation *c = ctrls[i];
        const RMMFFormatImplInfoArray &rf = c->RecordFormats();
        for (TInt k = 0; k < rf.Count(); k++) {
            const CMMFFormatImplementationInformation *f = rf[k];
            QStringList ex, mt;
            for (TInt x = 0; x < f->SupportedFileExtensions().Count(); x++) ex << d8(f->SupportedFileExtensions()[x]);
            for (TInt x = 0; x < f->SupportedMimeTypes().Count(); x++) mt << d8(f->SupportedMimeTypes()[x]);
            if (!mp4c && ex.contains(".mp4", Qt::CaseInsensitive)) { mp4c = c->Uid().iUid; mp4f = f->Uid().iUid; }
            if (!gpc && ex.contains(".3gp", Qt::CaseInsensitive)) { gpc = c->Uid().iUid; gpf = f->Uid().iUid; }
        }
    }
    if (mp4c) { ctrlUid = mp4c; fmtUid = mp4f; }
    else if (gpc) { ctrlUid = gpc; fmtUid = gpf; }
    CleanupStack::PopAndDestroy(4);     // ctrls, ids, fs, cs
}

// Video type and audio type go into OpenFileL, as the stock engine does (the controller picks its quality set from them).
bool VidEnginePriv::openRecorder(const QString &path, const VidCfg &cfg, bool audio)
{
    if (!cam) return false;
    if (!ctrlUid) {
        QStringList l;
        TRAPD(el, listControllersL(l));
        for (int i = 0; i < l.size(); i++) GLOG(l[i]);
        if (el != KErrNone) GLOG("VPROBE controller listing left with " + errName(el));
        if (!ctrlUid) { ctrlUid = KDefCtrlUid; fmtUid = KDefFmtMp4Uid; GLOG("VPROBE no .mp4/.3gp record controller listed - using the S60 camcorder defaults"); }
    }
    int cu = q->optCtrlUid ? q->optCtrlUid : ctrlUid, fu = q->optFmtUid ? q->optFmtUid : (cfg.fmtUid ? cfg.fmtUid : fmtUid);
    TInt e = KErrNone;
    if (!rec) {
        if (q->optRecPriority || q->optRecPref) { TRAP(e, rec = CVideoRecorderUtility::NewL(*this, q->optRecPriority, q->optRecPref)); }
        else { TRAP(e, rec = CVideoRecorderUtility::NewL(*this)); }
        if (e != KErrNone || !rec) { rec = 0; GLOG("REC CVideoRecorderUtility::NewL " + errName(e)); q->m_cbErr = e ? e : KErrGeneral; return false; }
    }
    QString native = QDir::toNativeSeparators(path);
    TPtrC16 name((const TUint16 *)native.utf16(), native.length());
    QByteArray vt = cfg.vtype.toLatin1();
    TPtrC8 vp((const TUint8 *)vt.constData(), vt.size());
    TFourCC at(KMMFFourCCCodeNULL);
    if (audio) at = TFourCC(cfg.audio == 2 ? KMMFFourCCCodeAMR : KMMFFourCCCodeAAC);
    GLOG(QString("REC OpenFileL %1 camera handle %2 controller 0x%3 format 0x%4 video '%5' audio %6").arg(native).arg(cam->Handle()).arg((uint)cu, 0, 16).arg((uint)fu, 0, 16)
         .arg(cfg.vtype).arg(audio ? fourcc(at.FourCC()) : QString("off")));
    WDQ("OpenFileL");
    TRAP(e, rec->OpenFileL(name, cam->Handle(), TUid::Uid(cu), TUid::Uid(fu), vp, at));
    WDQ("after OpenFileL");
    if (e != KErrNone) { GLOG("REC OpenFileL left with " + errName(e)); q->m_cbErr = e; return false; }
    recTimer->start(20000);
    return true;
}

// ------------------------------------------------------------------------------------------ engine: camera
VidEngine::VidEngine(QObject *parent) : QObject(parent),
    optPriority(0), optCamIndex(0), optVf(true), optVfWhileRec(true), optCtrlUid(0), optFmtUid(0), optCaf(-1), optStab(-1),
    optRecPriority(0), optRecPref(0), vfRequest(480, 270),
    optDirect(false), directWindow(0), micGainPct(-1), m_vfDirect(false),
    d(new VidEnginePriv(this)), m_state(Closed), m_flashModes(0), m_wbModes(0), m_maxZoom(0), m_ev(0), m_wb(0),
    m_sharp(0), m_contrast(0), m_sat(0), m_zoom(0), m_iso(-1), m_setErr(0), m_prepErr(0), m_light(false), m_frames(0), m_vfLastFrames(0), m_vfRestarts(0),
    m_afPending(false), m_failErr(0), m_recBitrate(0), m_recAudio(true), m_recMax(0), m_cbErr(0), m_probing(false), m_probeIdx(0)
{
    d->openTimer = new QTimer(this); d->openTimer->setSingleShot(true);
    d->afTimer = new QTimer(this);   d->afTimer->setSingleShot(true);
    d->recTimer = new QTimer(this);  d->recTimer->setSingleShot(true);
    d->vfTimer = new QTimer(this);   d->vfTimer->setInterval(3000);
    connect(d->openTimer, SIGNAL(timeout()), this, SLOT(onOpenTimeout()));
    connect(d->afTimer, SIGNAL(timeout()), this, SLOT(onAfTimeout()));
    connect(d->recTimer, SIGNAL(timeout()), this, SLOT(onRecTimeout()));
    connect(d->vfTimer, SIGNAL(timeout()), this, SLOT(onVfWatch()));
    QTimer *beat = new QTimer(this);
    connect(beat, SIGNAL(timeout()), this, SLOT(onBeat()));
    beat->start(1000);
    (new DvWatchdog)->start();      // lives as long as the process
}

void VidEngine::onBeat() { gWdBeat++; }
void VidEngine::setWatchdogSec(int sec) { gWdLimitSec = qMax(20, sec); GLOG(QString("watchdog limit %1 s").arg(gWdLimitSec)); }

// the stock camcorder quality sets of the 808 (imaging configuration repository 0x10282EDC): the only combinations the
// camcorder controller prepares. Note 1088, not 1080.
VidCfg VidEngine::stockCfg(const VidMode &m)
{
    VidCfg c; c.mode = m; c.audio = 1; c.abitrate = 256000; c.fmtUid = KDefFmtMp4Uid; c.tag = "stock";
    if (m.h >= 1080) { c.vtype = "video/H264; profile-level-id=644028"; c.vbitrate = 20000000; }
    else if (m.h >= 720) { c.vtype = "video/H264; profile-level-id=64401F"; c.vbitrate = 12000000; }     // stock: Baseline 42801F; High records too
    else if (m.h == 480) { c.vtype = "video/mp4v-es; profile-level-id=4"; c.vbitrate = 3000000; c.abitrate = 96000; }
    else { c.vtype = "video/H264; profile-level-id=42801E"; c.vbitrate = 3000000; }
    return c;
}

VidEngine::~VidEngine()
{
    teardown();
    delete d;
}

void VidEngine::setState(State s)
{
    if (m_state == s) return;
    m_state = s;
    static const char *names[] = { "Closed", "Opening", "Ready", "Preparing", "Recording", "Stopping", "Failed" };
    GLOG(QString("STATE %1").arg(names[s]));
    emit stateChanged((int)s);
}

void VidEngine::fail(const QString &what, int err)
{
    m_lastError = what + " " + errName(err);
    GLOG("FAIL " + m_lastError);
    teardown();
    setState(Failed);
}

void VidEngine::teardown()
{
    d->openTimer->stop(); d->afTimer->stop(); d->vfTimer->stop(); d->recTimer->stop();
    m_afPending = false; m_vfDirect = false;
    if (d->rec) {
        if (m_state == Recording) { WD("Stop (teardown)"); TInt e = d->rec->Stop(); GLOG("REC Stop (teardown) " + errName(e)); }
        WD("Close (teardown)"); d->rec->Close();
        delete d->rec; d->rec = 0;
        WDQ("after teardown close");
        if (m_state == Recording || m_state == Stopping) {
            QFileInfo fi(m_recPath);
            GLOG(QString("REC finalised on teardown: %1 %2 B").arg(m_recPath).arg(fi.size()));
            emit recStopped(m_recPath, fi.size(), (int)m_recClock.elapsed(), KErrAbort);
        }
        m_probing = false;
    }
    if (d->cam && d->cam->ViewFinderActive()) d->cam->StopViewFinder();
    delete d->ip;  d->ip = 0;
    delete d->adv; d->adv = 0;
    if (d->cam) {
        if (m_light) { TRAP_IGNORE(d->cam->SetFlashL(CCamera::EFlashNone)); }
        d->cam->PowerOff();
        d->cam->Release();
        delete d->cam; d->cam = 0;
        GLOG("camera released");
    }
}

void VidEngine::close()
{
    if (m_state == Recording) stopRec();
    teardown();
    setState(Closed);
}

void VidEngine::open()
{
    if (d->cam) teardown();
    m_frames = 0; d->vfErrLogged = 0; d->vfBadMode = false;
    m_state = Closed;
    setState(Opening);
    GLOG(QString("OPEN cam=%1 priority=%2 vf=%3 vfWhileRec=%4 caf=%5 stab=%6").arg(optCamIndex).arg(optPriority).arg(optVf).arg(optVfWhileRec).arg(optCaf).arg(optStab));
    TRAPD(e, d->cam = CCamera::New2L(*d, optCamIndex, optPriority));
    if (e != KErrNone || !d->cam) { d->cam = 0; fail("New2L", e ? e : KErrGeneral); return; }
    d->openTimer->start(20000);
    d->cam->Reserve();
}

void VidEngine::onAsyncFail() { if (m_state == Opening) fail(m_failWhat, m_failErr); }
void VidEngine::onOpenTimeout() { if (m_state == Opening) fail("open timeout", KErrTimedOut); }

void VidEngine::onLost()
{
    if (m_state == Closed) return;
    m_lastError = "camera taken by another app";
    GLOG("camera lost - stopping");
    teardown();                 // finalises a running recording
    setState(Failed);
}

void VidEngine::onPowered()
{
    if (!d->cam || m_state != Opening) return;
    CCamera *cam = d->cam;
    TCameraInfo ci; cam->CameraInfo(ci);
    m_flashModes = (unsigned)ci.iFlashModesSupported;
    m_wbModes = (unsigned)ci.iWhiteBalanceModesSupported;
    m_maxZoom = ci.iMaxDigitalZoom;
    GLOG(QString("INFO videoSizes=%1 videoRates=%2 videoFormats=0x%3 options=0x%4 flash=0x%5 wb=0x%6 maxDigitalZoom=%7")
         .arg(ci.iNumVideoFrameSizesSupported).arg(ci.iNumVideoFrameRatesSupported).arg((uint)ci.iVideoFrameFormatsSupported, 0, 16)
         .arg((uint)ci.iOptionsSupported, 0, 16).arg(m_flashModes, 0, 16).arg(m_wbModes, 0, 16).arg(m_maxZoom));
    TRAPD(ea, d->adv = CCamera::CCameraAdvancedSettings::NewL(*cam));
    if (ea != KErrNone) { d->adv = 0; GLOG("AdvancedSettings NewL " + errName(ea)); }
    TRAPD(ei, d->ip = CCamera::CCameraImageProcessing::NewL(*cam));
    if (ei != KErrNone) { d->ip = 0; GLOG("ImageProcessing NewL " + errName(ei)); }
    m_evSteps.clear();
    if (d->adv) {
        RArray<TInt> a; TValueInfo vi = ENotActive;
        TRAPD(e2, d->adv->GetExposureCompensationStepsL(a, vi));
        if (e2 == KErrNone) for (TInt i = 0; i < a.Count(); i++) m_evSteps << a[i];
        a.Close();
        if (d->adv->SupportedFocusModes() & CCamera::CCameraAdvancedSettings::EFocusModeAuto)
            d->adv->SetFocusMode(CCamera::CCameraAdvancedSettings::EFocusModeAuto);
        if (optCaf >= 0 && (d->adv->SupportedAutoFocusTypes() & CCamera::CCameraAdvancedSettings::EAutoFocusTypeContinuous)) {
            d->adv->SetAutoFocusType(optCaf ? CCamera::CCameraAdvancedSettings::EAutoFocusTypeContinuous : CCamera::CCameraAdvancedSettings::EAutoFocusTypeOff);
            GLOG(QString("SET continuous AF %1 (readback type 0x%2)").arg(optCaf).arg((uint)d->adv->AutoFocusType(), 0, 16));
        }
        if (optStab >= 0) {
            d->adv->SetStabilizationMode(optStab ? CCamera::CCameraAdvancedSettings::EStabilizationModeAuto : CCamera::CCameraAdvancedSettings::EStabilizationModeOff);
            GLOG(QString("SET stabilisation %1 (readback 0x%2, supported 0x%3)").arg(optStab).arg((uint)d->adv->StabilizationMode(), 0, 16).arg((uint)d->adv->SupportedStabilizationModes(), 0, 16));
        }
    }
    applyAll();
    if (optVf) { startVf(); m_vfLastFrames = 0; m_vfRestarts = 0; d->vfTimer->start(); }
    d->openTimer->stop();
    setState(Ready);
}

bool VidEngine::startVf()
{
    if (!d->cam) return false;
    if (d->cam->ViewFinderActive()) return true;
    TSize s(vfRequest.width() & ~1, vfRequest.height() & ~1);
    if (optDirect && directWindow && directRect.isValid()) {
        CCoeEnv *env = CCoeEnv::Static();
        TRect tr(directRect.left(), directRect.top(), directRect.left() + directRect.width(), directRect.top() + directRect.height());
        TRAPD(ed, d->cam->StartViewFinderDirectL(env->WsSession(), *env->ScreenDevice(), *(RWindowBase *)directWindow, tr));
        GLOG(QString("VF start DIRECT %1,%2 %3x%4 -> %5").arg(directRect.left()).arg(directRect.top()).arg(directRect.width()).arg(directRect.height()).arg(errName(ed)));
        if (ed == KErrNone) { m_vfDirect = true; return true; }
        optDirect = false;
    }
    m_vfDirect = false;
    TRAPD(e, d->cam->StartViewFinderBitmapsL(s));
    GLOG(QString("VF start bitmaps req %1x%2 -> %3x%4 : %5").arg(vfRequest.width()).arg(vfRequest.height()).arg(s.iWidth).arg(s.iHeight).arg(errName(e)));
    return e == KErrNone;
}

void VidEngine::onVfWatch()
{
    if (!d->cam || !optVf || (m_state != Ready && m_state != Recording)) return;
    if (m_state == Recording && !optVfWhileRec) return;
    if (m_vfDirect) return;
    if (m_frames != m_vfLastFrames) { m_vfLastFrames = m_frames; m_vfRestarts = 0; return; }
    if (m_vfRestarts >= 5) return;
    m_vfRestarts++;
    GLOG(QString("VF watchdog: no frames for 3 s (total %1, active=%2, state %3) - restart %4/5").arg(m_frames).arg((int)d->cam->ViewFinderActive()).arg((int)m_state).arg(m_vfRestarts));
    if (d->cam->ViewFinderActive()) d->cam->StopViewFinder();
    startVf();
}

void VidEngine::applyAll()
{
    setWb(m_wb); if (m_iso >= 0) setIso(m_iso); setEv(m_ev); setImageAdjust(m_sharp, m_contrast, m_sat); setZoom(m_zoom); setLight(m_light);
}

void VidEngine::setEv(int step)
{
    m_ev = step;
    if (!d->cam || !d->adv) return;
    d->adv->SetExposureCompensationStep(step);
    GLOG(QString("SET ev %1 (readback %2)").arg(step).arg(d->adv->ExposureCompensationStep()));
}

void VidEngine::setWb(int wb)
{
    m_wb = wb;
    if (!d->cam) return;
    TRAPD(e, d->cam->SetWhiteBalanceL((CCamera::TWhiteBalance)wb));
    GLOG(QString("SET wb 0x%1 -> %2 (readback 0x%3)").arg(wb, 0, 16).arg(errName(e)).arg((uint)d->cam->WhiteBalance(), 0, 16));
}

void VidEngine::setImageAdjust(int sharp, int contrast, int saturation)
{
    m_sharp = sharp; m_contrast = contrast; m_sat = saturation;
    if (!d->cam || !d->ip) return;
    d->ip->SetTransformationValue(KUidECamEventImageProcessingAdjustSharpness, sharp);
    d->ip->SetTransformationValue(KUidECamEventImageProcessingAdjustContrast, contrast);
    d->ip->SetTransformationValue(KUidECamEventImageProcessingAdjustSaturation, saturation);
    GLOG(QString("SET imageAdjust sharp=%1 contrast=%2 sat=%3 (readback %4 %5 %6)").arg(sharp).arg(contrast).arg(saturation)
         .arg(d->ip->TransformationValue(KUidECamEventImageProcessingAdjustSharpness))
         .arg(d->ip->TransformationValue(KUidECamEventImageProcessingAdjustContrast))
         .arg(d->ip->TransformationValue(KUidECamEventImageProcessingAdjustSaturation)));
}

// ISO: -1 = never touched (driver default), 0 = auto, else manual
void VidEngine::setIso(int iso)
{
    m_iso = iso;
    if (!d->cam || !d->adv || iso < 0) return;
    TInt e = KErrNone;
    if (iso > 0) { TRAP(e, d->adv->SetISORateL(CCamera::CCameraAdvancedSettings::EISOManual, iso)); }
    else { TRAP(e, d->adv->SetISORateL(CCamera::CCameraAdvancedSettings::EISOAutoUnPrioritised, 0)); }
    GLOG(QString("SET iso %1 -> %2 (readback %3)").arg(iso).arg(errName(e)).arg(d->adv->IsoRate()));
}

// ND filter (same hidden interface as the photo app uses)
static const TUid KDvAdvSettings5Uid = { 0x2003E147 };
class MDvCameraAdvancedSettings5
{
public:
    virtual void Release() = 0;
    virtual void GetSupportedNDFilterL(TUint &aSupported) const = 0;
    virtual void GetNDFilterL(CCamera::CCameraAdvancedSettings::TNDFilter &aFilter) const = 0;
    virtual void SetNDFilterL(CCamera::CCameraAdvancedSettings::TNDFilter aFilter) = 0;
};

QString VidEngine::ndQuery()
{
    if (!d->cam) return "camera closed";
    MDvCameraAdvancedSettings5 *nd = static_cast<MDvCameraAdvancedSettings5 *>(d->cam->CustomInterface(KDvAdvSettings5Uid));
    if (!nd) return "present=0";
    TUint sup = 0; CCamera::CCameraAdvancedSettings::TNDFilter cur = CCamera::CCameraAdvancedSettings::ENDFilterNone;
    TRAPD(e1, nd->GetSupportedNDFilterL(sup));
    TRAPD(e2, nd->GetNDFilterL(cur));
    return QString("present=1 supported=0x%1 (%2) current=0x%3 (%4)").arg(sup, 0, 16).arg(errName(e1)).arg((uint)cur, 0, 16).arg(errName(e2));
}

int VidEngine::ndSet(int mode)
{
    if (!d->cam) return KErrNotReady;
    MDvCameraAdvancedSettings5 *nd = static_cast<MDvCameraAdvancedSettings5 *>(d->cam->CustomInterface(KDvAdvSettings5Uid));
    if (!nd) return KErrNotSupported;
    TRAPD(e, nd->SetNDFilterL((CCamera::CCameraAdvancedSettings::TNDFilter)mode));
    GLOG(QString("SET nd 0x%1 -> %2").arg(mode, 0, 16).arg(errName(e)));
    return e;
}

void VidEngine::setLight(bool on)
{
    m_light = on;
    if (!d->cam) return;
    TRAPD(e, d->cam->SetFlashL(on ? CCamera::EFlashVideoLight : CCamera::EFlashNone));
    GLOG(QString("SET light %1 -> %2 (flash readback 0x%3, supported 0x%4)").arg(on).arg(errName(e)).arg((uint)d->cam->Flash(), 0, 16).arg(m_flashModes, 0, 16));
}

void VidEngine::setZoom(int z)
{
    if (z < 0) z = 0;
    if (m_maxZoom > 0 && z > m_maxZoom) z = m_maxZoom;
    m_zoom = z;
    if (!d->cam) return;
    TRAPD(e, d->cam->SetDigitalZoomFactorL(z));
    if (e != KErrNone) GLOG(QString("SET zoom %1 -> %2").arg(z).arg(errName(e)));
}

void VidEngine::startAf()
{
    if (!d->cam || !d->adv || (m_state != Ready && m_state != Recording)) { emit afDone(false); return; }
    m_afPending = true;
    d->afTimer->start(4000);
    d->adv->SetAutoFocusType(CCamera::CCameraAdvancedSettings::EAutoFocusTypeSingle);
    GLOG("AF start");
}

void VidEngine::cancelAf()
{
    if (!d->cam || !d->adv) return;
    m_afPending = false;
    d->afTimer->stop();
}

void VidEngine::onAfTimeout()
{
    if (!m_afPending) return;
    m_afPending = false;
    GLOG("AF timeout (no OptimalFocus event in 4 s)");
    emit afDone(false);
}

// ------------------------------------------------------------------------------------------ engine: recording
QString VidCfg::toString() const
{
    return QString("%1|%2|%3|%4|%5|%6|%7").arg(mode.name()).arg(vtype).arg(vbitrate).arg(audio).arg(abitrate).arg(fmtUid).arg(hiBitrate);
}

bool VidCfg::fromString(const QString &s, VidCfg *c)
{
    QStringList a = s.split('|');
    if (a.size() < 7) return false;
    QStringList m = a[0].split('@'), wh = m.value(0).split('x');
    if (m.size() != 2 || wh.size() != 2) return false;
    c->mode.w = wh[0].toInt(); c->mode.h = wh[1].toInt(); c->mode.fps = m[1].toInt();
    c->vtype = a[1]; c->vbitrate = a[2].toInt(); c->audio = a[3].toInt(); c->abitrate = a[4].toInt(); c->fmtUid = a[5].toInt(); c->hiBitrate = a[6].toInt();
    c->tag = "saved";
    return c->mode.w > 0 && c->mode.h > 0 && c->mode.fps > 0 && c->vbitrate > 0;
}

// Only the setters the camcorder controller really has (device probe: audio sample rate / channels are KErrNotSupported,
// they follow from the audio bitrate). Video type and audio type are already given to OpenFileL, as the stock engine does.
// Every setter is trapped and logged with its readback; nothing here is fatal - Prepare decides.
int VidEngine::configureRecorder(const VidCfg &c, int bitrate, bool audio, const char *tag)
{
    CVideoRecorderUtility *r = d->rec;
    if (!r) return KErrNotReady;
    int sizeErr = KErrNone;
    const QString T(tag);
    const VidMode &m = c.mode;
    { TSize rb(0, 0); TRAPD(e, r->SetVideoFrameSizeL(TSize(m.w, m.h))); TRAPD(e2, r->GetVideoFrameSizeL(rb));
      GLOG(QString("%1 SetVideoFrameSizeL %2x%3 -> %4 (readback %5x%6 %7)").arg(T).arg(m.w).arg(m.h).arg(errName(e)).arg(rb.iWidth).arg(rb.iHeight).arg(errName(e2)));
      // a refused size leaves the controller at its 176x144 default: that must never be recorded as if it were the mode
      sizeErr = e != KErrNone ? e : ((e2 == KErrNone && (rb.iWidth != m.w || rb.iHeight != m.h)) ? KErrNotSupported : KErrNone); }
    { TReal32 rb = 0; TRAPD(e, r->SetVideoFrameRateL((TReal32)m.fps)); TRAPD(e2, rb = r->VideoFrameRateL());
      GLOG(QString("%1 SetVideoFrameRateL %2 -> %3 (readback %4 %5)").arg(T).arg(m.fps).arg(errName(e)).arg((double)rb, 0, 'f', 2).arg(errName(e2))); }
    { TInt rb = 0; TRAPD(e, r->SetVideoBitRateL(bitrate)); TRAPD(e2, rb = r->VideoBitRateL());
      GLOG(QString("%1 SetVideoBitRateL %2 -> %3 (readback %4 %5)").arg(T).arg(bitrate).arg(errName(e)).arg(rb).arg(errName(e2))); }
    { TBool rb = EFalse; TRAPD(e, r->SetAudioEnabledL(audio ? ETrue : EFalse)); TRAPD(e2, rb = r->AudioEnabledL());
      GLOG(QString("%1 SetAudioEnabledL %2 -> %3 (readback %4 %5)").arg(T).arg(audio).arg(errName(e)).arg((int)rb).arg(errName(e2))); }
    if (audio) {
        TUint rc = 0, rr = 0;
        TRAPD(e1, r->SetAudioChannelsL(2)); TRAPD(e2, rc = r->AudioChannelsL());
        TRAPD(e3, r->SetAudioSampleRateL(48000)); TRAPD(e4, rr = r->AudioSampleRateL());
        GLOG(QString("%1 SetAudioChannelsL 2 -> %2 (readback %3 %4), SetAudioSampleRateL 48000 -> %5 (readback %6 %7)").arg(T)
             .arg(errName(e1)).arg(rc).arg(errName(e2)).arg(errName(e3)).arg(rr).arg(errName(e4)));
    }
    if (audio && micGainPct >= 0) {      // ΔCam: microphone level, percent of MaxGainL
        TInt mg = 0, rb = -1; TRAPD(e0, mg = r->MaxGainL());
        TInt g = mg * micGainPct / 100;
        TRAPD(e, r->SetGainL(g)); TRAPD(e2, rb = r->GainL());
        GLOG(QString("%1 SetGainL %2 of max %3 (%4%%) -> %5 (readback %6 %7) %8").arg(T).arg(g).arg(mg).arg(micGainPct).arg(errName(e)).arg(rb).arg(errName(e2)).arg(errName(e0)));
    }
    if (audio && c.abitrate > 0) {
        TInt rb = 0; TRAPD(e, r->SetAudioBitRateL(c.abitrate)); TRAPD(e2, rb = r->AudioBitRateL());
        GLOG(QString("%1 SetAudioBitRateL %2 -> %3 (readback %4 %5)").arg(T).arg(c.abitrate).arg(errName(e)).arg(rb).arg(errName(e2)));
    }
    return sizeErr;
}

bool VidEngine::startRec(const QString &path, const VidCfg &cfg, int bitrate, bool audio, qint64 maxBytes)
{
    if (!d->cam || m_state != Ready || m_probing) { GLOG("REC start refused: engine not ready"); return false; }
    m_recPath = path; m_recCfg = cfg; m_recBitrate = bitrate; m_recAudio = audio && cfg.audio != 0; m_recMax = maxBytes;
    m_recLatency.start(); m_setErr = 0; m_prepErr = 0;
    GLOG(QString("REC start %1 %2 type '%3' bitrate=%4 audio=%5 (abitrate %6) format 0x%7 maxBytes=%8").arg(path).arg(cfg.mode.name()).arg(cfg.vtype)
         .arg(bitrate).arg(m_recAudio).arg(cfg.abitrate).arg((uint)cfg.fmtUid, 0, 16).arg(maxBytes));
    setState(Preparing);
    if (!d->openRecorder(path, cfg, m_recAudio)) { finishRec(m_cbErr ? m_cbErr : KErrGeneral); return false; }
    return true;
}

void VidEngine::recOpened()
{
    if (!d->rec || m_state != Preparing) return;
    d->recTimer->stop();
    if (m_probing) {
        const VidCfg c = m_probeCand.value(m_probeIdx);
        if (m_cbErr != KErrNone) {
            GLOG(QString("VPROBE try %1 [%2] open -> %3").arg(m_probeIdx + 1).arg(c.tag).arg(errName(m_cbErr)));
            m_probeRes << m_cbErr;
            QMetaObject::invokeMethod(this, "recCompleted", Qt::QueuedConnection);
            return;
        }
        CVideoRecorderUtility *r = d->rec;
        if (!d->capsLogged) {
            d->capsLogged = true;
            GLOG("VPROBE VideoFormatMimeType='" + d8(r->VideoFormatMimeType()) + "'");
            {   // all supported video types, untruncated, eight per line
                QStringList types;
                CDesC8ArrayFlat *a = 0;
                TRAPD(e, { a = new (ELeave) CDesC8ArrayFlat(8); CleanupStack::PushL(a); r->GetSupportedVideoTypesL(*a);
                           for (TInt i = 0; i < a->Count(); i++) types << d8((*a)[i]); CleanupStack::PopAndDestroy(a); });
                GLOG(QString("VPROBE GetSupportedVideoTypesL -> %1, %2 types").arg(errName(e)).arg(types.size()));
                for (int i = 0; i < types.size(); i += 8) GLOG(QString("VPROBE   types %1: %2").arg(i).arg(QStringList(types.mid(i, 8)).join(" ; ")));
            }
            { RArray<TFourCC> a; TRAPD(e, r->GetSupportedAudioTypesL(a)); QStringList l; for (TInt i = 0; i < a.Count(); i++) l << fourcc(a[i].FourCC());
              GLOG(QString("VPROBE GetSupportedAudioTypesL -> %1: %2").arg(errName(e)).arg(l.join(" "))); a.Close(); }
            { TInt g = -1, mg = -1; TRAPD(e, g = r->GainL()); TRAPD(e2, mg = r->MaxGainL()); GLOG(QString("VPROBE audio gain=%1 (%2) maxGain=%3 (%4); input level meter: not offered by CVideoRecorderUtility").arg(g).arg(errName(e)).arg(mg).arg(errName(e2))); }
            { TBool fx = EFalse; TInt ql = -1; TRAPD(e, fx = r->VideoFrameRateFixedL()); TRAPD(e2, ql = r->VideoQualityL()); GLOG(QString("VPROBE frameRateFixed=%1 (%2) videoQuality=%3 (%4)").arg((int)fx).arg(errName(e)).arg(ql).arg(errName(e2))); }
        }
        if (configureRecorder(c, c.vbitrate, c.audio != 0, "") != KErrNone) {
            GLOG(QString("VPROBE try %1 [%2] %3 frame size refused - mode unavailable").arg(m_probeIdx + 1).arg(c.tag).arg(c.mode.name()));
            m_probeRes << (int)KErrNotSupported;
            QMetaObject::invokeMethod(this, "recCompleted", Qt::QueuedConnection);
            return;
        }
        GLOG(QString("VPROBE try %1 [%2] Prepare: %3 type '%4' vbitrate %5 audio %6 abitrate %7 format 0x%8").arg(m_probeIdx + 1).arg(c.tag).arg(c.mode.name())
             .arg(c.vtype).arg(c.vbitrate).arg(c.audio).arg(c.abitrate).arg((uint)c.fmtUid, 0, 16));
        d->recTimer->start(20000);
        WD("probe Prepare");
        d->rec->Prepare();
        WDQ("after probe Prepare");
        return;
    }
    if (m_cbErr != KErrNone) { finishRec(m_cbErr); return; }
    m_setErr = configureRecorder(m_recCfg, m_recBitrate, m_recAudio, "");
    if (m_setErr != KErrNone) { GLOG("REC frame size refused - mode unavailable, nothing recorded"); finishRec(m_setErr); return; }
    if (m_recMax > 0) { TInt mx = (TInt)qMin(m_recMax, (qint64)0x7F000000); TRAPD(e, d->rec->SetMaxClipSizeL(mx)); GLOG(QString("REC cfg SetMaxClipSizeL %1 -> %2").arg(mx).arg(errName(e))); }
    d->recTimer->start(20000);
    WD("Prepare");
    d->rec->Prepare();
    WDQ("after Prepare");
}

void VidEngine::recPrepared()
{
    if (!d->rec || m_state != Preparing) return;
    d->recTimer->stop();
    if (m_probing) {
        const VidCfg c = m_probeCand.value(m_probeIdx);
        // NB: nothing is asked of the controller after a failed Prepare - RecordTimeAvailable() there blocked for ever (v0.1)
        GLOG(QString("VPROBE try %1 [%2] %3 prepare -> %4%5").arg(m_probeIdx + 1).arg(c.tag).arg(c.mode.name()).arg(errName(m_cbErr)).arg(m_cbErr == KErrNone ? "  CONFIRMED" : ""));
        m_probeRes << m_cbErr;
        QMetaObject::invokeMethod(this, "recCompleted", Qt::QueuedConnection);   // close this dry run, then the next candidate
        return;
    }
    m_prepErr = m_cbErr;
    if (m_cbErr != KErrNone) { finishRec(m_cbErr); return; }
    if (!optVfWhileRec && d->cam && d->cam->ViewFinderActive()) { d->cam->StopViewFinder(); GLOG("VF stopped for recording (vfwhilerec=0)"); }
    WD("Record");
    d->rec->Record();
    WDQ("after Record");
    m_recClock.start();
    setState(Recording);
    GLOG(QString("REC recording, start latency %1 ms").arg(m_recLatency.elapsed()));
    emit recStarted(KErrNone);
}

// recording ended by itself (max size, disk full, error, audio pre-empted) - or a probe dry run is over
void VidEngine::recCompleted()
{
    if (m_probing) {
        if (d->rec) {
            WD("probe Close"); d->rec->Close();
            WD("probe delete recorder"); delete d->rec; d->rec = 0;
            WDQ("after probe close");
        }
        QFile::remove(m_probeTmp);
        m_probeIdx++;
        QTimer::singleShot(150, this, SLOT(probeNext()));
        return;
    }
    if (m_state != Recording) return;
    GLOG("REC ended by the controller: " + errName(m_cbErr));
    finishRec(m_cbErr == KErrNone ? KErrCompletion : m_cbErr);
}

void VidEngine::onRecTimeout()
{
    if (m_state != Preparing) return;
    GLOG("REC open/prepare timeout 20 s");
    m_cbErr = KErrTimedOut;
    if (m_probing) {
        GLOG(QString("VPROBE try %1 [%2] -> TIMEOUT").arg(m_probeIdx + 1).arg(m_probeCand.value(m_probeIdx).tag));
        m_probeRes << (int)KErrTimedOut;
        recCompleted();
    } else finishRec(KErrTimedOut);
}

void VidEngine::stopRec()
{
    if (m_state != Recording || !d->rec) return;
    setState(Stopping);
    WD("Stop");
    TInt e = d->rec->Stop();
    WDQ("after Stop");
    GLOG("REC Stop -> " + errName(e));
    finishRec(e);
}

void VidEngine::finishRec(int err)
{
    const bool wasRecording = (m_state == Recording || m_state == Stopping);
    int ms = wasRecording ? (int)m_recClock.elapsed() : 0;
    d->recTimer->stop();
    if (d->rec) {
        if (m_state == Recording) { WD("Stop (finish)"); TInt e = d->rec->Stop(); GLOG("REC Stop (finish) -> " + errName(e)); }
        WD("Close"); d->rec->Close();
        WD("delete recorder"); delete d->rec; d->rec = 0;
        WDQ("after close");
    }
    QFileInfo fi(m_recPath);
    qint64 bytes = fi.exists() ? fi.size() : 0;
    if (!wasRecording && fi.exists() && bytes == 0) QFile::remove(m_recPath);       // nothing was recorded: no empty file left behind
    if (d->cam && optVf && !d->cam->ViewFinderActive()) startVf();
    if (d->cam) setState(Ready);
    // one line per attempt for the size / frame-rate probes (the real size and rate are read from the file on the PC)
    GLOG(QString("VPROBE mode %1 -> set %2 prepare %3 rec %4 : %5 B in %6 ms").arg(m_recCfg.mode.name()).arg(errName(m_setErr))
         .arg(m_setErr ? QString("-") : errName(m_prepErr)).arg(wasRecording ? errName(err) : QString("-")).arg(bytes).arg(ms));
    if (wasRecording) {
        GLOG(QString("REC done err=%1 %2 %3 B %4 s (%5 kbit/s average)").arg(errName(err)).arg(m_recPath).arg(bytes).arg(ms / 1000.0, 0, 'f', 1)
             .arg(ms > 0 ? bytes * 8 / ms : 0));
        emit recStopped(m_recPath, bytes, ms, err);
    } else {
        m_lastError = "record start " + errName(err);
        GLOG("REC start FAILED: " + errName(err));
        emit recStarted(err ? err : KErrGeneral);
    }
}

int VidEngine::recElapsedMs() const
{
    return m_state == Recording ? (int)m_recClock.elapsed() : 0;
}

int VidEngine::recAvailableSec()
{
    if (!d->rec || m_state != Recording) return -1;
    qint64 us = -1;
    WDQ("RecordTimeAvailable");
    TRAP_IGNORE(us = d->rec->RecordTimeAvailable().Int64());
    WDQ("after RecordTimeAvailable");
    return us < 0 ? -1 : (int)(us / 1000000);
}

// ------------------------------------------------------------------------------------------ engine: probe
void VidEngine::probeCamera() {}

void VidEngine::probeRecorder(const QString &) { emit probeDone(); }

void VidEngine::probeNext() {}

void VidEngine::probeEnd() { m_probing = false; }
