// sound_out.inc: the launcher's sound on its way to the sound card (WASAPI, shared with every other program). A thread of its own; it gives the device back when nothing is heard: the volume is at zero, the window
// is minimized, the game runs. A PC without a sound card, or one that is taken away, is no error: it is looked for again now and then. When Windows' own output becomes another one (headphones), the sound goes on there.
#include <audioclient.h>
#include <mmdeviceapi.h>

namespace sound_out {
static sound::Mixer g_mixer;
static std::atomic<bool> g_on{false}, g_end{false};   // on: something is to be heard
static std::atomic<double> g_rate{30};                // the game's pictures in a second
static std::atomic<long long> g_until{0};             // it goes on until then (GetTickCount64), then it ends by itself: the last of the way in, while the game starts
static std::thread g_thread;
static std::atomic<float> g_peak{0};                  // (tests) the loudest since it was asked for, and with FFX_LAUNCHER_SILENT set only silence reaches the device
static std::atomic<bool> g_other{false};              // another device is the one to play on now
static std::atomic<int> g_opened{0};                  // (tests) how often one was opened
struct Told : IMMNotificationClient {   // what Windows says of the devices
    ULONG STDMETHODCALLTYPE AddRef() override { return 1; }
    ULONG STDMETHODCALLTYPE Release() override { return 1; }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void **to) override {
        if (!IsEqualGUID(id, __uuidof(IUnknown)) && !IsEqualGUID(id, __uuidof(IMMNotificationClient))) return *to = nullptr, E_NOINTERFACE;
        return *to = static_cast<IMMNotificationClient *>(this), S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow flow, ERole role, LPCWSTR) override { if (flow == eRender && role == eConsole) g_other = true; return S_OK; }
    HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR, DWORD) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY) override { return S_OK; }
} static g_told;
static bool play_some(IMMDeviceEnumerator *all) {   // until it is not wanted any more; false: there is no device
    scene::Com<IMMDevice> device;
    scene::Com<IAudioClient> client;
    scene::Com<IAudioRenderClient> to;
    g_other = false;
    if (!all || FAILED(all->GetDefaultAudioEndpoint(eRender, eConsole, device.out())) ||
        FAILED(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void **>(client.out())))) return false;
    WAVEFORMATEX f{};
    f.wFormatTag = WAVE_FORMAT_IEEE_FLOAT, f.nChannels = 2, f.nSamplesPerSec = 48000, f.wBitsPerSample = 32, f.nBlockAlign = 8, f.nAvgBytesPerSec = 48000 * 8;
    constexpr DWORD kConvert = 0x80000000 | 0x08000000;   // (AUTOCONVERTPCM, SRC_DEFAULT_QUALITY: Windows brings it to what the device wants)
    if (FAILED(client->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_EVENTCALLBACK | kConvert, 400000, 0, &f, nullptr))) return false;
    const HANDLE ready = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    struct Close { HANDLE h; ~Close() { CloseHandle(h); } } close{ready};
    UINT32 room = 0;
    if (FAILED(client->SetEventHandle(ready)) || FAILED(client->GetBufferSize(&room)) || FAILED(client->GetService(IID_PPV_ARGS(to.out()))) || FAILED(client->Start())) return false;
    ++g_opened;
    static const bool silent = GetEnvironmentVariableW(L"FFX_LAUNCHER_SILENT", nullptr, 0) > 0;
    int quiet = 0;
    float level = 0;   // it comes and goes within a tenth of a second: a window that is minimized does not cut it off with a crack
    while (!g_end) {
        if (WaitForSingleObject(ready, 500) != WAIT_OBJECT_0 && ++quiet > 6) return false;
        UINT32 waiting = 0;
        if (FAILED(client->GetCurrentPadding(&waiting))) return false;
        const UINT32 n = std::min<UINT32>(room - waiting, 960);
        BYTE *at = nullptr;
        if (!n) continue;
        if (FAILED(to->GetBuffer(n, &at))) return false;
        g_mixer.mix(reinterpret_cast<float *>(at), n, g_rate);
        float *const v = reinterpret_cast<float *>(at);
        for (UINT32 i = 0; i < n; ++i) {
            level = std::clamp(level + (g_on && !g_other ? 1.0f : -1.0f) / 4800, 0.0f, 1.0f);
            for (int e = 0; e < 2; ++e) {
                v[i * 2 + e] *= level;
                if (std::fabs(v[i * 2 + e]) > g_peak) g_peak = std::fabs(v[i * 2 + e]);
                if (silent) v[i * 2 + e] = 0;
            }
        }
        if (FAILED(to->ReleaseBuffer(n, 0))) return false;
        quiet = 0;
        if (((!g_on || g_other) && level <= 0) || (g_until && static_cast<long long>(GetTickCount64()) > g_until)) break;
    }
    client->Stop();
    return true;
}
static void start() {
    if (g_thread.joinable()) return;
    g_end = false;
    g_thread = std::thread([] {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
        scene::Com<IMMDeviceEnumerator> all;
        if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(all.out())))) all->RegisterEndpointNotificationCallback(&g_told);
        while (!g_end) {
            if (g_until && static_cast<long long>(GetTickCount64()) > g_until) break;
            if (!g_on) Sleep(40);
            else if (!play_some(all)) for (int i = 0; i < 30 && !g_end && !g_until && !g_other; ++i) Sleep(100);
        }
        if (all) all->UnregisterEndpointNotificationCallback(&g_told), all.drop();
        CoUninitialize();
    });
}
static void stop() {
    g_end = true;
    if (g_thread.joinable()) g_thread.join();
    g_until = 0;
}
}  // namespace sound_out
