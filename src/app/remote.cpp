// ΔCam - remote camera server, see remote.h. Protocol compatible with the GOS Camera v0.7 server and CamClient.java.
#include "remote.h"
#include "dcamwindow.h"
#include "camengine.h"
#include "looks.h"
#include "camsys.h"
#include "glog.h"
#include "hostpath.h"
#include <QTcpServer>
#include <QTcpSocket>
#include <QHostAddress>
#include <QTimer>
#include <QFile>
#include <QFileInfo>
#include <QDir>
#include <QDateTime>
#include <QBuffer>
#include <QMutexLocker>

#define RC_VERSION "0.9.1"

// ------------------------------------------------------------------------------------------ preview encoder thread
PreviewEncoder::PreviewEncoder(QObject *parent) : QThread(parent), m_seq(0), m_q(60), m_have(false), m_quit(false)
{
    setStackSize(64 * 1024);
}

PreviewEncoder::~PreviewEncoder()
{
    { QMutexLocker l(&m_mutex); m_quit = true; m_cond.wakeAll(); }
    wait(5000);
}

void PreviewEncoder::submit(const QImage &img, int seq, int quality)
{
    {
        QMutexLocker l(&m_mutex);
        m_img = img; m_seq = seq; m_q = quality; m_have = true;
        m_cond.wakeAll();
    }
    if (!isRunning()) start(QThread::LowPriority);
}

void PreviewEncoder::run()
{
    for (;;) {
        QImage img; int seq, q;
        {
            QMutexLocker l(&m_mutex);
            while (!m_have && !m_quit) m_cond.wait(&m_mutex);
            if (m_quit) return;
            img = m_img; seq = m_seq; q = m_q; m_have = false; m_img = QImage();
        }
        QByteArray jpeg;
        QBuffer buf(&jpeg);
        buf.open(QIODevice::WriteOnly);
        if (!img.save(&buf, "JPG", q)) jpeg.clear();
        buf.close();
        emit encoded(jpeg, img.width(), img.height(), seq);
    }
}

// ------------------------------------------------------------------------------------------ helpers
static QString jsonStr(const QString &s)
{
    QString o = s;
    o.replace('\\', "\\\\").replace('"', "\\\"");
    return "\"" + o + "\"";
}

// ------------------------------------------------------------------------------------------ server
RemoteServer::RemoteServer(DCamWindow *win) : QObject(win), w(win), m_srv(0), m_cli(0), m_pending(PNone), m_prevMaxW(320), m_lastSeq(-1)
{
    m_timer = new QTimer(this); m_timer->setSingleShot(true);
    connect(m_timer, SIGNAL(timeout()), this, SLOT(onPendingTimeout()));
    m_enc = new PreviewEncoder(this);
    connect(m_enc, SIGNAL(encoded(QByteArray,int,int,int)), this, SLOT(onEncoded(QByteArray,int,int,int)));
    m_lastRx.start();
}

RemoteServer::~RemoteServer() { stop(); }

bool RemoteServer::clientConnected() const { return m_cli && m_cli->state() == QAbstractSocket::ConnectedState; }

bool RemoteServer::start()
{
    if (m_srv && m_srv->isListening()) return true;
    if (!m_srv) {
        m_srv = new QTcpServer(this);
        connect(m_srv, SIGNAL(newConnection()), this, SLOT(onNewConnection()));
    }
    if (!m_srv->listen(QHostAddress::Any, Port)) { GLOG("REMOTE listen failed: " + m_srv->errorString()); return false; }
    GLOG(QString("REMOTE listening on %1").arg((int)Port));
    return true;
}

void RemoteServer::stop()
{
    dropClient();
    if (m_srv && m_srv->isListening()) m_srv->close();
}

void RemoteServer::onNewConnection()
{
    while (m_srv && m_srv->hasPendingConnections()) {
        QTcpSocket *s = m_srv->nextPendingConnection();
        if (!s) break;
        if (clientConnected() && m_lastRx.elapsed() < 10000) {   // one live client at a time
            s->write("ERR busy\n");
            s->disconnectFromHost();
            connect(s, SIGNAL(disconnected()), s, SLOT(deleteLater()));
            continue;
        }
        dropClient();
        m_cli = s;
        m_in.clear(); m_queue.clear(); m_pending = PNone; m_lastSeq = -1;
        connect(s, SIGNAL(readyRead()), this, SLOT(onReadyRead()));
        connect(s, SIGNAL(disconnected()), this, SLOT(onDisconnected()));
        s->setSocketOption(QAbstractSocket::LowDelayOption, 1);
        m_lastRx.restart();
        reply(QString("OK doscam %1 remote").arg(RC_VERSION));
    }
}

