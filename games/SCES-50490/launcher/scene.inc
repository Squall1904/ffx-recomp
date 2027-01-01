// scene.inc: the launcher's picture: a dusk of our own, and over it what the window shows (view.inc), in layers. Direct3D 11, which Windows has; the shading programs are compiled at the start by Windows' own
// compiler. Without a card that can do it Windows draws it with the processor: once, a still picture.
#include <d3d11.h>
#include <dxgi1_2.h>

#include "stage_play.hpp"

namespace scene {
template <class T> struct Com {   // lets go of what it holds
    T *p = nullptr;
    Com() = default;
    Com(const Com &o) : p(o.p) { if (p) p->AddRef(); }
    Com(Com &&o) noexcept : p(o.p) { o.p = nullptr; }
    Com &operator=(Com o) noexcept { std::swap(p, o.p); return *this; }
    ~Com() { drop(); }
    void drop() { if (T *was = std::exchange(p, nullptr)) was->Release(); }
    T **out() { drop(); return &p; }
    T *operator->() const { return p; }
    operator T *() const { return p; }
};

static const char kShaders[] = R"(
cbuffer All : register(b0) { float4 place; float2 go; float strength, pad; float4 more; };
Texture2D tex : register(t0);
SamplerState smp : register(s0);
// ---- over all of the picture
struct S { float4 pos : SV_Position; float2 uv : UV; };
S all_vs(uint i : SV_VertexID) { S o; float2 p = float2(i == 1 ? 3 : -1, i == 2 ? 3 : -1); o.pos = float4(p, 0, 1); o.uv = float2(p.x * .5 + .5, .5 - p.y * .5); return o; }
// one and a half times the size to the window's: four reads, each between four dots. more: a dot of the window; how much of it is seen; 1: smaller
float4 shown_ps(S i) : SV_Target {
    float2 d = more.xy * .25; float4 c = more.w > 0 ? (tex.SampleLevel(smp, i.uv + d, 0) + tex.SampleLevel(smp, i.uv - d, 0) + tex.SampleLevel(smp, i.uv + float2(d.x, -d.y), 0) + tex.SampleLevel(smp, i.uv + float2(-d.x, d.y), 0)) / 4 : tex.SampleLevel(smp, i.uv, 0);
    return float4(c.rgb * more.z, 1);
}
// ---- the dusk of our own: no picture of the game's. more: seconds, wide / high, how much of it is seen, how far something is that is being done (-1: nothing)
float h1(float n) { return frac(sin(n * 127.1 + 3.7) * 43758.5453); }
float h2(float2 p) { return frac(sin(dot(p, float2(127.1, 311.7))) * 43758.5453); }
float n1(float x) { float i = floor(x), f = frac(x); f = f * f * (3 - 2 * f); return lerp(h1(i), h1(i + 1), f); }
float n2(float2 p) { float2 i = floor(p), f = frac(p); f = f * f * (3 - 2 * f); return lerp(lerp(h2(i), h2(i + float2(1, 0)), f.x), lerp(h2(i + float2(0, 1)), h2(i + 1), f.x), f.y); }
float f2(float2 p) { float s = 0, a = .5; for (int i = 0; i < 5; i++) { s += a * n2(p); p = p * 2.03 + 17.3; a *= .5; } return s; }
float ridge(float x, float seed, float rough) { return n1(x * 1.3 + seed) * .55 + n1(x * 3.1 + seed * 2) * .28 + n1(x * 8.3 + seed * 3) * .12 * rough + n1(x * 21 + seed * 5) * .05 * rough; }
float4 drawn_ps(S i) : SV_Target {
    float t = more.x; float2 p = float2(i.uv.x * more.y, i.uv.y), sun = float2(.60 * more.y, .465);   // (high enough that what is written below it stands on the dark land)
    float up = saturate((.50 - p.y) / .50);
    float3 c = lerp(float3(.86, .53, .27), lerp(float3(.50, .33, .28), float3(.115, .12, .165), smoothstep(.25, 1, up)), smoothstep(0, .42, up));
    float d = length((p - sun) * float2(.75, 1.25)); c += float3(.55, .30, .10) * exp(-d * 5.2) + float3(.45, .33, .18) * exp(-d * 21);
    // long banks of cloud, lit from below
    float2 q = float2(p.x * 1.15 + t * .0045, p.y * 5.4); float k = smoothstep(.46, .78, f2(q + f2(q * .6 + 9) * .7)) * smoothstep(.50, .22, p.y) * smoothstep(-.05, .16, p.y);
    float low = f2(q + float2(0, .33)); c = lerp(c, lerp(float3(.21, .16, .175), float3(.80, .46, .25), saturate(exp(-d * 2.6) + (low - .5) * .9)), k * .72);
    // land behind land, paler the further away it is
    for (int j = 0; j < 4; j++) {
        float f = j / 3.0, top = .48 + f * f * .34 - ridge(p.x * (1.15 - .5 * f) + j * 7.7, j * 13.1, 1 - f * .4) * (.075 + .10 * f);
        float3 land = lerp(float3(.52, .335, .215), float3(.062, .046, .036), pow(f, .72)); land += float3(.20, .10, .03) * exp(-abs(p.x - sun.x) * 3) * (1 - f);
        c = lerp(c, lerp(land, land * .55, saturate((p.y - top) * 2.2)), smoothstep(-.0012, .0012, p.y - top));
    }
    c += float3(.16, .085, .035) * exp(-pow((p.y - .505) * 11, 2)) * (.65 + .35 * f2(float2(p.x * 2.2 - t * .012, p.y * 6)));   // haze
    // a few slow lights over the ground
    for (int m = 0; m < 9; m++) {
        float s = m * 3.71, life = frac(t * (.021 + .013 * h1(s)) + h1(s + 1)), x = (h1(s + 2 + floor(t * (.021 + .013 * h1(s)) + h1(s + 1))) * 1.1 - .05) * more.y + .05 * sin(t * .31 + s) + .02 * sin(t * .83 + s * 2), y = .93 - life * .42 + .012 * sin(t * .6 + s);
        float e = length(p - float2(x, y)), on = smoothstep(0, .18, life) * smoothstep(1, .62, life); float3 hue = lerp(float3(1, .80, .50), float3(.62, .86, 1), step(.6, h1(s + 5)));
        c += hue * on * (exp(-e * e * 90000) * .95 + exp(-e * 95) * .20);
    }
    c *= 1 - .76 * saturate((.46 - (1 - i.uv.y)) / (.46 * .8)) * .62; c *= 1 - .22 * dot(i.uv - .5, i.uv - .5) * 2; c += (h2(i.pos.xy) - .5) / 255;
    return float4(saturate(c) * more.z, 1);
}
// ---- the window's own layers. place: left, top, right, bottom in clip space; more: how much of it is seen, how far it has come apart (0: whole), white to add
S quad_vs(uint i : SV_VertexID) { S o; float2 u = float2(i & 1, i >> 1); o.uv = u; o.pos = float4(lerp(place.x, place.z, u.x), lerp(place.y, place.w, u.y), 0, 1); return o; }
float4 layer_ps(S i) : SV_Target {
    float4 c = tex.SampleLevel(smp, i.uv, 0);
    if (more.y > 0) { float2 p = i.uv * go * float2(.07, .09); float n = .5 + (n2(p) - .5) * .62 + (n2(p * 2 + 7) - .5) * .31 + (n2(p * 4 + 19) - .5) * .155 + (n2(p * 8 + 31) - .5) * .078; c *= saturate(8 * n - .6 - 6.2 * more.y); }
    c.rgb += more.z * c.a * (1 - c.rgb / max(c.a, .001)) * step(.75, dot(c.rgb, .4) / max(c.a, .001));   // (the letters go white, their shadow stays)
    return c * more.x;
}
// a line of light: more: how much of it is seen, how bright, how far it is filled (-1: all of it); go: its size in dots
float4 line_ps(S i) : SV_Target {
    float x = i.uv.x, y = (i.uv.y - .5) * go.y, e = saturate(min(x, 1 - x) / .28), a = .75 * e * saturate(1.25 - abs(y) / max(.75 * strength, .6));
    float glow = more.y * e * exp(-y * y / (30 * strength * strength)) * .55;
    if (more.z >= 0) { float on = smoothstep(more.z + .012, more.z, x); a = lerp(.22 * saturate(1.25 - abs(y) / max(.75 * strength, .6)), .95 * saturate(1.25 - abs(y) / max(.75 * strength, .6)), on); glow = exp(-pow((x - more.z) * go.x, 2) / (900 * strength * strength) - y * y / (26 * strength * strength)) * .8 * step(.0005, more.z); }
    float3 c = float3(1, .91, .77) * a * (1 + .5 * more.y) + float3(.75, .88, 1) * glow;
    return float4(min(c, 1), a) * more.x;
}
)";

