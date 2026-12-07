// GOS Camera - native ECam engine (CCamera / MCameraObserver2), bitmap viewfinder, still capture.
#ifndef CAMENGINE_H
#define CAMENGINE_H

#include <QObject>
#include <QImage>
#include <QSize>
#include <QRect>
#include <QList>
#include <QString>
#include "gosclock.h"

class CamEnginePriv;

class CamEngine : public QObject
{
    Q_OBJECT
public:
    enum State { Closed = 0, Opening, Ready, Capturing, Failed };

    explicit CamEngine(QObject *parent = 0);
    ~CamEngine();

    State state() const { return m_state; }
    QString lastError() const { return m_lastError; }

    // options (set before open)
    bool optOrientOverride;     // MCameraUIOrientationOverride -> landscape CamSpecs (full-res sizes)
    bool optUseCaseHint;        // MCameraUseCaseHint::HintStillCaptureL before Reserve (stock behaviour)
    QSize vfRequest;            // viewfinder bitmap size to ask for
    // hypothesis knobs (goscam.ini / autotest "opt"): all logged at open
    int optOrientMode;          // -1 = first screen mode rotated 90 (stock), else screen-mode index
    bool optUsageOrient;        // CCameraUsageOrientation::SetCameraUsageOrientation(Landscape) before Reserve (stock lever A)
    int optAutoRot;             // -1 leave, 0/1 SetAutomaticStillRotationL
    int optPriority;            // New2L priority (stock -1, bridge 0)
    int optCamIndex;            // camera index (0 = main)
    int optHintIdx;             // -1 = index of the wanted size, else forced size index for the hint
    int optFormat;              // 0 = Exif if supported, else CCamera::TFormat bit (0x10 Jpeg, 0x20 Exif ...)
    int optSizeIdx;             // -1 = by wanted size, else forced size index for PrepareImageCaptureL
    bool optVf;                 // false = no viewfinder at all (bridge-style blind capture)
    bool optPrepareAfterVf;     // true = start viewfinder first, then prepare (known to give -18 on the 808)
    int optBurst;               // 0 leave; >0 SetDriveMode(burst)+SetBurstImages(n) before prepare (experiment)
    bool optVfGate;
    // ΔCam: direct (display) viewfinder. directWindow = RWindowBase* of the top-level window, directRect in screen pixels.
    bool optDirect;
    void *directWindow;
    QRect directRect;
    bool vfDirect() const { return m_vfDirect; }      // the running viewfinder is the direct one
    QRect directShown() const { return m_directShown; }
    bool restartVf() { return startVf(); }             // v0.7: stop the viewfinder for a moment when its frames starve Qt's event loop (default on)

    void open(const QSize &wantSize);   // asynchronous; stateChanged(Ready|Failed) follows
    void close();

    // capabilities, valid in Ready
    QList<QSize> sizes() const { return m_sizes; }
    QSize captureSize() const { return m_capSize; }
    QList<int> isoRates() const { return m_isoRates; }
    QList<int> evSteps() const { return m_evSteps; }
    unsigned flashModes() const { return m_flashModes; }
    unsigned wbModes() const { return m_wbModes; }
    unsigned sceneModes() const { return m_sceneModes; }
    unsigned focusRanges() const { return m_focusRanges; }
    int maxDigitalZoom() const { return m_maxZoom; }

    // settings: stored always, applied immediately when the camera is up (and again on every open)
    void setIso(int iso);               // 0 = auto
    void setEv(int step);               // value from evSteps() (EV x 100)
    // HDR series: apply this EV as soon as the current capture's image buffer arrives (before the file is written),
    // so the exposure settles while the file is being saved. Cleared by every capture end / teardown.
    void setEvAfterCapture(int step) { m_nextEv = step; m_hasNextEv = true; }
    void clearEvAfterCapture() { m_hasNextEv = false; }
    int msSinceEv() const;              // time since the last EV change was sent to the camera
    int ev() const { return m_ev; }     // EV step last sent to the camera
    int iso() const { return m_iso; }   // ISO last sent to the camera (0 = auto)
    void setWb(int wb);                 // CCamera::TWhiteBalance
    void setFlash(int flash);           // CCamera::TFlash: 0 off, 1 auto, 2 forced
    void setScene(int scene);           // CCamera::TExposure
    void setFocusRange(int range);      // CCameraAdvancedSettings::TFocusRange
    void setZoom(int z);                // 0..maxDigitalZoom
    void setJpegQuality(int q);
    void setImageAdjust(int sharp, int contrast, int saturation);   // -100..100, 0 = neutral
    void setAfLight(int mode);          // -1 leave, 0 off, 2 auto