void RemoteServer::onDisconnected()
{
    if (sender() == m_cli) dropClient();
}

void RemoteServer::dropClient()
{
    if (!m_cli) return;
    QTcpSocket *s = m_cli;
    m_cli = 0;
    m_timer->stop();
    m_pending = PNone; m_queue.clear(); m_in.clear();
    s->disconnect(this);
    s->abort();
    s->deleteLater();
}

void RemoteServer::onReadyRead()
{
    if (!m_cli) return;
    m_lastRx.restart();
    m_in += m_cli->readAll();
    if (m_in.size() > 65536) { dropClient(); return; }
    int nl;
    while ((nl = m_in.indexOf('\n')) >= 0) {
        QString line = QString::fromUtf8(m_in.left(nl).constData()).trimmed();
        m_in.remove(0, nl + 1);
        if (!line.isEmpty()) m_queue << line;
        if (m_queue.size() > 64) { dropClient(); return; }
    }
    pump();
}

void RemoteServer::pump()
{
    while (m_cli && m_pending == PNone && !m_queue.isEmpty()) exec(m_queue.takeFirst());
}

void RemoteServer::reply(const QString &line)
{
    if (!m_cli) return;
    m_cli->write(line.toUtf8() + "\n");
    m_cli->flush();
}

void RemoteServer::replyBin(const QString &meta, const QByteArray &data)
{
    if (!m_cli) return;
    m_cli->write(QString("OK BIN %1 %2\n").arg(data.size()).arg(meta).toUtf8());
    m_cli->write(data);
    m_cli->flush();
}

void RemoteServer::finish()
{
    m_timer->stop();
    m_pending = PNone;
    QTimer::singleShot(0, this, SLOT(onReadyRead()));
}

QString RemoteServer::statusJson() const
{
    CamEngine *e = w->m_cam;
    const char *st = "closed";
    switch (e->state()) {
    case CamEngine::Ready: st = "ready"; break;
    case CamEngine::Capturing: st = "capturing"; break;
    case CamEngine::Failed: st = "failed"; break;
    default: st = "closed"; break;
    }
    QSize cs = e->captureSize();
    QStringList sl; QList<QSize> sz = e->sizes();
    for (int i = 0; i < sz.size(); i++) sl << QString("\"%1x%2\"").arg(sz[i].width()).arg(sz[i].height());
    int chg = 0;
    const qint64 fb = camFreeBytes('E');
    return QString("{\"state\":\"%1\",\"size\":\"%2x%3\",\"sizes\":[%4],\"iso\":%5,\"ev\":%6,\"wb\":%7,\"flash\":%8,\"scene\":%9,")
            .arg(st).arg(cs.width()).arg(cs.height()).arg(sl.join(",")).arg(w->m_iso).arg(w->m_ev).arg(w->m_wb).arg(w->m_flash).arg(w->m_scene)
         + QString("\"focus\":%1,\"aflight\":0,\"drive\":%2,\"mode\":%3,\"lut\":%4,\"hdrPending\":0,\"lutPending\":%5,\"lastFile\":%6,\"freeMB\":%7,")
            .arg(w->m_focus).arg(w->m_mode).arg(w->m_mode).arg(jsonStr(w->m_looks->current())).arg(w->m_switching ? 1 : 0)
            .arg(jsonStr(m_lastFile)).arg(fb < 0 ? -1 : (int)(fb / (1024 * 1024)))
         + QString("\"battery\":%1,\"app\":\"DCam %2\"}").arg(camBatteryPct(&chg)).arg(DCAM_VERSION);
}

void RemoteServer::startPreviewEncode()
{
    const QImage &img = w->m_cam->frame();
    if (img.isNull() || img.width() < 16) { reply("ERR no frame"); finish(); return; }
    const int dw = qMin(img.width(), m_prevMaxW) & ~1;
    QImage small = img.scaledToWidth(dw, Qt::FastTransformation);
    if (small.format() != QImage::Format_RGB32) small = small.convertToFormat(QImage::Format_RGB32);
    m_lastSeq = w->m_cam->frameCount();
    m_pending = PPreviewEncode;
    m_timer->start(4000);
    m_enc->submit(small, m_lastSeq, 60);
}

