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
#include <Mmdeviceapi.h>
#include <propkey.h>
#include <Functiondiscoverykeys_devpkey.h>
#include <avrt.h>
#include <combaseapi.h>
#include <ksmedia.h>
#include <mmreg.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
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
        if (!ppv) {
            return E_POINTER;
        }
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

    HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR) override { return S_OK; }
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

enum class SampleEncoding {
    Unknown,
    Float32,
    Pcm16,
    Pcm24,
    Pcm32,
};

SampleEncoding detect_encoding(const WAVEFORMATEX* wf) noexcept {
    if (!wf) {
        return SampleEncoding::Unknown;
    }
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
    if (!device) {
        return {};
    }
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
                for (UINT16 c = 0; c < channels; ++c) {
                    sum += samples[base + c];
                }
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
                for (UINT16 c = 0; c < channels; ++c) {
                    sum += static_cast<float>(samples[base + c]) * kScale;
                }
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
                    std::int32_t v = (static_cast<std::int32_t>(p[0])) |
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
                for (UINT16 c = 0; c < channels; ++c) {
                    sum += static_cast<float>(samples[base + c]) * kScale;
                }
                mono_out[f] = sum * inv_ch;
            }
            break;
        }
        default:
            std::fill(mono_out.begin(), mono_out.end(), 0.0f);
            break;
    }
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

void WasapiCapture::set_device_name(std::wstring name) {
    std::lock_guard<std::mutex> lock(meta_mutex_);
    device_name_ = std::move(name);
}

void WasapiCapture::set_last_error(std::wstring err) {
    std::lock_guard<std::mutex> lock(meta_mutex_);
    last_error_ = std::move(err);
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

    while (!stop_requested_.load(std::memory_order_acquire)) {
        device_dirty_.store(false, std::memory_order_release);

        ComPtr<IMMDevice> device;
        hr = enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device);
        if (FAILED(hr) || !device) {
            capturing_.store(false, std::memory_order_release);
            set_device_name(L"Нет активного аудиовыхода");
            WaitForSingleObject(static_cast<HANDLE>(stop_event_), 400);
            continue;
        }

        set_device_name(query_device_friendly_name(device.Get()));

        ComPtr<IAudioClient> client;
        hr = device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                              reinterpret_cast<void**>(client.GetAddressOf()));
        if (FAILED(hr) || !client) {
            capturing_.store(false, std::memory_order_release);
            WaitForSingleObject(static_cast<HANDLE>(stop_event_), 400);
            continue;
        }

        WAVEFORMATEX* mix_fmt = nullptr;
        hr = client->GetMixFormat(&mix_fmt);
        if (FAILED(hr) || !mix_fmt) {
            capturing_.store(false, std::memory_order_release);
            WaitForSingleObject(static_cast<HANDLE>(stop_event_), 400);
            continue;
        }

        const SampleEncoding enc = detect_encoding(mix_fmt);
        const UINT16 channels = mix_fmt->nChannels;
        const UINT32 rate = mix_fmt->nSamplesPerSec;

        // 100 ms buffer in 100-ns units
        constexpr REFERENCE_TIME kBufferDuration = 1000000;
        hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_LOOPBACK,
                                kBufferDuration, 0, mix_fmt, nullptr);
        CoTaskMemFree(mix_fmt);
        mix_fmt = nullptr;

        if (FAILED(hr) || enc == SampleEncoding::Unknown) {
            capturing_.store(false, std::memory_order_release);
            set_last_error(L"Формат аудиоустройства не поддерживается");
            WaitForSingleObject(static_cast<HANDLE>(stop_event_), 500);
            continue;
        }

        ComPtr<IAudioCaptureClient> capture;
        hr = client->GetService(IID_PPV_ARGS(&capture));
        if (FAILED(hr) || !capture) {
            capturing_.store(false, std::memory_order_release);
            WaitForSingleObject(static_cast<HANDLE>(stop_event_), 400);
            continue;
        }

        sample_rate_.store(rate, std::memory_order_release);
        hr = client->Start();
        if (FAILED(hr)) {
            capturing_.store(false, std::memory_order_release);
            WaitForSingleObject(static_cast<HANDLE>(stop_event_), 400);
            continue;
        }

        set_last_error({});
        capturing_.store(true, std::memory_order_release);

        while (!stop_requested_.load(std::memory_order_acquire) &&
               !device_dirty_.load(std::memory_order_acquire)) {
            UINT32 packet_len = 0;
            hr = capture->GetNextPacketSize(&packet_len);
            if (FAILED(hr)) {
                break;
            }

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
                    convert_frames_to_mono(data, frames, channels, enc, silent, mono_scratch);
                    ring_.push(mono_scratch);
                }

                capture->ReleaseBuffer(frames);
                hr = capture->GetNextPacketSize(&packet_len);
                if (FAILED(hr)) {
                    break;
                }
            }

            if (FAILED(hr)) {
                break;
            }

            if (WaitForSingleObject(static_cast<HANDLE>(stop_event_), 8) == WAIT_OBJECT_0) {
                break;
            }
        }

        client->Stop();
        capturing_.store(false, std::memory_order_release);
    }

    enumerator->UnregisterEndpointNotificationCallback(notif.Get());
    if (mmcss) {
        AvRevertMmThreadCharacteristics(mmcss);
    }
    if (com_owned) {
        CoUninitialize();
    }
}

}  // namespace pulse::win
