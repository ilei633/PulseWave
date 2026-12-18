#include "win/wasapi_capture.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <Windows.h>
#include <initguid.h>
#include <Audioclient.h>
#include <audioclientactivationparams.h>
#include <audiopolicy.h>
#include <Mmdeviceapi.h>
#include <TlHelp32.h>
#include <endpointvolume.h>
#include <propkey.h>
#include <Functiondiscoverykeys_devpkey.h>
#include <avrt.h>
#include <combaseapi.h>
#include <ksmedia.h>
#include <mmreg.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace pulse::win {

using Microsoft::WRL::ComPtr;

namespace {

class DeviceNotificationClient final : public IMMNotificationClient {
public:
    explicit DeviceNotificationClient(WasapiCapture* owner) : owner_(owner) {}

    ULONG STDMETHODCALLTYPE AddRef() override {
        return static_cast<ULONG>(ref_count_.fetch_add(1, std::memory_order_relaxed) + 1);
    }

    ULONG STDMETHODCALLTYPE Release() override {
        const long next = ref_count_.fetch_sub(1, std::memory_order_acq_rel) - 1;
        if (next == 0) {
            delete this;
            return 0;
        }
        return static_cast<ULONG>(next);
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IMMNotificationClient)) {
            *ppv = static_cast<IMMNotificationClient*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }

    HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR, DWORD) override {
        owner_->notify_default_device_changed();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR) override {
        owner_->notify_default_device_changed();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR) override {
        owner_->notify_default_device_changed();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow flow, ERole role, LPCWSTR) override {
        if (flow == eRender && role == eConsole) {
            owner_->notify_default_device_changed();
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY) override {
        return S_OK;
    }

private:
    WasapiCapture* owner_;
    std::atomic<long> ref_count_{1};
};

enum class SampleEncoding { Unknown, Float32, Pcm16, Pcm24, Pcm32 };

SampleEncoding detect_encoding(const WAVEFORMATEX* wf) noexcept {
    if (!wf) return SampleEncoding::Unknown;
    if (wf->wFormatTag == WAVE_FORMAT_IEEE_FLOAT && wf->wBitsPerSample == 32) {
        return SampleEncoding::Float32;
    }
    if (wf->wFormatTag == WAVE_FORMAT_PCM) {
        if (wf->wBitsPerSample == 16) return SampleEncoding::Pcm16;
        if (wf->wBitsPerSample == 24) return SampleEncoding::Pcm24;
        if (wf->wBitsPerSample == 32) return SampleEncoding::Pcm32;
    }
    if (wf->wFormatTag == WAVE_FORMAT_EXTENSIBLE && wf->cbSize >= 22) {
        const auto* ext = reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(wf);
        if (IsEqualGUID(ext->SubFormat, KSDATAFORMAT_SUBTYPE_IEEE_FLOAT) && wf->wBitsPerSample == 32) {
            return SampleEncoding::Float32;
        }
        if (IsEqualGUID(ext->SubFormat, KSDATAFORMAT_SUBTYPE_PCM)) {
            if (wf->wBitsPerSample == 16) return SampleEncoding::Pcm16;
            if (wf->wBitsPerSample == 24) return SampleEncoding::Pcm24;
            if (wf->wBitsPerSample == 32) return SampleEncoding::Pcm32;
        }
    }
    return SampleEncoding::Unknown;
}

std::wstring query_device_friendly_name(IMMDevice* device) {
    if (!device) return {};
    ComPtr<IPropertyStore> store;
    if (FAILED(device->OpenPropertyStore(STGM_READ, &store)) || !store) {
        return L"Аудиовыход Windows";
    }
    PROPVARIANT var;
    PropVariantInit(&var);
    std::wstring name = L"Аудиовыход Windows";
    if (SUCCEEDED(store->GetValue(PKEY_Device_FriendlyName, &var)) && var.vt == VT_LPWSTR && var.pwszVal) {
        name = var.pwszVal;
    }
    PropVariantClear(&var);
    return name;
}

