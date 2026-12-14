#include "win/smtc_client.hpp"
#include "win/visualizer_window.hpp"
#include "win/wasapi_capture.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <Windows.h>
#include <objbase.h>

namespace {

void enable_high_dpi() noexcept {
    // Prefer Per-Monitor V2 DPI awareness on Windows 10/11
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    if (user32) {
        using SetDpiCtxFn = BOOL(WINAPI*)(DPI_AWARENESS_CONTEXT);
        auto fn = reinterpret_cast<SetDpiCtxFn>(
            GetProcAddress(user32, "SetProcessDpiAwarenessContext"));
        if (fn && fn(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)) {
            return;
        }
    }
    SetProcessDPIAware();
}

}  // namespace

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR, int nCmdShow) {
    enable_high_dpi();

    const HRESULT com_hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);

    pulse::win::WasapiCapture capture;
    capture.start();

    pulse::win::SmtcClient smtc;
    smtc.start();

    int exit_code = 0;
    {
        pulse::win::VisualizerWindow window(capture, smtc);
        if (!window.create(hInstance, nCmdShow)) {
            exit_code = 1;
        } else {
            exit_code = window.run_message_loop();
        }
    }

    smtc.stop();
    capture.stop();

    if (SUCCEEDED(com_hr)) {
        CoUninitialize();
    }
    return exit_code;
}
