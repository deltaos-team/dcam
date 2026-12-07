// ΔOS Video - native engine: CCamera (viewfinder, settings) + CVideoRecorderUtility on the camera handle (recording).
#ifndef VIDENGINE_H
#define VIDENGINE_H

#include <QObject>
#include <QImage>
#include <QSize>
#include <QRect>
#include <QList>
#include <QString>
#include <QStringList>
#include "gosclock.h"

class VidEnginePriv;

struct VidMode {
    int w, h, fps;
    bool operator==(const VidMode &o) const { return w == o.w && h == o.h && fps == o.fps; }
    QString name() const { return QString("%1x%2@%3").arg(w).arg(h).arg(fps); }
    QString label() const { return (w == 1440 && h == 1088) ? QString("4:3 %1").arg(fps) : QString("%1p%2").arg(h == 1088 ? 1080 : h).arg(fps); }
};

// one complete recorder set-up (what Prepare is asked for). audio: 0 off, 1 AAC, 2 AMR. vbitrate = normal bitrate,
// hiBitrate = a higher one the probe also saw accepted (0 = none). fmtUid = MMF record format (0 = the controller's MP4).
struct VidCfg {
    VidMode mode; QString vtype; int vbitrate; int audio; int abitrate; int fmtUid; int hiBitrate; QString tag;
    VidCfg() : vbitrate(0), audio(0), abitrate(0), fmtUid(0), hiBitrate(0) { mode.w = mode.h = mode.fps = 0; }
    QString toString() const;
    static bool fromString(const QString &s, VidCfg *c);
};

class VidEngine : public QObject
{
    Q_OBJECT
public:
    enum State { Closed = 0, Opening, Ready, Preparing, Recording, Stopping, Failed };

    explicit VidEngine(QObject *parent = 0);
    ~VidEngine();

    State state() const { return m_state; }
    QString lastError() const { return m_lastError; }

    // knobs (set before open / before a recording); all logged
    int optPriority;            // CCamera::New2L priority
    int optCamIndex;
    bool optVf;                 // bitmap viewfinder on/off
    bool optVfWhileRec;         // keep the bitmap viewfinder running while recording
    int optCtrlUid, optFmtUid;  // 0 = found by the probe / defaults
    int optCaf;                 // continuous AF while the camera is up: -1 leave, 0 off, 1 on
    int optStab;                // video stabilisation: -1 leave, 0 off, 1 auto
    int optRecPriority, optRecPref;                 // CVideoRecorderUtility::NewL priority / preference (0 = defaults)
    QSize vfRequest;
    // ΔCam additions: direct viewfinder (RWindowBase* + screen rect) and microphone gain (percent of max, -1 leave)
    bool optDirect;
    void *directWindow;
    QRect directRect;
    int micGainPct;
    bool vfDirect() const { return m_vfDirect; }

    void open();                // asynchronous; stateChanged(Ready|Failed) follows
    void close();               // stops and finalises a running recording first

    // camera settings: stored always, applied when the camera is up
    void setEv(int step);
    void setWb(int wb);
    void setImageAdjust(int sharp, int contrast, int saturation);
    void setLight(bool on);     // LED video light (CCamera::EFlashVideoLight)
    void setIso(int iso);       // 0 = auto, else manual ISO (CCameraAdvancedSettings::SetISORateL); logged with what the driver says
    QString ndQuery();          // ND filter through the hidden AdvancedSettings5 interface (as the photo app)
    int ndSet(int mode);
    void setZoom(int z);        // 0..maxZoom (digital zoom factor index)
    int zoom() const { return m_zoom; }
    int maxZoom() const { return m_maxZoom; }
    QList<int> evSteps() const { return m_evSteps; }
    bool lightSupported() const { return (m_flashModes & 0x80) != 0; }
    void startAf();             // afDone(bool) follows
    void cancelAf();

    // recording. bitrate in bit/s, audio on/off. recStarted(err) then (on stop / error) recStopped(path, bytes, ms, err)
    bool startRec(const QString &path, const VidCfg &cfg, int bitrate, bool audio, qint64 maxBytes);
    static VidCfg stockCfg(const VidMode &m);    // the stock camcorder quality set for that size (imaging configuration of the 808)
    void stopRec();
    int recElapsedMs() const;
    int recAvailableSec();      // controller's RecordTimeAvailable, -1 unknown

    // probe: camera part is synchronous, recorder part asynchronous (probeDone follows). Everything logged as VPROBE.
    void probeCamera();
    void probeRecorder(const QString &tmpPath);
    void setWatchdogSec(int sec);
    bool probing() const { return m_probing; }
    QList<VidCfg> cfgsOk() const { return m_cfgOk; }
    QString probeSummary() const { return m_probeSummary.join(" | "); }
    QList<VidMode> cameraModes() const { return m_camModes; }     // sizes x rates the camera enumerates for video

    const QImage &frame() const { return m_frame; }
    int frameCount() const { return m_frames; }

signals:
    void stateChanged(int state);
    void frameReady();
    void afDone(bool ok);
    void recStarted(int err);
    void recStopped(const QString &path, qint64 bytes, int ms, int err);
    void probeDone();

private slots:
    void onPowered();
    void onOpenTimeout();
    void onAfTimeout();
    void onLost();
    void onAsyncFail();
    void onVfWatch();
    void recOpened();           // queued from MvruoOpenComplete
    void recPrepared();         // queued from MvruoPrepareComplete
    void recCompleted();        // queued from MvruoRecordComplete (recording ended by itself)
    void onRecTimeout();
    void probeNext();
    void onBeat();

private:
    friend class VidEnginePriv;
    void setState(State s);
    void fail(const QString &what, int err);
    void applyAll();
    bool startVf();
    void teardown();
    void finishRec(int err);    // Close, delete the utility, report
    void probeEnd();
    int configureRecorder(const VidCfg &c, int bitrate, bool audio, const char *tag);    // error of the frame size setter

    bool m_vfDirect;
    VidEnginePriv *d;
    State m_state;
    QString m_lastError;
    QList<int> m_evSteps;
    unsigned m_flashModes, m_wbModes;
    int m_maxZoom, m_ev, m_wb, m_sharp, m_contrast, m_sat, m_zoom, m_iso, m_setErr, m_prepErr;
    bool m_light;
    QImage m_frame;
    int m_frames, m_vfLastFrames, m_vfRestarts;
    bool m_afPending;
    QString m_failWhat; int m_failErr;
    // recording
    QString m_recPath; VidCfg m_recCfg; int m_recBitrate; bool m_recAudio; qint64 m_recMax;
    int m_cbErr;
    GosClock m_recClock, m_recLatency;
    // probe
    bool m_probing; int m_probeIdx; QList<VidCfg> m_probeCand, m_cfgOk; QList<int> m_probeRes; QList<VidMode> m_camModes; QString m_probeTmp;
    QStringList m_probeSummary;
};

#endif