    void startAf();                     // afDone(bool) follows (or timeout)
    void cancelAf();
    bool capture(const QString &path);  // captured(...) follows
    // ND filter (hidden custom interface 0x2003E147; slot order inferred from the firmware - experimental, autotest only)
    QString ndQuery();                  // "present=1 supported=0x.. current=0x.." or the reason it is unavailable
    int ndSet(int mode);                // 0x01 auto, 0x02 off, 0x20 on; returns the leave code

    // v0.6: capability probe (everything logged as "PROBE ..."/"MF probe ..."), manual focus, exposure readbacks
    void probe();
    QString expInfo();                  // "shutter=.. iso=.. ev=.. focusmode=.. focusdist=.."
    int supportedFocusModes() const { return m_focusModes; }
    void setFocusMode(int mode);        // CCameraAdvancedSettings::TFocusMode (1 auto, 2 fixed, 4 manual)
    void setFocusDistance(int d);
    int focusDistance();
    void setShutter(int v);             // experiments (autotest)
    void setExposureMode(int v);
    void setAeLock(int on);
    int afLightSupported() const { return m_afLightSup; }   // bit mask of TAFAssistantLight, -1 unknown
    int afLightReadback();              // current TAFAssistantLight or negative error
    int lastExpUs, lastIso, lastBias;   // EXIF of the last capture: exposure time (us), ISO, bias x100 (0 when absent)

    // v0.7: viewfinder off while the camera stays reserved and prepared (merge running, nobody at the controls)
    void setVfPaused(bool on);
    bool vfPaused() const { return m_vfPaused; }
    int vfGateTrips() const { return m_gateTrips; }
#ifndef Q_OS_SYMBIAN
    void hostState(State s) { setState(s); }            // build-host renders only
    void hostFrame(const QImage &img) { m_frame = img; m_frames++; emit frameReady(); }
#endif

    const QImage &frame() const { return m_frame; }
    int frameCount() const { return m_frames; }

signals:
    void stateChanged(int state);
    void frameReady();
    void afDone(bool ok);
    void captured(const QString &path, int bytes, int err, int ms);

private slots:
    void onPowered();
    void onOpenTimeout();
    void onAfTimeout();
    void onCaptureTimeout();
    void afterCapture();
    void onLost();
    void onVfWatch();
    void onAsyncFail();
    void onVfGate();
    void onVfGateRestart();

private:
    friend class CamEnginePriv;
    void setState(State s);
    void fail(const QString &what, int err);
    void applyAll();
    bool startVf();
    void teardown();

    CamEnginePriv *d;
    QSize m_delivered;
public:
    QSize deliveredSize() const { return m_delivered; }   // from the JPEG SOF marker of the last shot
private:
    State m_state;
    QString m_lastError;
    QList<QSize> m_sizes;
    QList<int> m_sizeIdx;
    QSize m_capSize, m_want;
    QList<int> m_isoRates, m_evSteps;
    unsigned m_flashModes, m_wbModes, m_sceneModes, m_focusRanges;
    int m_maxZoom;
    int m_iso, m_ev, m_wb, m_flash, m_scene, m_focusRange, m_zoom, m_jpegq, m_sharp, m_contrast, m_sat, m_afLight;
    QImage m_frame;
    int m_frames;
    bool m_afPending;
    int m_openSerial;
    int m_vfLastFrames, m_vfRestarts;
    QString m_failWhat; int m_failErr;
    int m_nextEv; bool m_hasNextEv;
    int m_focusModes, m_afLightSup;
    GosClock m_evClock;
    bool m_vfPaused;
    int m_gateTrips, m_gateRun;
    GosClock m_gateClock;
    bool m_vfDirect;
    QRect m_directShown;
};

#endif