struct Constants { float place[4], go[2], strength, pad, more[4]; };
static_assert(sizeof(Constants) % 16 == 0);
enum Vs { kAllVs, kQuadVs, kVsCount };
enum Ps { kShownPs, kDrawnPs, kLayerPs, kLinePs, kPsCount };

struct Card {   // the graphics card, or Windows drawing with the processor
    Com<ID3D11Device> device;
    Com<ID3D11DeviceContext> to;
    Com<IDXGIFactory2> factory;
    bool by_processor = false;
    std::wstring name;
    bool open(bool processor) {
        const HMODULE dll = LoadLibraryW(L"d3d11.dll");
        const auto create = dll ? reinterpret_cast<PFN_D3D11_CREATE_DEVICE>(reinterpret_cast<void *>(GetProcAddress(dll, "D3D11CreateDevice"))) : nullptr;
        if (!create) return false;
        const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0};
        for (const UINT flags : {static_cast<UINT>(D3D11_CREATE_DEVICE_BGRA_SUPPORT), 0u}) {
            if (FAILED(create(nullptr, processor ? D3D_DRIVER_TYPE_WARP : D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, levels, 3, D3D11_SDK_VERSION, device.out(), nullptr, to.out()))) continue;
            Com<IDXGIDevice1> dxgi;
            Com<IDXGIAdapter> adapter;
            DXGI_ADAPTER_DESC d{};
            if (FAILED(device->QueryInterface(IID_PPV_ARGS(dxgi.out()))) || FAILED(dxgi->GetAdapter(adapter.out())) || FAILED(adapter->GetParent(IID_PPV_ARGS(factory.out())))) return false;
            adapter->GetDesc(&d), dxgi->SetMaximumFrameLatency(1);
            name = d.Description, by_processor = processor || d.VendorId == 0x1414;   // (Microsoft's own: a PC without a driver)
            return true;
        }
        return false;
    }
};
struct Programs {
    Com<ID3D11VertexShader> vs[kVsCount];
    Com<ID3D11PixelShader> ps[kPsCount];
    std::string why;
    bool make(ID3D11Device *d) {
        const HMODULE dll = LoadLibraryW(L"d3dcompiler_47.dll");
        using Compile = HRESULT(WINAPI *)(const void *, SIZE_T, const char *, const D3D_SHADER_MACRO *, ID3DInclude *, const char *, const char *, UINT, UINT, ID3DBlob **, ID3DBlob **);
        const auto compile = dll ? reinterpret_cast<Compile>(reinterpret_cast<void *>(GetProcAddress(dll, "D3DCompile"))) : nullptr;
        if (!compile) return why = "no d3dcompiler_47.dll", false;
        const auto blob = [&](const char *entry, const char *kind, Com<ID3DBlob> &b) {
            Com<ID3DBlob> says;
            const HRESULT r = compile(kShaders, sizeof kShaders - 1, "scene", nullptr, nullptr, entry, kind, 1u << 15, 0, b.out(), says.out());   // (the best code)
            if (FAILED(r)) why += std::string(entry) + ": " + (says ? std::string(static_cast<const char *>(says->GetBufferPointer()), says->GetBufferSize()) : "?") + "\n";
            return SUCCEEDED(r);
        };
        static const char *const v[] = {"all_vs", "quad_vs"}, *const p[] = {"shown_ps", "drawn_ps", "layer_ps", "line_ps"};
        bool ok = true;
        for (int i = 0; i < kVsCount; ++i) {
            Com<ID3DBlob> b;
            ok = blob(v[i], "vs_4_0", b) && SUCCEEDED(d->CreateVertexShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, vs[i].out())) && ok;
        }
        for (int i = 0; i < kPsCount; ++i) {
            Com<ID3DBlob> b;
            ok = blob(p[i], "ps_4_0", b) && SUCCEEDED(d->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, ps[i].out())) && ok;
        }
        return ok;
    }
};