void convert_frames_to_mono(const BYTE* data,
                            UINT32 frame_count,
                            UINT16 channels,
                            SampleEncoding enc,
                            bool silent,
                            std::vector<float>& mono_out) {
    mono_out.resize(frame_count);
    if (silent || !data || channels == 0) {
        std::fill(mono_out.begin(), mono_out.end(), 0.0f);
        return;
    }

    const float inv_ch = 1.0f / static_cast<float>(channels);
    switch (enc) {
        case SampleEncoding::Float32: {
            const auto* samples = reinterpret_cast<const float*>(data);
            for (UINT32 f = 0; f < frame_count; ++f) {
                float sum = 0.0f;
                const UINT32 base = f * channels;
                for (UINT16 c = 0; c < channels; ++c) sum += samples[base + c];
                mono_out[f] = std::clamp(sum * inv_ch, -2.0f, 2.0f);
            }
            break;
        }
        case SampleEncoding::Pcm16: {
            const auto* samples = reinterpret_cast<const std::int16_t*>(data);
            constexpr float kScale = 1.0f / 32768.0f;
            for (UINT32 f = 0; f < frame_count; ++f) {
                float sum = 0.0f;
                const UINT32 base = f * channels;
                for (UINT16 c = 0; c < channels; ++c) sum += static_cast<float>(samples[base + c]) * kScale;
                mono_out[f] = sum * inv_ch;
            }
            break;
        }
        case SampleEncoding::Pcm24: {
            constexpr float kScale = 1.0f / 8388608.0f;
            for (UINT32 f = 0; f < frame_count; ++f) {
                float sum = 0.0f;
                for (UINT16 c = 0; c < channels; ++c) {
                    const BYTE* p = data + (static_cast<std::size_t>(f) * channels + c) * 3;
                    const std::int32_t v =
                        static_cast<std::int32_t>(p[0]) |
                        (static_cast<std::int32_t>(p[1]) << 8) |
                        (static_cast<std::int32_t>(static_cast<std::int8_t>(p[2])) << 16);
                    sum += static_cast<float>(v) * kScale;
                }
                mono_out[f] = sum * inv_ch;
            }
            break;
        }
        case SampleEncoding::Pcm32: {
            const auto* samples = reinterpret_cast<const std::int32_t*>(data);
            constexpr float kScale = 1.0f / 2147483648.0f;
            for (UINT32 f = 0; f < frame_count; ++f) {
                float sum = 0.0f;
                const UINT32 base = f * channels;
                for (UINT16 c = 0; c < channels; ++c) sum += static_cast<float>(samples[base + c]) * kScale;
                mono_out[f] = sum * inv_ch;
            }
            break;
        }
        default:
            std::fill(mono_out.begin(), mono_out.end(), 0.0f);
            break;
    }
}

bool is_process_loopback_supported_os() noexcept {
    struct RtlOsVersionInfoW {
        ULONG dwOSVersionInfoSize;
        ULONG dwMajorVersion;
        ULONG dwMinorVersion;
        ULONG dwBuildNumber;
        ULONG dwPlatformId;
        WCHAR szCSDVersion[128];
    };
    using FnRtlGetVersion = LONG(WINAPI*)(RtlOsVersionInfoW*);
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    if (!ntdll) return false;
    auto fn = reinterpret_cast<FnRtlGetVersion>(GetProcAddress(ntdll, "RtlGetVersion"));
    if (!fn) return false;
    RtlOsVersionInfoW info{};
    info.dwOSVersionInfoSize = sizeof(info);
    if (fn(&info) != 0) return false;
    return info.dwMajorVersion > 10 || (info.dwMajorVersion == 10 && info.dwBuildNumber >= 20348);
}

std::wstring to_unicode_lower(std::wstring s) {
    for (wchar_t& ch : s) {
        if (ch >= L'A' && ch <= L'Z') {
            ch = static_cast<wchar_t>(ch - L'A' + L'a');
        } else if (ch >= 0x0410 && ch <= 0x042F) {
            ch = static_cast<wchar_t>(ch + 0x20);
        } else if (ch == 0x0401) {
            ch = 0x0451;
        }
    }
    return s;
}

std::wstring resolve_process_name(DWORD pid, std::unordered_map<DWORD, std::wstring>& cache) {
    if (pid == 0) return {};
    if (auto it = cache.find(pid); it != cache.end()) {
        return it->second;
    }
    std::wstring name;
    HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (proc) {
        wchar_t buf[MAX_PATH]{};
        DWORD sz = MAX_PATH;
        if (QueryFullProcessImageNameW(proc, 0, buf, &sz) && sz > 0) {
            std::wstring_view full(buf, sz);
            const std::size_t slash = full.find_last_of(L"\\/");
            name = (slash != std::wstring_view::npos) ? std::wstring(full.substr(slash + 1)) : std::wstring(full);
        }
        CloseHandle(proc);
    }
    if (name.empty()) {
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (snap != INVALID_HANDLE_VALUE) {
            PROCESSENTRY32W pe{};
            pe.dwSize = sizeof(pe);
            if (Process32FirstW(snap, &pe)) {
                do {
                    if (pe.th32ProcessID == pid) {
                        name = pe.szExeFile;
                        break;
                    }
                } while (Process32NextW(snap, &pe));
            }
            CloseHandle(snap);
        }
    }
    if (!name.empty()) {
        name = to_unicode_lower(std::move(name));
        if (cache.size() > 256) cache.clear();
        cache.emplace(pid, name);
    }
    return name;
}

