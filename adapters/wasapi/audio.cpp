#include "adapters/wasapi/audio.hpp"

#include <windows.h>
// One translation unit defines the property keys and format GUIDs it uses (selectany).
#include <initguid.h>
#include <audioclient.h>
#include <avrt.h>
#include <mmdeviceapi.h>
#include <mmreg.h>
#include <ksmedia.h>
#include <propkeydef.h>
#include <functiondiscoverykeys_devpkey.h>

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace sixm::voice {
namespace {

template <class T> struct Com {
    T *p{};
    Com() = default;
    Com(const Com &) = delete;
    Com &operator=(const Com &) = delete;
    Com(Com &&o) noexcept : p(o.p) { o.p = nullptr; }
    Com &operator=(Com &&o) noexcept {
        if (this != &o) { reset(); p = o.p; o.p = nullptr; }
        return *this;
    }
    T *get() const { return p; }
    ~Com() { reset(); }
    void reset() {
        if (p) p->Release();
        p = nullptr;
    }
    T **out() {
        reset();
        return &p;
    }
    T *operator->() const { return p; }
    explicit operator bool() const { return p != nullptr; }
};

struct CoInit {
    bool ok;
    CoInit() : ok(SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) {}
    ~CoInit() {
        if (ok) CoUninitialize();
    }
};

std::string utf8(const wchar_t *w) {
    if (!w) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1) return {};
    std::string s(static_cast<size_t>(n - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, -1, s.data(), n, nullptr, nullptr);
    return s;
}
std::wstring wide(const std::string &s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    std::wstring w(static_cast<size_t>(n > 0 ? n - 1 : 0), L'\0');
    if (n > 1) MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, w.data(), n);
    return w;
}

WAVEFORMATEXTENSIBLE floatFormat(WORD channels) {
    WAVEFORMATEXTENSIBLE f{};
    f.Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
    f.Format.nChannels = channels;
    f.Format.nSamplesPerSec = sampleRate;
    f.Format.wBitsPerSample = 32;
    f.Format.nBlockAlign = static_cast<WORD>(channels * 4);
    f.Format.nAvgBytesPerSec = sampleRate * f.Format.nBlockAlign;
    f.Format.cbSize = sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX);
    f.Samples.wValidBitsPerSample = 32;
    f.dwChannelMask = channels == 1 ? SPEAKER_FRONT_CENTER : (SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT);
    f.SubFormat = KSDATAFORMAT_SUBTYPE_IEEE_FLOAT;
    return f;
}

std::vector<AudioDevice> list(EDataFlow flow) {
    std::vector<AudioDevice> out;
    CoInit com;
    Com<IMMDeviceEnumerator> en;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator),
                                reinterpret_cast<void **>(en.out()))))
        return out;
    std::wstring defaultId;
    {
        Com<IMMDevice> d;
        LPWSTR id = nullptr;
        // Windows' Default Device (eConsole), the one Discord, games and the Sound settings call "default".
        if (SUCCEEDED(en->GetDefaultAudioEndpoint(flow, eConsole, d.out())) && SUCCEEDED(d->GetId(&id))) {
            defaultId = id;
            CoTaskMemFree(id);
        }
    }
    Com<IMMDeviceCollection> all;
    UINT count = 0;
    if (FAILED(en->EnumAudioEndpoints(flow, DEVICE_STATE_ACTIVE, all.out())) || FAILED(all->GetCount(&count))) return out;
    for (UINT i = 0; i < count; ++i) {
        Com<IMMDevice> d;
        LPWSTR id = nullptr;
        if (FAILED(all->Item(i, d.out())) || FAILED(d->GetId(&id))) continue;
        AudioDevice a;
        a.id = utf8(id);
        a.isDefault = defaultId == id;
        CoTaskMemFree(id);
        Com<IPropertyStore> props;
        PROPVARIANT name;
        PropVariantInit(&name);
        if (SUCCEEDED(d->OpenPropertyStore(STGM_READ, props.out())) && SUCCEEDED(props->GetValue(PKEY_Device_FriendlyName, &name)) &&
            name.vt == VT_LPWSTR)
            a.name = utf8(name.pwszVal);
        PropVariantClear(&name);
        out.push_back(std::move(a));
    }
    return out;
}

