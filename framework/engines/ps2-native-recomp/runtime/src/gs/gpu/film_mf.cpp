#include "film_mf.hpp"

#include "ps2/os.hpp"

#include <cstdio>
#include <cstring>

#ifndef _WIN32

namespace ps2::gs::gpu::filmfile {
bool ready() { return false; }
void stay_awake() {}
std::unique_ptr<Writer> write(const std::string &, std::uint32_t, std::uint32_t, std::uint32_t, bool, std::string &why) { why = "only on Windows"; return nullptr; }
std::unique_ptr<Reader> read(const std::string &, std::uint32_t, std::uint32_t) { return nullptr; }
}

#else

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <initguid.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#include <codecapi.h>

namespace ps2::gs::gpu::filmfile {
namespace {

constexpr LONGLONG kPicture = 400000;   // a 25th of a second, in units of 100 ns

template <typename T> struct Com {   // released when it goes
    T *p = nullptr;
    Com() = default;
    Com(const Com &) = delete;
    Com &operator=(const Com &) = delete;
    ~Com() { if (p) p->Release(); }
    T **operator&() { if (p) p->Release(), p = nullptr; return &p; }
    T *operator->() const { return p; }
    explicit operator bool() const { return p != nullptr; }
};

struct Library {
    bool there = false;
    HRESULT(WINAPI *startup)(ULONG, DWORD) = nullptr;
    HRESULT(WINAPI *attributes)(IMFAttributes **, UINT32) = nullptr;
    HRESULT(WINAPI *media_type)(IMFMediaType **) = nullptr;
    HRESULT(WINAPI *sample)(IMFSample **) = nullptr;
    HRESULT(WINAPI *buffer)(DWORD, IMFMediaBuffer **) = nullptr;
    HRESULT(WINAPI *sink)(LPCWSTR, IMFByteStream *, IMFAttributes *, IMFSinkWriter **) = nullptr;
    HRESULT(WINAPI *source)(LPCWSTR, IMFAttributes *, IMFSourceReader **) = nullptr;
    HRESULT(WINAPI *com)(LPVOID, DWORD) = nullptr;
    Library() {
        const auto from = [](const wchar_t *dll) { return LoadLibraryExW(dll, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32); };
        const HMODULE plat = from(L"mfplat.dll"), rw = from(L"mfreadwrite.dll"), ole = from(L"ole32.dll");
        if (!plat || !rw || !ole) return;
        const auto get = [](HMODULE m, const char *name, auto &to) { to = reinterpret_cast<std::remove_reference_t<decltype(to)>>(reinterpret_cast<void *>(GetProcAddress(m, name))); return to != nullptr; };
        if (!get(ole, "CoInitializeEx", com)) return;
        com(nullptr, COINIT_MULTITHREADED);
        there = get(plat, "MFStartup", startup) && get(plat, "MFCreateAttributes", attributes) && get(plat, "MFCreateMediaType", media_type) && get(plat, "MFCreateSample", sample) &&
                get(plat, "MFCreateMemoryBuffer", buffer) && get(rw, "MFCreateSinkWriterFromURL", sink) && get(rw, "MFCreateSourceReaderFromURL", source) && SUCCEEDED(startup(MF_VERSION, MFSTARTUP_LITE));
    }
};
Library &library() { static Library l; return l; }
void this_thread() { static thread_local bool once = false; if (!once && library().com) once = true, library().com(nullptr, COINIT_MULTITHREADED); }

std::wstring wide(const std::string &s) {
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}
std::string hex(const char *what, HRESULT hr) { char t[96]; std::snprintf(t, sizeof t, "%s: 0x%08lX", what, static_cast<unsigned long>(hr)); return t; }
UINT64 two(UINT32 a, UINT32 b) { return static_cast<UINT64>(a) << 32 | b; }
void picture_type(IMFMediaType *t, const GUID &kind, std::uint32_t w, std::uint32_t h) {
    t->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video), t->SetGUID(MF_MT_SUBTYPE, kind);
    t->SetUINT64(MF_MT_FRAME_SIZE, two(w, h)), t->SetUINT64(MF_MT_FRAME_RATE, two(25, 1)), t->SetUINT64(MF_MT_PIXEL_ASPECT_RATIO, two(1, 1));
    t->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    t->SetUINT32(MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT709), t->SetUINT32(MF_MT_VIDEO_PRIMARIES, MFVideoPrimaries_BT709), t->SetUINT32(MF_MT_TRANSFER_FUNCTION, MFVideoTransFunc_709);
    t->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_16_235);
}