bool poll_audio_sessions(IAudioSessionManager2* mgr,
                         std::unordered_map<DWORD, std::wstring>& pid_cache,
                         std::vector<pulse::core::AudioSessionActivity>& out) {
    out.clear();
    if (!mgr) return false;

    ComPtr<IAudioSessionEnumerator> enumerator;
    if (FAILED(mgr->GetSessionEnumerator(&enumerator)) || !enumerator) {
        return false;
    }

    int count = 0;
    if (FAILED(enumerator->GetCount(&count)) || count <= 0) {
        return true;
    }

    out.reserve(static_cast<std::size_t>(count));
    for (int i = 0; i < count; ++i) {
        ComPtr<IAudioSessionControl> ctrl;
        if (FAILED(enumerator->GetSession(i, &ctrl)) || !ctrl) continue;

        AudioSessionState state = AudioSessionStateInactive;
        ctrl->GetState(&state);

        DWORD pid = 0;
        bool sys_sounds = false;
        ComPtr<IAudioSessionControl2> ctrl2;
        if (SUCCEEDED(ctrl.As(&ctrl2)) && ctrl2) {
            ctrl2->GetProcessId(&pid);
            sys_sounds = (ctrl2->IsSystemSoundsSession() == S_OK);
        }

        float peak = 0.0f;
        ComPtr<IAudioMeterInformation> meter;
        if (SUCCEEDED(ctrl.As(&meter)) && meter) {
            meter->GetPeakValue(&peak);
        }

        out.push_back({
            static_cast<std::uint32_t>(pid),
            resolve_process_name(pid, pid_cache),
            peak,
            state == AudioSessionStateActive,
            sys_sounds,
        });
    }
    return true;
}

bool sync_pid_session_volume(IAudioSessionManager2* mgr,
                             std::uint32_t target_pid,
                             std::optional<float> set_vol,
                             std::optional<bool> set_mute,
                             float& out_vol,
                             bool& out_mute) {
    if (!mgr || target_pid == 0) return false;
    ComPtr<IAudioSessionEnumerator> enumerator;
    if (FAILED(mgr->GetSessionEnumerator(&enumerator)) || !enumerator) return false;

    int count = 0;
    if (FAILED(enumerator->GetCount(&count)) || count <= 0) return false;

    bool found = false;
    for (int i = 0; i < count; ++i) {
        ComPtr<IAudioSessionControl> ctrl;
        if (FAILED(enumerator->GetSession(i, &ctrl)) || !ctrl) continue;

        ComPtr<IAudioSessionControl2> ctrl2;
        DWORD pid = 0;
        if (FAILED(ctrl.As(&ctrl2)) || !ctrl2 || FAILED(ctrl2->GetProcessId(&pid)) ||
            pid != target_pid) {
            continue;
        }

        ComPtr<ISimpleAudioVolume> simple_vol;
        if (FAILED(ctrl.As(&simple_vol)) || !simple_vol) continue;

        if (set_vol.has_value()) {
            simple_vol->SetMasterVolume(std::clamp(*set_vol, 0.0f, 1.0f), nullptr);
            if (*set_vol > 0.005f) {
                simple_vol->SetMute(FALSE, nullptr);
            }
        }
        if (set_mute.has_value()) {
            simple_vol->SetMute(*set_mute ? TRUE : FALSE, nullptr);
        }

        if (!found) {
            float scalar = 1.0f;
            BOOL muted = FALSE;
            if (SUCCEEDED(simple_vol->GetMasterVolume(&scalar))) {
                out_vol = std::clamp(scalar, 0.0f, 1.0f);
            }
            if (SUCCEEDED(simple_vol->GetMute(&muted))) {
                out_mute = (muted == TRUE);
            }
            found = true;
        }
    }
    return found;
}

class ProcessLoopbackCompletion final : public IActivateAudioInterfaceCompletionHandler, public IAgileObject {
public:
    ProcessLoopbackCompletion() : done_event_(CreateEventW(nullptr, TRUE, FALSE, nullptr)) {}
    ~ProcessLoopbackCompletion() {
        if (done_event_) CloseHandle(done_event_);
    }

    ULONG STDMETHODCALLTYPE AddRef() override {
        return static_cast<ULONG>(ref_count_.fetch_add(1, std::memory_order_relaxed) + 1);
    }
    ULONG STDMETHODCALLTYPE Release() override {
        const long next = ref_count_.fetch_sub(1, std::memory_order_acq_rel) - 1;
        if (next == 0) {
            delete this;
            return 0;
        }
        return static_cast<ULONG>(next);
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IAgileObject)) {
            *ppv = static_cast<IAgileObject*>(this);
            AddRef();
            return S_OK;
        }
        if (riid == __uuidof(IActivateAudioInterfaceCompletionHandler)) {
            *ppv = static_cast<IActivateAudioInterfaceCompletionHandler*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }

    HRESULT STDMETHODCALLTYPE ActivateCompleted(IActivateAudioInterfaceAsyncOperation* operation) override {
        if (operation) {
            HRESULT act_hr = E_FAIL;
            ComPtr<IUnknown> punk;
            if (SUCCEEDED(operation->GetActivateResult(&act_hr, &punk)) && SUCCEEDED(act_hr) && punk) {
                punk.As(&client_);
                result_hr_ = client_ ? S_OK : E_NOINTERFACE;
            } else {
                result_hr_ = FAILED(act_hr) ? act_hr : E_FAIL;
            }
        }
        if (done_event_) SetEvent(done_event_);
        return S_OK;
    }

    bool wait(DWORD timeout_ms) const noexcept {
        return done_event_ && WaitForSingleObject(done_event_, timeout_ms) == WAIT_OBJECT_0;
    }
    HRESULT result_hr() const noexcept { return result_hr_; }
    ComPtr<IAudioClient> client() const noexcept { return client_; }

