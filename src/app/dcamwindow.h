// ΔCam - the camera of ΔOS on the Nokia 808 PureView. One window, several "surfaces":
// main (viewfinder + quick bar + rail), looks carousel, manual panel (slides over the viewfinder), modes screen, video screen.
#ifndef DCAMWINDOW_H
#define DCAMWINDOW_H
#include <QWidget>
#include <QImage>
#include <QPoint>
#include <QRect>
#include <QString>
#include <QStringList>
#include "gosclock.h"

#define DCAM_VERSION "0.9.3 beta"

class CamEngine;
class VidEngine;
class Looks;
class QTimer;
class RemoteServer;

class DCamWindow : public QWidget
{
    Q_OBJECT
public:
    explicit DCamWindow(bool direct, QWidget *parent = 0);
    void hwKey(int scan, bool down);
    void setForeground(bool fg);
    static GosClock *startClock;

protected:
    void paintEvent(QPaintEvent *);
    void mousePressEvent(QMouseEvent *);
    void mouseMoveEvent(QMouseEvent *);
    void mouseReleaseEvent(QMouseEvent *);

private slots:
    void openEngine();
    void onCamState(int);
    void onVidState(int);
    void onFrame();
    void onAfDone(bool);
    void onCaptured(const QString &path, int bytes, int err, int ms);
    void onRecStarted(int err);
    void onRecStopped(const QString &path, qint64 bytes, int ms, int err);
    void onLookApplied(const QString &id, int err);
    void onAnim();
    void onCountdown();
    void onLapse();
    void onTick();
    void burstNext();
    void autoStep();
    void msgClear();

public:
    enum Surface { SMain = 0, SLooks, SModes, SVideo };
    enum Mode { MPhoto = 0, MVideo, MNight, MBurst, MLapse, MZoom, MCount };

private:
    friend class RemoteServer;     // v0.9.1: remote camera server (dcam.ini server=1)
    RemoteServer *m_remote;
    // ---- state
    bool m_direct;                  // viewfinder straight to the display (ini vf=direct, default)
    CamEngine *m_cam;
    VidEngine *m_vid;
    Looks *m_looks;
    Surface m_surf;
    int m_mode;
    bool m_manual;                  // manual panel out
    int m_manualAnim;               // 0..3 frames of the slide
    bool m_fg, m_keys;
    int m_keyH[4];
    // photo settings
    int m_flash, m_timer, m_aspect, m_iso, m_scene, m_ev, m_wb, m_focus, m_burstN, m_lapseSec, m_zoomStep, m_sound;
    QString m_photoLook;
    // video settings
    int m_vfps, m_vbr, m_vcine, m_vflat, m_vmic, m_vres, m_vlight;
    // runtime
    int m_af;                       // 0 idle, 1 focusing, 2 locked, 3 failed
    QPoint m_afPt;
    bool m_shootAfterAf, m_halfDown;
    int m_fileNo, m_vidNo, m_shots;
    int m_burstLeft;
    bool m_lapseOn; int m_lapseCount;
    int m_count;                    // self-timer seconds left, 0 = none
    int m_shutFrame;                // 0 none, 1..5 the Δ shutter frames
    QString m_msg;
    qint64 m_free; int m_bat, m_batChg; int m_lastBytes;
    bool m_switching;               // closing camera -> switching look -> opening
    QString m_wantLook;
    int m_lookScroll, m_lookSel;
    // touch
    QPoint m_press, m_last; int m_pressId; bool m_drag; int m_scroll0;
    // caches
    QImage m_rail, m_bar, m_strip;
    bool m_railDirty, m_barDirty, m_stripDirty;
    QTimer *m_anim, *m_countT, *m_lapseT, *m_tick, *m_msgT, *m_autoT;
    GosClock m_recClock;
    bool m_firstPaintLogged, m_readyLogged;
    QStringList m_auto; int m_autoPos, m_autoWait;
    bool m_triedBaseline;           // v0.1.1: the open with the stock levers failed once -> plain open (as the bridge)

    // ---- helpers
    QRect vfRect() const { return QRect(0, 0, 480, 360); }
    bool isVideo() const { return m_mode == MVideo; }
    bool camLive() const;
    QString wantedLook() const;
    void ensureLook();
    void closeEngines();
    QSize resFor() const;
    void loadSettings();
    void saveSettings();
    void applyPhotoSettings();
    void captureKeys(bool on);
    void setMsg(const QString &s);
    void refreshInfo();
    void dirtyAll() { m_railDirty = m_barDirty = true; update(); }
    // actions
    void shutter();
    void shootNow();
    void captureOne();
    void startAf(const QPoint &pt);
    void toggleRec();
    void setMode(int m);
    void openSurface(Surface s);
    void barTap(int slot);
    void manualStep(int row, int dir);
    void videoTap(const QPoint &pt);
    void modesTap(const QPoint &pt);
    void looksTap(const QPoint &pt);
    void pickLook(int idx);
    void autoCmd(const QString &line);
    void grab(const QString &path);
    // drawing
    void drawVf(QPainter &p);
    void drawOverlays(QPainter &p);
    void buildRail();
    void buildBar();
    void buildStrip();
    void drawManual(QPainter &p);
    void drawLooks(QPainter &p);
    void drawModes(QPainter &p);
    void drawVideo(QPainter &p);
    QString manualLabel(int row) const;
    QString manualValue(int row) const;
    QString barLabel(int slot) const;
    QString barValue(int slot) const;
    int barIcon(int slot) const;
};
#endif