class WriterMf final : public Writer {
public:
    Com<IMFSinkWriter> sink;
    DWORD stream = 0;
    DWORD bytes = 0;
    LONGLONG at = 0;
    bool bad = false;
    std::string name;
    std::string encoder() const override { return name; }
    bool add(const std::uint8_t *nv12) override {
        this_thread();
        Library &l = library();
        Com<IMFMediaBuffer> buffer;
        Com<IMFSample> sample;
        BYTE *to = nullptr;
        if (bad || FAILED(l.buffer(bytes, &buffer)) || FAILED(buffer->Lock(&to, nullptr, nullptr))) return bad = true, false;
        std::memcpy(to, nv12, bytes);
        buffer->Unlock(), buffer->SetCurrentLength(bytes);
        if (FAILED(l.sample(&sample)) || FAILED(sample->AddBuffer(buffer.p))) return bad = true, false;
        sample->SetSampleTime(at), sample->SetSampleDuration(kPicture), at += kPicture;
        if (FAILED(sink->WriteSample(stream, sample.p))) bad = true;
        return !bad;
    }
    bool close() override {
        this_thread();
        return !bad && sink && SUCCEEDED(sink->Finalize());
    }
};

class ReaderMf final : public Reader {
public:
    Com<IMFSourceReader> source;
    std::uint32_t w = 0, h = 0, from = 0;
    bool seek(std::uint32_t picture) override {
        this_thread();
        const GUID in_time{};   // (GUID_NULL: units of 100 ns)
        PROPVARIANT v;
        std::memset(&v, 0, sizeof v);
        v.vt = VT_I8, v.hVal.QuadPart = static_cast<LONGLONG>(picture) * kPicture + kPicture / 4;   // (it goes to the whole picture before; the ones up to this one are passed over)
        from = picture;
        return SUCCEEDED(source->SetCurrentPosition(in_time, v));
    }
    bool next(std::vector<std::uint8_t> &nv12, std::uint32_t &picture) override {
        this_thread();
        for (;;) {
            DWORD flags = 0;
            LONGLONG time = 0;
            Com<IMFSample> sample;
            if (FAILED(source->ReadSample(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), 0, nullptr, &flags, &time, &sample)) || (flags & (MF_SOURCE_READERF_ERROR | MF_SOURCE_READERF_ENDOFSTREAM))) return false;
            if (!sample) continue;
            picture = static_cast<std::uint32_t>((time + kPicture / 2) / kPicture);
            if (picture < from) continue;
            Com<IMFMediaBuffer> buffer;
            if (FAILED(sample->ConvertToContiguousBuffer(&buffer))) return false;
            const std::size_t size = static_cast<std::size_t>(w) * h * 3 / 2;
            nv12.resize(size);
            Com<IMF2DBuffer> flat;
            if (SUCCEEDED(buffer->QueryInterface(IID_IMF2DBuffer, reinterpret_cast<void **>(&flat)))) {
                DWORD length = 0;
                if (SUCCEEDED(flat->GetContiguousLength(&length)) && length == size) return SUCCEEDED(flat->ContiguousCopyTo(nv12.data(), length));
            }
            BYTE *p = nullptr;
            DWORD length = 0;
            if (FAILED(buffer->Lock(&p, nullptr, &length))) return false;
            const bool whole = length >= size;
            if (whole) std::memcpy(nv12.data(), p, size);
            buffer->Unlock();
            return whole;
        }
    }
};

}  // namespace

bool ready() { return library().there; }
void stay_awake() { SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED); }

