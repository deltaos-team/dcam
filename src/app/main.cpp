// ΔCam for Nokia 808 PureView - entry point.
#include <QApplication>
#include <QSymbianEvent>
#include <QSettings>
#include <QFontDatabase>
#include <QFile>
#include <QStringList>
#include "dcamwindow.h"
#include "glog.h"
#include "gosclock.h"
#include "hostpath.h"
#include <w32std.h>


extern QString g_famReg, g_famBold;

class DcApp : public QApplication
{
public:
    DcApp(int &argc, char **argv) : QApplication(argc, argv), win(0) {}
    DCamWindow *win;
protected:
    bool symbianEventFilter(const QSymbianEvent *event)
    {
        if (win && event->type() == QSymbianEvent::WindowServerEvent) {
            const TWsEvent *we = event->windowServerEvent();
            if (we) {
                switch (we->Type()) {
                case EEventKeyDown: win->hwKey(we->Key()->iScanCode, true); break;
                case EEventKeyUp:   win->hwKey(we->Key()->iScanCode, false); break;
                case EEventFocusLost:   win->setForeground(false); break;
                case EEventFocusGained: win->setForeground(true); break;
                default: break;
                }
            }
        }
        return false;
    }
};

// UI font, shipped in the app's own private folder on the drive it was installed to
static void loadFonts()
{
    static const char *dirs[3] = { "C:/private/E0DC0A01/fonts", "E:/private/E0DC0A01/fonts", "F:/private/E0DC0A01/fonts" };
    for (int d = 0; d < 3 && g_famReg.isEmpty(); d++) {
        QString r = QString("%1/DeltaGrid-Vector-Regular.ttf").arg(dirs[d]), b = QString("%1/DeltaGrid-Vector-Bold.ttf").arg(dirs[d]);
        if (!QFile::exists(r)) continue;
        int id = QFontDatabase::addApplicationFont(r);
        if (id >= 0) g_famReg = QFontDatabase::applicationFontFamilies(id).value(0);
        id = QFontDatabase::addApplicationFont(b);
        if (id >= 0) { QString f = QFontDatabase::applicationFontFamilies(id).value(0); if (f != g_famReg) g_famBold = f; }
    }
}

int main(int argc, char *argv[])
{
    static GosClock clk; clk.start();
    DCamWindow::startClock = &clk;
    GLOG(QString("DCam v%1 starting").arg(DCAM_VERSION));
    bool direct = true;
    {
        QSettings s(HP("E:/DCam/dcam.ini"), QSettings::IniFormat);
        QApplication::setGraphicsSystem(s.value("gfx", "raster").toString());
        direct = s.value("vf", "direct").toString() != "bitmap";
    }
    DcApp app(argc, argv);
    GLOG(QString("STARTUP QApplication at %1 ms").arg(clk.elapsed()));
    loadFonts();
    GLOG(QString("STARTUP fonts '%1' / '%2' at %3 ms").arg(g_famReg).arg(g_famBold).arg(clk.elapsed()));
    DCamWindow w(direct);
    if (direct) w.setAttribute(Qt::WA_TranslucentBackground, true);   // the direct viewfinder shows through our transparent pixels
    w.setAttribute(Qt::WA_LockLandscapeOrientation, true);
    app.win = &w;
    w.showFullScreen();
    GLOG(QString("STARTUP window shown %1x%2 at %3 ms").arg(w.width()).arg(w.height()).arg(clk.elapsed()));
    int rc = app.exec();
    app.win = 0;
    GLOG(QString("exit rc=%1").arg(rc));
    return rc;
}