void RemoteServer::onEncoded(const QByteArray &jpeg, int pw, int ph, int seq)
{
    if (m_pending != PPreviewEncode || !m_cli) return;
    if (jpeg.isEmpty()) reply("ERR encode");
    else replyBin(QString("jpeg %1x%2 seq=%3").arg(pw).arg(ph).arg(seq), jpeg);
    finish();
}

void RemoteServer::frameArrived()
{
    if (m_pending == PPreviewWait && m_cli) { m_timer->stop(); startPreviewEncode(); }
}

void RemoteServer::afResult(bool ok)
{
    if (m_pending != PAf) return;
    reply(ok ? "OK locked" : "OK failed");
    finish();
}

void RemoteServer::captureResult(const QString &path, int bytes, int err)
{
    if (err == 0) m_lastFile = path;
    if (m_pending != PShoot) return;
    if (err == 0) {
        QSize d = w->m_cam->deliveredSize();
        if (!d.isValid()) d = w->m_cam->captureSize();
        reply(QString("OK %1 %2 %3x%4").arg(path).arg(bytes).arg(d.width()).arg(d.height()));
    } else reply("ERR capture " + errName(err));
    finish();
}

void RemoteServer::cameraState(int st)
{
    if (m_pending == PRes) {
        if (st == CamEngine::Ready) { QSize c = w->m_cam->captureSize(); reply(QString("OK %1x%2").arg(c.width()).arg(c.height())); finish(); }
        else if (st == CamEngine::Failed) { reply("ERR open " + w->m_cam->lastError()); finish(); }
    } else if ((m_pending == PAf || m_pending == PShoot) && (st == CamEngine::Closed || st == CamEngine::Failed)) {
        reply("ERR camera closed");
        finish();
    }
}

void RemoteServer::onPendingTimeout()
{
    switch (m_pending) {
    case PPreviewWait: startPreviewEncode(); return;        // no new frame in 300 ms: resend the current one
    case PNone: return;
    default: reply("ERR timeout"); break;
    }
    finish();
}

