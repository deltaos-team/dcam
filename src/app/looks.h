// ΔCam - colour looks of the camera, provided by the optional ΔCam Looks pack.
// The list is dynamic: every folder of the looks directory is a look (info.txt: line 1 = name, line 2 = description).
// A look is applied at the next sensor power-on, so the window closes the camera, switches, and opens it again.
#ifndef LOOKS_H
#define LOOKS_H
#include <QObject>
#include <QImage>
#include <QList>
#include <QString>

class QTimer;
class LookRunPriv;

struct Look {
    QString id, name, desc;
    bool hasPreview;
    QImage thumb;           // 160x90 (preview.jpg or the ΔOS stub), loaded on demand
    bool thumbLoaded;
    Look() : hasPreview(false), thumbLoaded(false) {}
};

class Looks : public QObject
{
    Q_OBJECT
public:
    explicit Looks(QObject *parent = 0);
    ~Looks();
    void scan();                            // folder list + info.txt (cheap; thumbnails stay unloaded)
    void loadThumbs();                      // decode every preview.jpg once
    int count() const { return m_list.size(); }
    const Look &at(int i) const { return m_list[i]; }
    int indexOf(const QString &id) const;
    QString current() const { return m_current; }
    QString nameOf(const QString &id) const;
    bool busy() const { return m_busy; }
    // starts the switch; applied(id, err) follows (err 0 = published). The camera must be closed before.
    bool apply(const QString &id);
    static QImage stub(const QString &id, int w, int h);
signals:
    void applied(const QString &id, int err);
private slots:
    void poll();
private:
    QList<Look> m_list;
    QString m_current, m_pending;
    bool m_busy;
    QTimer *m_poll;
    LookRunPriv *d;
    int m_pollMs;
};
#endif