private:
    std::atomic<long> ref_count_{1};
    HANDLE done_event_ = nullptr;
    HRESULT result_hr_ = E_FAIL;
    ComPtr<IAudioClient> client_;
};

bool try_activate_process_loopback(DWORD target_pid,
                                   PROCESS_LOOPBACK_MODE mode,
                                   ComPtr<IAudioClient>& out_client,
                                   UINT16& out_channels,
                                   UINT32& out_rate) {
    if (target_pid == 0) return false;

    HMODULE mmdev = LoadLibraryW(L"Mmdevapi.dll");
    if (!mmdev) return false;

    using FnActivateAsync = HRESULT(WINAPI*)(
        LPCWSTR, REFIID, PROPVARIANT*, IActivateAudioInterfaceCompletionHandler*, IActivateAudioInterfaceAsyncOperation**);
    auto activate_fn = reinterpret_cast<FnActivateAsync>(
        GetProcAddress(mmdev, "ActivateAudioInterfaceAsync"));
    if (!activate_fn) return false;

    AUDIOCLIENT_ACTIVATION_PARAMS params{};
    params.ActivationType = AUDIOCLIENT_ACTIVATION_TYPE_PROCESS_LOOPBACK;
    params.ProcessLoopbackParams.TargetProcessId = target_pid;
    params.ProcessLoopbackParams.ProcessLoopbackMode = mode;

    PROPVARIANT prop{};
    prop.vt = VT_BLOB;
    prop.blob.cbSize = sizeof(params);
    prop.blob.pBlobData = reinterpret_cast<BYTE*>(&params);

    ComPtr<ProcessLoopbackCompletion> completion(new ProcessLoopbackCompletion());
    ComPtr<IActivateAudioInterfaceAsyncOperation> async_op;
    HRESULT hr = activate_fn(
        VIRTUAL_AUDIO_DEVICE_PROCESS_LOOPBACK,
        __uuidof(IAudioClient),
        &prop,
        completion.Get(),
        &async_op);
    if (FAILED(hr) || !completion->wait(1000) || FAILED(completion->result_hr())) {
        return false;
    }

    ComPtr<IAudioClient> client = completion->client();
    if (!client) return false;

    WAVEFORMATEXTENSIBLE wf{};
    wf.Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
    wf.Format.nChannels = 2;
    wf.Format.nSamplesPerSec = 48000;
    wf.Format.wBitsPerSample = 32;
    wf.Format.nBlockAlign = 8;
    wf.Format.nAvgBytesPerSec = 48000 * 8;
    wf.Format.cbSize = 22;
    wf.Samples.wValidBitsPerSample = 32;
    wf.dwChannelMask = KSAUDIO_SPEAKER_STEREO;
    wf.SubFormat = KSDATAFORMAT_SUBTYPE_IEEE_FLOAT;

    constexpr REFERENCE_TIME kBufferDuration = 1000000;
    hr = client->Initialize(
        AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_LOOPBACK, kBufferDuration, 0, &wf.Format, nullptr);
    if (FAILED(hr)) {
        return false;
    }

    out_client = std::move(client);
    out_channels = 2;
    out_rate = 48000;
    return true;
}

}  // namespace

WasapiCapture::~WasapiCapture() {
    stop();
}

bool WasapiCapture::start() {
    if (worker_.joinable()) {
        return true;
    }
    stop_requested_.store(false, std::memory_order_release);
    stop_event_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!stop_event_) {
        set_last_error(L"Не удалось создать событие остановки аудио");
        return false;
    }
    worker_ = std::thread(&WasapiCapture::capture_thread_main, this);
    return true;
}

void WasapiCapture::stop() {
    stop_requested_.store(true, std::memory_order_release);
    if (stop_event_) {
        SetEvent(static_cast<HANDLE>(stop_event_));
    }
    if (worker_.joinable()) {
        worker_.join();
    }
    if (stop_event_) {
        CloseHandle(static_cast<HANDLE>(stop_event_));
        stop_event_ = nullptr;
    }
    capturing_.store(false, std::memory_order_release);
}

std::size_t WasapiCapture::drain_samples(std::span<float> out) noexcept {
    return ring_.pop(out);
}

std::wstring WasapiCapture::device_name() const {
    std::lock_guard<std::mutex> lock(meta_mutex_);
    return device_name_;
}

std::wstring WasapiCapture::last_error() const {
    std::lock_guard<std::mutex> lock(meta_mutex_);
    return last_error_;
}

std::vector<AudioDeviceInfo> WasapiCapture::output_devices() const {
    std::lock_guard<std::mutex> lock(meta_mutex_);
    return devices_;
}

std::wstring WasapiCapture::selected_device_id() const {
    std::lock_guard<std::mutex> lock(meta_mutex_);
    return selected_device_id_;
}