/// One shared-mode stream on its own thread. Capture: mono in; render: stereo out.
class Stream {
  public:
    Stream(EDataFlow flow, std::string id) : flow_(flow), id_(std::move(id)) {}
    ~Stream() { stop(); }
    bool start(AudioBackend::Capture capture, AudioBackend::Render render, std::string &error) {
        capture_ = std::move(capture);
        render_ = std::move(render);
        std::mutex m;
        std::condition_variable cv;
        int state = 0;  // 1 ok, -1 failed
        thread_ = std::thread([&] {
            run([&](bool ok, const std::string &why) {
                std::lock_guard lock(m);
                state = ok ? 1 : -1;
                error = why;
                cv.notify_one();
            });
        });
        std::unique_lock lock(m);
        cv.wait(lock, [&] { return state != 0; });
        if (state < 0) {
            lock.unlock();
            thread_.join();
            return false;
        }
        return true;
    }
    void stop() {
        stopping_ = true;
        if (wake_) SetEvent(wake_);
        if (thread_.joinable()) thread_.join();
        stopping_ = false;
    }

  private:
    template <class Ready> void run(Ready ready) {
        CoInit com;
        DWORD taskIndex = 0;
        HANDLE task = AvSetMmThreadCharacteristicsW(L"Pro Audio", &taskIndex);
        Com<IMMDeviceEnumerator> en;
        Com<IMMDevice> device;
        Com<IAudioClient> client;
        HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        wake_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        auto fail = [&](const char *why) {
            ready(false, why);
            CloseHandle(event);
            CloseHandle(wake_);
            wake_ = nullptr;
            if (task) AvRevertMmThreadCharacteristics(task);
        };
        if (!com.ok || FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator),
                                               reinterpret_cast<void **>(en.out()))))
            return fail("audio device enumerator unavailable");
        // The chosen device; if none is chosen, or it is gone (unplugged), Windows' Default Device (eConsole: the one
        // Discord and games use), then the Default Communications Device, then the first device that opens. Players
        // reported (2026-12-15) a microphone that was only found once picked by hand: the default communications
        // device was another one.
        std::vector<Com<IMMDevice>> candidates;
        auto add = [&](HRESULT hr, Com<IMMDevice> &d) { if (SUCCEEDED(hr) && d.get()) candidates.push_back(std::move(d)); };
        if (!id_.empty()) { Com<IMMDevice> d; add(en->GetDevice(wide(id_).c_str(), d.out()), d); }
        { Com<IMMDevice> d; add(en->GetDefaultAudioEndpoint(flow_, eConsole, d.out()), d); }
        { Com<IMMDevice> d; add(en->GetDefaultAudioEndpoint(flow_, eCommunications, d.out()), d); }
        {
            Com<IMMDeviceCollection> all;
            UINT count = 0;
            if (SUCCEEDED(en->EnumAudioEndpoints(flow_, DEVICE_STATE_ACTIVE, all.out())) && SUCCEEDED(all->GetCount(&count)))
                for (UINT i = 0; i < count && i < 16; ++i) { Com<IMMDevice> d; add(all->Item(i, d.out()), d); }
        }
        if (candidates.empty()) return fail(flow_ == eCapture ? "no microphone" : "no audio output device");
        // The first candidate that opens AND takes the stream: a device that is there but in use or refuses the format
        // (Initialize fails) moves on to the next one too.
        const WORD channels = flow_ == eCapture ? 1 : 2;
        auto format = floatFormat(channels);
        const DWORD flags = AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
        const char *why = "the audio device could not be opened";
        for (auto &c : candidates) {
            client.reset();
            if (FAILED(c->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void **>(client.out())))) continue;
            if (FAILED(client->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, 400000 /* 40 ms */, 0, &format.Format, nullptr)) ||
                FAILED(client->SetEventHandle(event))) {
                why = "the audio device refused 48 kHz float audio";
                continue;
            }
            device = std::move(c);
            break;
        }
        if (!device) {
            client.reset();
            return fail(why);
        }
        {
            // Which device this is, so the voice page can say when it is not the one the player chose.
            LPWSTR id = nullptr;
            if (SUCCEEDED(device->GetId(&id))) {
                opened_.id = utf8(id);
                CoTaskMemFree(id);
            }
            Com<IPropertyStore> props;
            PROPVARIANT name;
            PropVariantInit(&name);
            if (SUCCEEDED(device->OpenPropertyStore(STGM_READ, props.out())) && SUCCEEDED(props->GetValue(PKEY_Device_FriendlyName, &name)) &&
                name.vt == VT_LPWSTR)
                opened_.name = utf8(name.pwszVal);
            PropVariantClear(&name);
        }
        UINT32 bufferFrames = 0;
        client->GetBufferSize(&bufferFrames);
        Com<IAudioCaptureClient> captureClient;
        Com<IAudioRenderClient> renderClient;
        if (flow_ == eCapture ? FAILED(client->GetService(__uuidof(IAudioCaptureClient), reinterpret_cast<void **>(captureClient.out())))
                              : FAILED(client->GetService(__uuidof(IAudioRenderClient), reinterpret_cast<void **>(renderClient.out()))))
            return fail("the audio stream could not start");
        if (FAILED(client->Start())) return fail("the audio stream could not start");
        ready(true, {});
        std::vector<float> silence;
        HANDLE waits[2] = {event, wake_};
        while (!stopping_) {
            if (WaitForMultipleObjects(2, waits, FALSE, 200) == WAIT_OBJECT_0 + 1) break;
            if (flow_ == eCapture) {
                UINT32 packet = 0;
                while (SUCCEEDED(captureClient->GetNextPacketSize(&packet)) && packet) {
                    BYTE *data = nullptr;
                    UINT32 frames = 0;
                    DWORD bufferFlags = 0;
                    if (FAILED(captureClient->GetBuffer(&data, &frames, &bufferFlags, nullptr, nullptr))) break;
                    if (capture_) {
                        if (bufferFlags & AUDCLNT_BUFFERFLAGS_SILENT) {
                            silence.assign(frames, 0.f);
                            capture_(silence.data(), frames);
                        } else
                            capture_(reinterpret_cast<const float *>(data), frames);
                    }
                    captureClient->ReleaseBuffer(frames);
                }
            } else {
                UINT32 padding = 0;
                if (FAILED(client->GetCurrentPadding(&padding))) continue;
                const UINT32 frames = bufferFrames - padding;
                BYTE *data = nullptr;
                if (!frames || FAILED(renderClient->GetBuffer(frames, &data))) continue;
                if (render_) render_(reinterpret_cast<float *>(data), frames);
                renderClient->ReleaseBuffer(frames, render_ ? 0 : AUDCLNT_BUFFERFLAGS_SILENT);
            }
        }
        client->Stop();
        CloseHandle(event);
        CloseHandle(wake_);
        wake_ = nullptr;
        if (task) AvRevertMmThreadCharacteristics(task);
    }
  public:
    /// The endpoint actually opened (set before start() returns true).
    const AudioDevice &opened() const { return opened_; }

  private:
    EDataFlow flow_;
    std::string id_;
    AudioDevice opened_;
    AudioBackend::Capture capture_;
    AudioBackend::Render render_;
    std::thread thread_;
    std::atomic_bool stopping_{};
    HANDLE wake_{};
};

