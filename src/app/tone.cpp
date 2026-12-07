#include "tone.h"
#include "glog.h"
#include <e32std.h>
#include <e32base.h>
#include <mdaaudiosampleplayer.h>

class TonePriv : public MMdaAudioPlayerCallback
{
public:
    TonePriv() : player(0), ok(false) {}
    CMdaAudioPlayerUtility *player;
    bool ok;
    void MapcInitComplete(TInt err, const TTimeIntervalMicroSeconds &)
    {
        ok = (err == KErrNone);
        if (ok && player) player->SetVolume(player->MaxVolume() / 2);
        GLOG(QString("TONE init %1 maxVolume=%2").arg(errName(err)).arg(player ? player->MaxVolume() : -1));
    }
    void MapcPlayComplete(TInt err) { if (err != KErrNone) GLOG("TONE play complete " + errName(err)); }
};

Tone::Tone() : d(new TonePriv) {}

Tone::~Tone()
{
    if (d->player) { d->player->Stop(); d->player->Close(); delete d->player; }
    delete d;
}

bool Tone::ready() const { return d->ok; }

void Tone::prepare(const QString &path)
{
    if (d->player) return;
    QString native = path; native.replace(QChar('/'), QChar(0x5c));
    TPtrC16 p(reinterpret_cast<const TUint16 *>(native.utf16()), native.length());
    TRAPD(e, d->player = CMdaAudioPlayerUtility::NewFilePlayerL(p, *d));
    if (e != KErrNone) { d->player = 0; GLOG("TONE NewFilePlayerL " + errName(e) + " " + path); }
}

void Tone::play()
{
    if (!d->player || !d->ok) return;
    d->player->Stop();
    d->player->Play();
}