class Screen {
public:
    Card card;
    Programs programs;
    std::string log;
    double worked_ms = 0;   // how long the card took for a picture, about
    int width() const { return W; }
    int height() const { return H; }

    bool open(HWND window, bool processor) {   // the card and the programs; may be called by the thread that loads
        close();
        if (!card.open(processor)) return false;
        if (!programs.make(card.device)) return log += programs.why, false;
        ID3D11Device *d = card.device;
        const D3D11_BUFFER_DESC k{sizeof(Constants), D3D11_USAGE_DYNAMIC, D3D11_BIND_CONSTANT_BUFFER, D3D11_CPU_ACCESS_WRITE, 0, 0};
        bool ok = SUCCEEDED(d->CreateBuffer(&k, nullptr, constants.out()));
        D3D11_SAMPLER_DESC s{};
        s.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR, s.AddressU = s.AddressV = s.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP, s.MaxLOD = D3D11_FLOAT32_MAX;
        ok = SUCCEEDED(d->CreateSamplerState(&s, plain.out())) && ok;
        D3D11_BLEND_DESC b{};
        b.RenderTarget[0] = {TRUE, D3D11_BLEND_ONE, D3D11_BLEND_INV_SRC_ALPHA, D3D11_BLEND_OP_ADD, D3D11_BLEND_ONE, D3D11_BLEND_INV_SRC_ALPHA, D3D11_BLEND_OP_ADD, D3D11_COLOR_WRITE_ENABLE_ALL};
        ok = SUCCEEDED(d->CreateBlendState(&b, over.out())) && ok;
        D3D11_DEPTH_STENCIL_DESC z{};
        ok = SUCCEEDED(d->CreateDepthStencilState(&z, flat.out())) && ok;
        D3D11_RASTERIZER_DESC r{};
        r.FillMode = D3D11_FILL_SOLID, r.CullMode = D3D11_CULL_NONE, r.DepthClipEnable = TRUE;
        ok = SUCCEEDED(d->CreateRasterizerState(&r, raster.out())) && ok;
        for (auto &q : clocks) {
            const D3D11_QUERY_DESC whole{D3D11_QUERY_TIMESTAMP_DISJOINT, 0}, at{D3D11_QUERY_TIMESTAMP, 0};
            d->CreateQuery(&whole, q.whole.out()), d->CreateQuery(&at, q.from.out()), d->CreateQuery(&at, q.to.out());
        }
        hwnd = window;
        log += "drawn by " + to_utf8(card.name) + (card.by_processor ? " (the processor)" : "") + "\n";
        return ok;
    }
    void close() {   // everything on the card goes: before the game starts
        chain.drop(), back.drop();
        if (card.to) card.to->ClearState(), card.to->Flush();
        std::string kept = std::move(log);
        *this = Screen(Tag{}), log = std::move(kept);
    }
    Screen() = default;
    bool is_open() const { return card.device && hwnd; }
    void size(int w, int h) {   // the window's
        if (w == W && h == H && picture_view) return;
        W = std::max(16, w), H = std::max(16, h), targets();
    }
    bool lost() { return !card.device || FAILED(card.device->GetDeviceRemovedReason()); }

