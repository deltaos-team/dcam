// GOS Camera - shutter tone. A bare ECam capture is silent on the 808 (the stock tone is played by cxengine),
// so the tone is ours to play or not: \system\sounds\digital\capture.wav through CMdaAudioPlayerUtility.
#ifndef TONE_H
#define TONE_H
#include <QString>
class TonePriv;
class Tone
{
public:
    Tone();
    ~Tone();
    void prepare(const QString &path);  // asynchronous open; logs the result
    void play();                        // no-op until prepared
    bool ready() const;
private:
    TonePriv *d;
};
#endif