void RemoteServer::exec(const QString &line)
{
    QStringList a = line.split(' ', QString::SkipEmptyParts);
    if (a.isEmpty()) return;
    const QString c = a[0].toLower();
    CamEngine *e = w->m_cam;
    const bool ready = !w->isVideo() && e->state() == CamEngine::Ready && !w->m_switching;
    const bool busy = w->m_burstLeft > 0 || w->m_lapseOn || w->m_count > 0 || w->m_switching || w->m_looks->busy();

    if (c == "status") { reply("OK " + statusJson()); }
    else if (c == "preview") {
        m_prevMaxW = a.size() >= 2 ? qBound(64, a[1].toInt(), 640) : 320;
        // the direct viewfinder (ini vf=direct, default) draws straight to the screen: no frames reach Qt -> ERR no frame
        if (e->frame().isNull() || e->frameCount() <= 0 || !(e->state() == CamEngine::Ready || e->state() == CamEngine::Capturing)) { reply("ERR no frame"); return; }
        if (e->frameCount() != m_lastSeq) startPreviewEncode();
        else { m_pending = PPreviewWait; m_timer->start(300); }
    }
    else if (c == "set" && a.size() >= 3) {
        const QString k = a[1].toLower();
        bool ok = false;
        const int n = a[2].startsWith("0x") ? a[2].mid(2).toInt(&ok, 16) : a[2].toInt(&ok);
        if (busy) { reply("ERR busy"); return; }
        if (!ok) { reply("ERR bad key or value"); return; }
        if (k == "iso") { w->m_iso = n; e->setIso(n); }
        else if (k == "ev") { w->m_ev = n; e->setEv(n); }
        else if (k == "wb") { w->m_wb = n; e->setWb(n); }
        else if (k == "flash") { w->m_flash = n; e->setFlash(n); }
        else if (k == "scene") { w->m_scene = n; if (w->m_mode != DCamWindow::MNight) e->setScene(n); }
        else if (k == "focus") { w->m_focus = n; e->setFocusRange(n); }
        else if (k == "zoom") { e->setZoom(qBound(0, n, e->maxDigitalZoom())); }
        else if (k == "jpegq") { e->setJpegQuality(qBound(1, n, 100)); }
        else if (k == "sound") { w->m_sound = n ? 1 : 0; }
        else if (k == "aflight") { e->setAfLight(n ? 2 : 0); }
        else { reply("ERR bad key or value"); return; }
        w->saveSettings();
        w->dirtyAll();
        reply("OK");
    }
    else if (c == "res" && a.size() >= 2) {
        QStringList wh = a[1].toLower().split('x');
        QSize want = wh.size() == 2 ? QSize(wh[0].toInt(), wh[1].toInt()) : QSize();
        if (busy) { reply("ERR busy"); return; }
        if (w->isVideo()) { reply("ERR video mode"); return; }
        if (!want.isValid() || want.width() <= 0 || (!e->sizes().isEmpty() && !e->sizes().contains(want))) { reply("ERR bad size"); return; }
        if (ready && want == e->captureSize()) { reply(QString("OK %1x%2").arg(want.width()).arg(want.height())); return; }
        if (!w->m_fg) { reply("ERR not in foreground"); return; }
        m_pending = PRes; m_timer->start(30000);
        e->close();
        e->open(want);          // keeps the direct viewfinder window/rect set by openEngine()
    }
    else if (c == "af") {
        // region AF is not offered by this camera: the optional point is ignored (as in GOS Camera)
        if (!ready || busy) { reply("ERR not ready"); return; }
        m_pending = PAf; m_timer->start(6000);
        w->startAf(w->vfRect().center());
    }
    else if (c == "shoot") {
        if (!ready || busy) { reply("ERR not ready"); return; }
        QString path;
        QDir().mkpath(HP("E:/DCIM/DCam"));
        do { w->m_fileNo++; path = QString(HP("E:/DCIM/DCam/DCM_%1.jpg")).arg(w->m_fileNo, 4, 10, QChar('0')); } while (QFile::exists(path));
        m_pending = PShoot; m_timer->start(60000);
        if (!e->capture(path)) { reply("ERR capture refused"); finish(); return; }
        w->m_shutFrame = 1; w->m_anim->start(); w->update(w->vfRect());
    }
    else if (c == "hdr") { reply("ERR hdr not supported"); }     // ΔCam has no HDR bracket/merge
    else if (c == "get" && a.size() >= 4) {
        bool ok1 = false, ok2 = false;
        qint64 off = a[a.size() - 2].toLongLong(&ok1); int len = a[a.size() - 1].toInt(&ok2);
        QString path = QStringList(a.mid(1, a.size() - 3)).join(" ");
        if (!ok1 || !ok2 || off < 0 || len < 0 || len > 262144) { reply("ERR bad range"); return; }
        QFile f(path);
        if (!f.open(QIODevice::ReadOnly)) { reply("ERR cannot open"); return; }
        const qint64 size = f.size();
        QByteArray d;
        if (off < size && len > 0) { f.seek(off); d = f.read(len); }
        replyBin(QString("eof=%1").arg(off + d.size() >= size ? 1 : 0), d);
    }
    else if (c == "stat" && a.size() >= 2) {
        QFileInfo fi(line.mid(line.indexOf(' ') + 1).trimmed());
        if (!fi.exists()) reply("ERR not found");
        else reply(QString("OK %1 %2").arg(fi.size()).arg(fi.lastModified().toTime_t()));
    }
    else if (c == "list" && a.size() >= 2) {
        QDir dir(line.mid(line.indexOf(' ') + 1).trimmed());
        if (!dir.exists()) { reply("ERR not found"); return; }
        QFileInfoList l = dir.entryInfoList(QDir::Dirs | QDir::Files | QDir::NoDotAndDotDot, QDir::Name);
        QByteArray text;
        for (int i = 0; i < l.size(); i++)
            text += (l[i].isDir() ? QString("D %1\n").arg(l[i].fileName()) : QString("F %1 %2\n").arg(l[i].size()).arg(l[i].fileName())).toUtf8();
        replyBin("text", text);
    }
    else if (c == "bye") { reply("OK bye"); if (m_cli) { m_cli->flush(); m_cli->disconnectFromHost(); } }
    else reply("ERR unknown");
}