    // ---- the dusk of our own, into its own picture. clock: its seconds
    void draw_picture(double clock) {
        if (!picture_to) return;
        begin_clock();
        ID3D11DeviceContext *c = card.to;
        ID3D11RenderTargetView *const t = picture_to;
        ID3D11ShaderResourceView *const none = nullptr;
        c->PSSetShaderResources(0, 1, &none);
        viewport(PW, PH), c->OMSetRenderTargets(1, &t, nullptr), c->OMSetDepthStencilState(flat, 0), c->RSSetState(raster);
        k = {}, set4(k.more, clock, static_cast<double>(W) / H, 1, -1), all_of_it(kDrawnPs, over);
        end_clock();
    }
    // ---- the window: the picture, then the layers over it
    bool begin_window(double seen) {
        ID3D11DeviceContext *c = card.to;
        if (!back && !take_back()) return false;
        ID3D11RenderTargetView *const t = back;
        viewport(W, H), c->OMSetRenderTargets(1, &t, nullptr), c->OMSetDepthStencilState(flat, 0), c->RSSetState(raster);
        ID3D11SamplerState *const s = plain;
        ID3D11ShaderResourceView *const v = picture_view;
        c->PSSetSamplers(0, 1, &s), c->PSSetShaderResources(0, 1, &v);
        k = {}, set4(k.more, 1.0 / W, 1.0 / H, seen, PW > W ? 1 : 0), all_of_it(kShownPs, over);
        return true;
    }
    struct Rect { double x, y, w, h; };
    void layer(ID3D11ShaderResourceView *what, const Rect &r, double seen, double apart = 0, double white = 0, double units_w = 1, double units_h = 1) {   // units: the layer's size in the drawing's own units
        if (!what || seen <= .002) return;
        k = {}, box(r), set4(k.more, seen, apart, white, 0), k.go[0] = static_cast<float>(units_w), k.go[1] = static_cast<float>(units_h);
        card.to->PSSetShaderResources(0, 1, &what), quad(kLayerPs, over);
    }
    void line(const Rect &r, double unit, double seen, double bright, double filled = -1) {   // unit: dots of the window for one of the drawing's
        if (seen <= .002) return;
        k = {}, box(r), set4(k.more, seen, bright, filled, 0), k.go[0] = static_cast<float>(r.w), k.go[1] = static_cast<float>(r.h), k.strength = static_cast<float>(unit), quad(kLinePs, over);
    }
    bool show(bool wait) { return chain && SUCCEEDED(chain->Present(wait ? 1 : 0, 0)); }
    Com<ID3D11ShaderResourceView> upload(const void *bgra, int w, int h, int stride) {
        Com<ID3D11Texture2D> t;
        Com<ID3D11ShaderResourceView> v;
        const D3D11_TEXTURE2D_DESC e{static_cast<UINT>(w), static_cast<UINT>(h), 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM, {1, 0}, D3D11_USAGE_IMMUTABLE, D3D11_BIND_SHADER_RESOURCE, 0, 0};
        const D3D11_SUBRESOURCE_DATA from{bgra, static_cast<UINT>(stride), 0};
        if (SUCCEEDED(card.device->CreateTexture2D(&e, &from, t.out()))) card.device->CreateShaderResourceView(t, nullptr, v.out());
        return v;
    }
    // What is in the window's picture now, to look at it (FFX_LAUNCHER_SHOT): b, g, r, a
    bool read(std::vector<unsigned char> &to) {
        Com<ID3D11Texture2D> from, copy;
        if (!chain || FAILED(chain->GetBuffer(0, IID_PPV_ARGS(from.out())))) return false;
        D3D11_TEXTURE2D_DESC e{};
        from->GetDesc(&e);
        e.Usage = D3D11_USAGE_STAGING, e.BindFlags = 0, e.CPUAccessFlags = D3D11_CPU_ACCESS_READ, e.MiscFlags = 0;
        D3D11_MAPPED_SUBRESOURCE m{};
        if (FAILED(card.device->CreateTexture2D(&e, nullptr, copy.out()))) return false;
        card.to->CopyResource(copy, from);
        if (FAILED(card.to->Map(copy, 0, D3D11_MAP_READ, 0, &m))) return false;
        to.resize(static_cast<size_t>(W) * H * 4);
        for (int y = 0; y < H; ++y) std::memcpy(&to[static_cast<size_t>(y) * W * 4], static_cast<const unsigned char *>(m.pData) + static_cast<size_t>(y) * m.RowPitch, static_cast<size_t>(W) * 4);
        card.to->Unmap(copy, 0);
        return true;
    }
    // A card that needs too long for a picture draws a smaller one: 1.5 times the window, 1.25, as large as it, and without its own smoothing at last
    void easier() {
        if (card.by_processor || times < 20 || worked_ms < 11 || ease >= 3 || GetTickCount64() - eased < 3000) return;
        ++ease, eased = GetTickCount64(), times = 0;
        log += "the card needs too long: a smaller picture (" + std::to_string(ease) + ")\n";
        picture_view.drop(), size(W, H);
    }
    int quality() const { return ease; }
    int picture_width() const { return PW; }
    int picture_height() const { return PH; }

private:
    struct Tag {};
    explicit Screen(Tag) {}
    HWND hwnd = nullptr;
    int W = 0, H = 0, PW = 0, PH = 0, ease = 0;
    ULONGLONG eased = 0;
    Com<IDXGISwapChain1> chain;
    Com<ID3D11RenderTargetView> back, picture_to;
    Com<ID3D11Texture2D> picture;
    Com<ID3D11ShaderResourceView> picture_view;
    Com<ID3D11Buffer> constants;
    Com<ID3D11SamplerState> plain;
    Com<ID3D11BlendState> over;
    Com<ID3D11DepthStencilState> flat;
    Com<ID3D11RasterizerState> raster;
    struct Clock { Com<ID3D11Query> whole, from, to; bool on = false; } clocks[4];
    unsigned clock_no = 0;
    unsigned clock_beat = 0;
    int times = 0;   // how often it was measured at this size
    bool timed = false;
    Constants k{};