void WasapiCapture::select_device(std::wstring device_id) {
    {
        std::lock_guard<std::mutex> lock(meta_mutex_);
        selected_device_id_ = std::move(device_id);
    }
    device_dirty_.store(true, std::memory_order_release);
}

void WasapiCapture::set_master_volume(float scalar) {
    const float clamped = std::clamp(scalar, 0.0f, 1.0f);
    master_volume_.store(clamped, std::memory_order_release);
    std::lock_guard<std::mutex> lock(meta_mutex_);
    pending_volume_ = clamped;
    last_local_vol_change_ms_ = GetTickCount64();
}

void WasapiCapture::toggle_mute() {
    const bool next = !muted_.load(std::memory_order_acquire);
    muted_.store(next, std::memory_order_release);
    std::lock_guard<std::mutex> lock(meta_mutex_);
    pending_mute_toggle_ = true;
    last_local_vol_change_ms_ = GetTickCount64();
}

void WasapiCapture::update_media_hint(pulse::core::MediaFilterHint hint) {
    std::lock_guard<std::mutex> lock(hint_mutex_);
    media_hint_ = std::move(hint);
}

void WasapiCapture::set_voice_filter_enabled(bool enabled) {
    voice_filter_enabled_.store(enabled, std::memory_order_release);
    if (!enabled) {
        voice_suppressed_.store(false, std::memory_order_release);
    }
}

void WasapiCapture::set_player_volume_only(bool enabled) {
    player_volume_only_.store(enabled, std::memory_order_release);
    std::lock_guard<std::mutex> lock(meta_mutex_);
    volume_mode_dirty_ = true;
}

void WasapiCapture::set_device_name(std::wstring name) {
    std::lock_guard<std::mutex> lock(meta_mutex_);
    device_name_ = std::move(name);
}

void WasapiCapture::set_last_error(std::wstring err) {
    std::lock_guard<std::mutex> lock(meta_mutex_);
    last_error_ = std::move(err);
}

void WasapiCapture::refresh_device_list(void* enumerator_ptr) {
    auto* enumerator = static_cast<IMMDeviceEnumerator*>(enumerator_ptr);
    if (!enumerator) return;

    std::wstring default_id;
    {
        ComPtr<IMMDevice> def_dev;
        if (SUCCEEDED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &def_dev)) && def_dev) {
            LPWSTR raw_id = nullptr;
            if (SUCCEEDED(def_dev->GetId(&raw_id)) && raw_id) {
                default_id = raw_id;
                CoTaskMemFree(raw_id);
            }
        }
    }

    std::vector<AudioDeviceInfo> list;
    list.push_back({L"", L"По умолчанию (Windows)", true});

    ComPtr<IMMDeviceCollection> col;
    if (SUCCEEDED(enumerator->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &col)) && col) {
        UINT count = 0;
        col->GetCount(&count);
        for (UINT i = 0; i < count; ++i) {
            ComPtr<IMMDevice> dev;
            if (SUCCEEDED(col->Item(i, &dev)) && dev) {
                LPWSTR raw_id = nullptr;
                std::wstring id;
                if (SUCCEEDED(dev->GetId(&raw_id)) && raw_id) {
                    id = raw_id;
                    CoTaskMemFree(raw_id);
                }
                const std::wstring name = query_device_friendly_name(dev.Get());
                list.push_back({id, name, !default_id.empty() && id == default_id});
            }
        }
    }

    std::lock_guard<std::mutex> lock(meta_mutex_);
    devices_ = std::move(list);
}

