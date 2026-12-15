#include "unix/sdl_gl_window.hpp"
#include "unix/unix_audio.hpp"
#include "unix/unix_media.hpp"

int main() {
    pulse::unix_plat::UnixAudioCapture capture;
    capture.start();

    pulse::unix_plat::UnixMediaClient media;
    media.start();

    int code = 0;
    {
        pulse::unix_plat::SdlGlWindow win(capture, media);
        code = win.run();
    }

    media.stop();
    capture.stop();
    return code;
}