    static void set4(float *to, double a, double b, double c, double d) { to[0] = static_cast<float>(a), to[1] = static_cast<float>(b), to[2] = static_cast<float>(c), to[3] = static_cast<float>(d); }
    void begin_clock() {   // how long the card takes: read some pictures later
        Clock &c = clocks[clock_no % 4];
        if (!c.whole || !c.from || !c.to) return;
        if (c.on) {
            D3D11_QUERY_DATA_TIMESTAMP_DISJOINT d{};
            UINT64 a = 0, b = 0;
            if (card.to->GetData(c.whole, &d, sizeof d, D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK || card.to->GetData(c.from, &a, 8, 0) != S_OK || card.to->GetData(c.to, &b, 8, 0) != S_OK) return;
            if (!d.Disjoint && d.Frequency && b > a) { const double ms = static_cast<double>(b - a) * 1000 / static_cast<double>(d.Frequency); worked_ms = times ? worked_ms + (ms - worked_ms) * .08 : ms, ++times; }
            c.on = false;
        }
        timed = ++clock_beat % 8 == 0;   // (now and then is enough)
        if (timed) card.to->Begin(c.whole), card.to->End(c.from), c.on = true;
    }
    void end_clock() {
        Clock &c = clocks[clock_no % 4];
        if (!c.on || !timed) return;
        card.to->End(c.to), card.to->End(c.whole), card.to->Flush(), timed = false, ++clock_no;   // (handed to the card at once: left for Present, the wait for the screen counted as work, and a fast card got the smaller picture)
    }
    void viewport(int w, int h) { const D3D11_VIEWPORT v{0, 0, static_cast<float>(w), static_cast<float>(h), 0, 1}; card.to->RSSetViewports(1, &v); }
    bool take_back() {
        Com<ID3D11Texture2D> t;
        return chain && SUCCEEDED(chain->GetBuffer(0, IID_PPV_ARGS(t.out()))) && SUCCEEDED(card.device->CreateRenderTargetView(t, nullptr, back.out()));
    }
    void targets() {
        ID3D11Device *d = card.device;
        if (!d) return;
        card.to->ClearState(), back.drop();
        if (chain) chain->ResizeBuffers(0, static_cast<UINT>(W), static_cast<UINT>(H), DXGI_FORMAT_UNKNOWN, 0);
        else {
            DXGI_SWAP_CHAIN_DESC1 e{};
            e.Width = static_cast<UINT>(W), e.Height = static_cast<UINT>(H), e.Format = DXGI_FORMAT_B8G8R8A8_UNORM, e.SampleDesc.Count = 1, e.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT, e.BufferCount = 2;
            for (const DXGI_SWAP_EFFECT how : {static_cast<DXGI_SWAP_EFFECT>(4), DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL, DXGI_SWAP_EFFECT_DISCARD}) {   // (4: flip and discard, Windows 10)
                e.SwapEffect = how, e.Scaling = how == DXGI_SWAP_EFFECT_DISCARD ? DXGI_SCALING_STRETCH : DXGI_SCALING_NONE;
                if (SUCCEEDED(card.factory->CreateSwapChainForHwnd(d, hwnd, &e, nullptr, nullptr, chain.out()))) break;
            }
            card.factory->MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER | DXGI_MWA_NO_WINDOW_CHANGES);
        }
        PW = std::max(16, W >> ease), PH = std::max(16, H >> ease);   // (it is soft: a slow card draws it smaller)
        picture.drop(), picture_view.drop(), picture_to.drop();
        const D3D11_TEXTURE2D_DESC e{static_cast<UINT>(PW), static_cast<UINT>(PH), 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE, 0, 0};
        d->CreateTexture2D(&e, nullptr, picture.out());
        if (picture) d->CreateRenderTargetView(picture, nullptr, picture_to.out()), d->CreateShaderResourceView(picture, nullptr, picture_view.out());
    }
    void send() {
        D3D11_MAPPED_SUBRESOURCE m{};
        if (SUCCEEDED(card.to->Map(constants, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) std::memcpy(m.pData, &k, sizeof k), card.to->Unmap(constants, 0);
        ID3D11Buffer *const b = constants;
        card.to->VSSetConstantBuffers(0, 1, &b), card.to->PSSetConstantBuffers(0, 1, &b);
    }
    void use(Vs v, int p, ID3D11InputLayout *in, D3D11_PRIMITIVE_TOPOLOGY how = D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST) {
        card.to->VSSetShader(programs.vs[v], nullptr, 0), card.to->PSSetShader(p < 0 ? nullptr : programs.ps[p].p, nullptr, 0), card.to->IASetInputLayout(in), card.to->IASetPrimitiveTopology(how);
    }
    void all_of_it(Ps p, ID3D11BlendState *b) { use(kAllVs, p, nullptr), card.to->OMSetBlendState(b, nullptr, ~0u), send(), card.to->Draw(3, 0); }
    void quad(Ps p, ID3D11BlendState *b) {
        ID3D11SamplerState *const s = plain;
        card.to->PSSetSamplers(0, 1, &s), use(kQuadVs, p, nullptr, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP), card.to->OMSetBlendState(b, nullptr, ~0u), send(), card.to->Draw(4, 0);
    }
    void box(const Rect &r) { set4(k.place, r.x / W * 2 - 1, 1 - r.y / H * 2, (r.x + r.w) / W * 2 - 1, 1 - (r.y + r.h) / H * 2); }
};
}  // namespace scene