void WasapiCapture::capture_thread_main() {
    const HRESULT com_hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool com_owned = SUCCEEDED(com_hr);

    DWORD task_idx = 0;
    HANDLE mmcss = AvSetMmThreadCharacteristicsW(L"Pro Audio", &task_idx);

    ComPtr<IMMDeviceEnumerator> enumerator;
    HRESULT hr = CoCreateInstance(
        __uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&enumerator));
    if (FAILED(hr) || !enumerator) {
        set_last_error(L"Не удалось инициализировать аудиосистему WASAPI");
        if (mmcss) AvRevertMmThreadCharacteristics(mmcss);
        if (com_owned) CoUninitialize();
        return;
    }

    ComPtr<DeviceNotificationClient> notif(new DeviceNotificationClient(this));
    enumerator->RegisterEndpointNotificationCallback(notif.Get());

    std::vector<float> mono_scratch;
    std::unordered_map<DWORD, std::wstring> pid_name_cache;
    std::vector<pulse::core::AudioSessionActivity> sessions_scratch;
    const bool process_loopback_os_ok = is_process_loopback_supported_os();
    bool process_loopback_runtime_failed = false;

    while (!stop_requested_.load(std::memory_order_acquire)) {
        device_dirty_.store(false, std::memory_order_release);
        refresh_device_list(enumerator.Get());

        std::wstring target_id = selected_device_id();
        ComPtr<IMMDevice> device;
        if (!target_id.empty()) {
            hr = enumerator->GetDevice(target_id.c_str(), &device);
            if (FAILED(hr) || !device) {
                // Selected device disconnected -> fall back to system default
                {
                    std::lock_guard<std::mutex> lock(meta_mutex_);
                    selected_device_id_.clear();
                    target_id.clear();
                }
                hr = enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device);
            }
        } else {
            hr = enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device);
        }

        if (FAILED(hr) || !device) {
            capturing_.store(false, std::memory_order_release);
            process_isolated_.store(false, std::memory_order_release);
            set_device_name(L"Нет активного аудиовыхода");
            WaitForSingleObject(static_cast<HANDLE>(stop_event_), 400);
            continue;
        }

        set_device_name(query_device_friendly_name(device.Get()));

        ComPtr<IAudioEndpointVolume> endpoint_vol;
        if (SUCCEEDED(device->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr,
                                       reinterpret_cast<void**>(endpoint_vol.GetAddressOf()))) &&
            endpoint_vol) {
            float scalar = 0.75f;
            BOOL is_mute = FALSE;
            if (SUCCEEDED(endpoint_vol->GetMasterVolumeLevelScalar(&scalar))) {
                master_volume_.store(std::clamp(scalar, 0.0f, 1.0f), std::memory_order_release);
            }
            if (SUCCEEDED(endpoint_vol->GetMute(&is_mute))) {
                muted_.store(is_mute == TRUE, std::memory_order_release);
            }
        }

        ComPtr<IAudioSessionManager2> session_mgr;
        device->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr,
                         reinterpret_cast<void**>(session_mgr.GetAddressOf()));

        pulse::core::MediaFilterHint init_hint{};
        {
            std::lock_guard<std::mutex> lock(hint_mutex_);
            init_hint = media_hint_;
        }
        const bool filter_on_open = voice_filter_enabled_.load(std::memory_order_acquire);
        const bool has_init_sessions = poll_audio_sessions(session_mgr.Get(), pid_name_cache, sessions_scratch);
        const auto init_decision = pulse::core::evaluate_audio_filter(
            filter_on_open ? pulse::core::AudioFilterMode::MusicOnly : pulse::core::AudioFilterMode::AllSystem,
            has_init_sessions, sessions_scratch, init_hint, false);

        ComPtr<IAudioClient> client;
        SampleEncoding enc = SampleEncoding::Unknown;
        UINT16 channels = 0;
        UINT32 rate = 0;
        bool isolated_now = false;
        std::uint32_t isolated_pid = 0;

        if (process_loopback_os_ok && !process_loopback_runtime_failed && filter_on_open &&
            target_id.empty() && init_decision.primary_comms_pid != 0) {
            if (try_activate_process_loopback(init_decision.primary_comms_pid,
                                              PROCESS_LOOPBACK_MODE_EXCLUDE_TARGET_PROCESS_TREE,
                                              client, channels, rate)) {
                enc = SampleEncoding::Float32;
                isolated_now = true;
                isolated_pid = init_decision.primary_comms_pid;
            } else {
                process_loopback_runtime_failed = true;
            }
        }

        if (!isolated_now) {
            hr = device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                                  reinterpret_cast<void**>(client.GetAddressOf()));
            if (FAILED(hr) || !client) {
                capturing_.store(false, std::memory_order_release);
                process_isolated_.store(false, std::memory_order_release);
                WaitForSingleObject(static_cast<HANDLE>(stop_event_), 400);
                continue;
            }

            WAVEFORMATEX* mix_fmt = nullptr;
            hr = client->GetMixFormat(&mix_fmt);
            if (FAILED(hr) || !mix_fmt) {
                capturing_.store(false, std::memory_order_release);
                process_isolated_.store(false, std::memory_order_release);
                WaitForSingleObject(static_cast<HANDLE>(stop_event_), 400);
                continue;
            }

            enc = detect_encoding(mix_fmt);
            channels = mix_fmt->nChannels;
            rate = mix_fmt->nSamplesPerSec;

            constexpr REFERENCE_TIME kBufferDuration = 1000000;
            hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_LOOPBACK,
                                    kBufferDuration, 0, mix_fmt, nullptr);
            CoTaskMemFree(mix_fmt);
            mix_fmt = nullptr;

            if (FAILED(hr) || enc == SampleEncoding::Unknown) {
                capturing_.store(false, std::memory_order_release);
                process_isolated_.store(false, std::memory_order_release);
                set_last_error(L"Формат аудиоустройства не поддерживается");
                WaitForSingleObject(static_cast<HANDLE>(stop_event_), 500);
                continue;
            }
        }

        process_isolated_.store(isolated_now, std::memory_order_release);

        ComPtr<IAudioCaptureClient> capture;
        hr = client->GetService(IID_PPV_ARGS(&capture));
        if (FAILED(hr) || !capture) {
            capturing_.store(false, std::memory_order_release);
            process_isolated_.store(false, std::memory_order_release);
            WaitForSingleObject(static_cast<HANDLE>(stop_event_), 400);
            continue;
        }

        sample_rate_.store(rate, std::memory_order_release);
        hr = client->Start();
        if (FAILED(hr)) {
            capturing_.store(false, std::memory_order_release);
            process_isolated_.store(false, std::memory_order_release);
            WaitForSingleObject(static_cast<HANDLE>(stop_event_), 400);
            continue;
        }

        set_last_error({});
        capturing_.store(true, std::memory_order_release);
        std::uint64_t last_vol_poll_ms = 0;
        std::uint64_t last_session_poll_ms = 0;
        std::uint64_t last_valid_media_ms = 0;
        std::uint64_t last_raw_signal_ms = 0;
        std::uint64_t silence_watchdog_start_ms = 0;
        bool allow_audio = !filter_on_open || init_decision.allow_audio;
        std::uint64_t comms_pid_switch_since_ms = 0;
        std::uint32_t candidate_comms_pid = 0;
        std::uint32_t active_music_vol_pid = init_decision.preferred_music_pid;

        while (!stop_requested_.load(std::memory_order_acquire) &&
               !device_dirty_.load(std::memory_order_acquire)) {
            const std::uint64_t now_ms = GetTickCount64();

            // Apply queued volume/mute mutations (either active music player PID or master endpoint)
            {
                std::optional<float> vol_cmd;
                bool mute_cmd = false;
                bool mode_dirty = false;
                std::uint64_t local_ms = 0;
                {
                    std::lock_guard<std::mutex> lock(meta_mutex_);
                    vol_cmd = pending_volume_;
                    pending_volume_.reset();
                    mute_cmd = pending_mute_toggle_;
                    pending_mute_toggle_ = false;
                    mode_dirty = volume_mode_dirty_;
                    volume_mode_dirty_ = false;
                    local_ms = last_local_vol_change_ms_;
                }
                const bool per_player = player_volume_only_.load(std::memory_order_acquire);
                const bool should_poll = mode_dirty ||
                    (now_ms - last_vol_poll_ms >= 220 && now_ms - local_ms >= 350);

                if (per_player) {
                    const std::optional<bool> target_mute = mute_cmd
                        ? std::optional<bool>(muted_.load(std::memory_order_acquire))
                        : std::nullopt;
                    if (active_music_vol_pid != 0 && session_mgr &&
                        (vol_cmd.has_value() || mute_cmd || should_poll)) {
                        float pvol = master_volume_.load(std::memory_order_acquire);
                        bool pmute = muted_.load(std::memory_order_acquire);
                        if (sync_pid_session_volume(session_mgr.Get(), active_music_vol_pid,
                                                    vol_cmd, target_mute, pvol, pmute)) {
                            controlling_player_vol_.store(true, std::memory_order_release);
                            if (should_poll) {
                                last_vol_poll_ms = now_ms;
                                master_volume_.store(pvol, std::memory_order_release);
                                muted_.store(pmute, std::memory_order_release);
                            } else if (vol_cmd.has_value() && *vol_cmd > 0.005f) {
                                muted_.store(false, std::memory_order_release);
                            }
                        } else {
                            controlling_player_vol_.store(false, std::memory_order_release);
                        }
                    } else if (active_music_vol_pid == 0) {
                        controlling_player_vol_.store(false, std::memory_order_release);
                    }
                } else if (endpoint_vol) {
                    controlling_player_vol_.store(false, std::memory_order_release);
                    if (vol_cmd.has_value()) {
                        endpoint_vol->SetMasterVolumeLevelScalar(*vol_cmd, nullptr);
                        if (*vol_cmd > 0.005f && muted_.load(std::memory_order_acquire)) {
                            endpoint_vol->SetMute(FALSE, nullptr);
                            muted_.store(false, std::memory_order_release);
                        }
                    }
                    if (mute_cmd) {
                        endpoint_vol->SetMute(muted_.load(std::memory_order_acquire) ? TRUE : FALSE, nullptr);
                    }
                    if (should_poll) {
                        last_vol_poll_ms = now_ms;
                        float scalar = 0.0f;
                        BOOL is_mute = FALSE;
                        if (SUCCEEDED(endpoint_vol->GetMasterVolumeLevelScalar(&scalar))) {
                            master_volume_.store(std::clamp(scalar, 0.0f, 1.0f), std::memory_order_release);
                        }
                        if (SUCCEEDED(endpoint_vol->GetMute(&is_mute))) {
                            muted_.store(is_mute == TRUE, std::memory_order_release);
                        }
                    }
                }
            }

            const bool filter_enabled = voice_filter_enabled_.load(std::memory_order_acquire);
            if (isolated_now && !filter_enabled) {
                break;
            }

            const std::uint64_t poll_interval = isolated_now ? 180ULL : 20ULL;
            if (session_mgr && (now_ms - last_session_poll_ms >= poll_interval)) {
                last_session_poll_ms = now_ms;
                pulse::core::MediaFilterHint hint{};
                {
                    std::lock_guard<std::mutex> lock(hint_mutex_);
                    hint = media_hint_;
                }
                const bool has_sessions = poll_audio_sessions(session_mgr.Get(), pid_name_cache, sessions_scratch);
                const bool loopback_has_signal =
                    (last_raw_signal_ms > 0) && (now_ms - last_raw_signal_ms <= 350);
                const auto dec = pulse::core::evaluate_audio_filter(
                    filter_enabled ? pulse::core::AudioFilterMode::MusicOnly : pulse::core::AudioFilterMode::AllSystem,
                    has_sessions, sessions_scratch, hint, isolated_now, loopback_has_signal);

                if (dec.preferred_music_pid != 0) {
                    active_music_vol_pid = dec.preferred_music_pid;
                } else if (active_music_vol_pid != 0) {
                    const bool still_present = std::any_of(
                        sessions_scratch.begin(), sessions_scratch.end(),
                        [active_music_vol_pid](const auto& s) { return s.pid == active_music_vol_pid; });
                    if (!still_present) {
                        active_music_vol_pid = 0;
                    }
                }

                voice_suppressed_.store(filter_enabled && dec.suppressed_voice, std::memory_order_release);

                if (!filter_enabled || dec.allow_audio) {
                    allow_audio = true;
                    last_valid_media_ms = now_ms;
                } else if (dec.suppressed_voice || !hint.is_playing || last_valid_media_ms == 0 ||
                           (now_ms - last_valid_media_ms) >= 220) {
                    allow_audio = false;
                }

                // On Win 10 20348+ / Win 11 default endpoint, dynamically exclude/restore comms process tree
                if (process_loopback_os_ok && !process_loopback_runtime_failed && filter_enabled &&
                    target_id.empty()) {
                    const std::uint32_t next_comms_pid = dec.primary_comms_pid;
                    if (isolated_now && next_comms_pid != isolated_pid) {
                        break;
                    }
                    if (!isolated_now && next_comms_pid != 0) {
                        if (candidate_comms_pid != next_comms_pid) {
                            candidate_comms_pid = next_comms_pid;
                            comms_pid_switch_since_ms = now_ms;
                        } else if (now_ms - comms_pid_switch_since_ms >= 220) {
                            break;
                        }
                    } else {
                        candidate_comms_pid = 0;
                    }

                    // Watchdog: if process loopback produces pure zeroes while music session reports peak > 0.01,
                    // fall back cleanly to standard device loopback + session gate.
                    if (isolated_now) {
                        float non_comms_peak = 0.0f;
                        for (const auto& s : sessions_scratch) {
                            if (s.pid != 0 && !s.is_system_sounds && !pulse::core::is_comms_process(s.process_name)) {
                                non_comms_peak = std::max(non_comms_peak, s.peak);
                            }
                        }
                        const bool isolated_silent = (last_raw_signal_ms == 0) || (now_ms - last_raw_signal_ms > 1200);
                        if (non_comms_peak >= 0.01f && isolated_silent) {
                            if (silence_watchdog_start_ms == 0) {
                                silence_watchdog_start_ms = now_ms;
                            } else if (now_ms - silence_watchdog_start_ms >= 1400) {
                                process_loopback_runtime_failed = true;
                                break;
                            }
                        } else {
                            silence_watchdog_start_ms = 0;
                        }
                    }
                }
            } else if (!filter_enabled) {
                voice_suppressed_.store(false, std::memory_order_release);
                allow_audio = true;
            }

            UINT32 packet_len = 0;
            hr = capture->GetNextPacketSize(&packet_len);
            if (FAILED(hr)) break;

            while (packet_len > 0) {
                BYTE* data = nullptr;
                UINT32 frames = 0;
                DWORD flags = 0;
                hr = capture->GetBuffer(&data, &frames, &flags, nullptr, nullptr);
                if (FAILED(hr)) {
                    packet_len = 0;
                    break;
                }
                const bool silent = (flags & AUDCLNT_BUFFERFLAGS_SILENT) != 0;
                if (frames > 0) {
                    if (!silent) {
                        convert_frames_to_mono(data, frames, channels, enc, false, mono_scratch);
                        for (float s : mono_scratch) {
                            if (std::fabs(s) > 0.0008f) {
                                last_raw_signal_ms = GetTickCount64();
                                break;
                            }
                        }
                        if (!allow_audio) {
                            std::fill(mono_scratch.begin(), mono_scratch.end(), 0.0f);
                        }
                    } else {
                        mono_scratch.assign(frames, 0.0f);
                    }
                    ring_.push(mono_scratch);
                }
                capture->ReleaseBuffer(frames);
                hr = capture->GetNextPacketSize(&packet_len);
                if (FAILED(hr)) break;
            }

            if (FAILED(hr)) break;

            if (WaitForSingleObject(static_cast<HANDLE>(stop_event_), 8) == WAIT_OBJECT_0) {
                break;
            }
        }

        client->Stop();
        capturing_.store(false, std::memory_order_release);
        process_isolated_.store(false, std::memory_order_release);
    }

    enumerator->UnregisterEndpointNotificationCallback(notif.Get());
    if (mmcss) AvRevertMmThreadCharacteristics(mmcss);
    if (com_owned) CoUninitialize();
}

}  // namespace pulse::win