class WasapiAudio final : public AudioBackend {
  public:
    ~WasapiAudio() override { stop(); }
    std::string name() const override { return "wasapi"; }
    std::vector<AudioDevice> inputs() override { return list(eCapture); }
    std::vector<AudioDevice> outputs() override { return list(eRender); }
    bool start(const std::string &inputId, const std::string &outputId, Capture capture, Render render) override {
        stop();
        error_.clear();
        output_ = std::make_unique<Stream>(eRender, outputId);
        if (!output_->start({}, std::move(render), error_)) {
            output_.reset();
            return false;
        }
        if (capture) {
            input_ = std::make_unique<Stream>(eCapture, inputId);
            std::string why;
            if (!input_->start(std::move(capture), {}, why)) {
                input_.reset();
                error_ = why;  // playback runs; the player can still hear others
            }
        }
        return true;
    }
    void stop() override {
        input_.reset();
        output_.reset();
    }
    bool hasInput() const override { return input_ != nullptr; }
    AudioDevice openedInput() const override { return input_ ? input_->opened() : AudioDevice{}; }
    std::string error() const override { return error_; }

  private:
    std::unique_ptr<Stream> input_, output_;
    std::string error_;
};

}  // namespace

std::unique_ptr<AudioBackend> makeWasapiAudio() { return std::make_unique<WasapiAudio>(); }

}  // namespace sixm::voice
