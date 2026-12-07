// ΔCam - remote camera server (port of the GOS Camera v0.7 "remote" server). TCP 7809, one client, text command lines,
// one-line "OK ..."/"ERR ..." replies, binary replies "OK BIN <len> <meta>\n" + <len> bytes. Opt-in: dcam.ini server=1.
// Lives inside DCamWindow, so it listens only while ΔCam runs. Runs in the UI event loop; preview JPEG encode in a thread.
#ifndef REMOTE_H
#define REMOTE_H
#include <QObject>
#include <QThread>
#include <QMutex>
#include <QWaitCondition>
#include <QByteArray>
#include <QImage>
#include <QString>
#include <QStringList>
#include <QElapsedTimer>

class QTcpServer;
class QTcpSocket;
class QTimer;
class DCamWindow;

class PreviewEncoder : public QThread
{
    Q_OBJECT
public:
    explicit PreviewEncoder(QObject *parent = 0);
    ~PreviewEncoder();
    void submit(const QImage &img, int seq, int quality);   // newest wins
signals:
    void encoded(const QByteArray &jpeg, int w, int h, int seq);
protected:
    void run();
private:
    QMutex m_mutex; QWaitCondition m_cond;
    QImage m_img; int m_seq, m_q; bool m_have, m_quit;
};

class RemoteServer : public QObject
{
    Q_OBJECT
public:
    enum { Port = 7809 };
    explicit RemoteServer(DCamWindow *win);
    ~RemoteServer();
    bool start();
    void stop();
    // hooks from the window
    void frameArrived();
    void afResult(bool ok);
    void captureResult(const QString &path, int bytes, int err);
    void cameraState(int st);
private slots:
    void onNewConnection();
    void onReadyRead();
    void onDisconnected();
    void onPendingTimeout();
    void onEncoded(const QByteArray &jpeg, int w, int h, int seq);
private:
    enum Pending { PNone = 0, PPreviewWait, PPreviewEncode, PAf, PShoot, PRes };
    bool clientConnected() const;
    void dropClient();
    void pump();
    void exec(const QString &line);
    void reply(const QString &line);
    void replyBin(const QString &meta, const QByteArray &data);
    void finish();
    void startPreviewEncode();
    QString statusJson() const;

    DCamWindow *w;
    QTcpServer *m_srv;
    QTcpSocket *m_cli;
    QByteArray m_in;
    QStringList m_queue;
    int m_pending;
    QTimer *m_timer;
    PreviewEncoder *m_enc;
    int m_prevMaxW, m_lastSeq;
    QString m_lastFile;
    QElapsedTimer m_lastRx;
};
#endif