std::unique_ptr<Writer> write(const std::string &path, std::uint32_t width, std::uint32_t height, std::uint32_t kbits, bool hardware, std::string &why) {
    if (!ready()) return why = "Windows' Media Foundation is not there", nullptr;
    this_thread();
    Library &l = library();
    auto out = std::make_unique<WriterMf>();
    Com<IMFAttributes> a, e;
    Com<IMFMediaType> to, from;
    HRESULT hr;
    l.attributes(&a, 4);
    a->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, hardware ? TRUE : FALSE), a->SetUINT32(MF_SINK_WRITER_DISABLE_THROTTLING, 0);
    a->SetGUID(MF_TRANSCODE_CONTAINERTYPE, MFTranscodeContainerType_MPEG4);
    if (FAILED(hr = l.sink(wide(path).c_str(), nullptr, a.p, &out->sink))) { why = hex("no file", hr); return nullptr; }
    l.media_type(&to), picture_type(to.p, MFVideoFormat_H264, width, height);
    to->SetUINT32(MF_MT_AVG_BITRATE, kbits * 1000), to->SetUINT32(MF_MT_MPEG2_PROFILE, eAVEncH264VProfile_High);
    if (FAILED(hr = out->sink->AddStream(to.p, &out->stream))) { why = hex("no H.264", hr); return nullptr; }
    l.media_type(&from), picture_type(from.p, MFVideoFormat_NV12, width, height);
    from->SetUINT32(MF_MT_DEFAULT_STRIDE, width), from->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT, TRUE), from->SetUINT32(MF_MT_FIXED_SIZE_SAMPLES, TRUE);
    l.attributes(&e, 8);
    e->SetUINT32(CODECAPI_AVEncCommonRateControlMode, eAVEncCommonRateControlMode_PeakConstrainedVBR), e->SetUINT32(CODECAPI_AVEncCommonMeanBitRate, kbits * 1000);
    e->SetUINT32(CODECAPI_AVEncCommonMaxBitRate, kbits * 3000), e->SetUINT32(CODECAPI_AVEncMPVGOPSize, 25), e->SetUINT32(CODECAPI_AVEncMPVDefaultBPictureCount, 0);
    e->SetUINT32(CODECAPI_AVEncCommonQualityVsSpeed, 100);
    if (FAILED(hr = out->sink->SetInputMediaType(out->stream, from.p, e.p)) && FAILED(hr = out->sink->SetInputMediaType(out->stream, from.p, nullptr))) { why = hex("these pictures are not taken", hr); return nullptr; }
    if (FAILED(hr = out->sink->BeginWriting())) { why = hex("it does not begin", hr); return nullptr; }
    out->bytes = width * height * 3 / 2;
    out->name = hardware ? "the graphics card's" : "Windows' own";
    // which one it is, really
    Com<IMFSinkWriterEx> ex;
    if (SUCCEEDED(out->sink->QueryInterface(IID_IMFSinkWriterEx, reinterpret_cast<void **>(&ex)))) {
        for (DWORD i = 0; i < 4; ++i) {
            GUID category;
            Com<IMFTransform> t;
            if (FAILED(ex->GetTransformForStream(out->stream, i, &category, &t))) break;
            Com<IMFAttributes> ta;
            UINT32 n = 0;
            if (category == MFT_CATEGORY_VIDEO_ENCODER && SUCCEEDED(t->GetAttributes(&ta)) && ta) {
                const bool on_card = SUCCEEDED(ta->GetStringLength(MFT_ENUM_HARDWARE_URL_Attribute, &n));
                out->name = on_card ? "the graphics card's" : "Windows' own";
            }
        }
    }
    return out;
}

std::unique_ptr<Reader> read(const std::string &path, std::uint32_t width, std::uint32_t height) {
    if (!ready()) return nullptr;
    this_thread();
    Library &l = library();
    auto in = std::make_unique<ReaderMf>();
    Com<IMFAttributes> a;
    l.attributes(&a, 2);
    a->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, FALSE);
    if (FAILED(l.source(wide(path).c_str(), a.p, &in->source))) return nullptr;
    Com<IMFMediaType> t;
    l.media_type(&t);
    t->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video), t->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
    if (FAILED(in->source->SetCurrentMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), nullptr, t.p))) return nullptr;
    Com<IMFMediaType> now;
    UINT64 size = 0;
    if (FAILED(in->source->GetCurrentMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), &now)) || FAILED(now->GetUINT64(MF_MT_FRAME_SIZE, &size)) || size != two(width, height)) return nullptr;
    in->w = width, in->h = height;
    return in;
}

}  // namespace ps2::gs::gpu::filmfile

#endif
