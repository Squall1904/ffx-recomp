// scene.inc: the launcher's picture. The campsite of stage.hpp as the game draws it (its shapes, textures, clouds and lights, moved on between the game's own pictures), with the light and the shadows of the
// camp fire, which the game leaves out in this shot; over it what the window shows (view.inc), in layers. Direct3D 11, which Windows has; the shading programs are compiled at the start by Windows' own compiler.
// Drawn at one and a half times the size of the window (not of the screen) and scaled down, with the card's own smoothing on top. While there is no campsite on this PC yet a dusk of our own is drawn in its place.
// Without a card that can do it Windows draws it with the processor: once, a still picture.
#include <d3d11.h>
#include <dxgi1_2.h>

#include "motes.hpp"           // the pyreflies at the word Play

namespace scene {
using stage::u32;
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
cbuffer All : register(b0) { float4 fit; float4 fog; float4 fire; row_major float4x4 cam; row_major float4x4 lamp; float4 place; float2 turn, go; float moved, next, grain, strength; float ring, blended, add, land; float lid, shade, mixv, kind; float4 more; };
Texture2D tex : register(t0); Texture2D tex2 : register(t1); Texture2D dark : register(t2);
SamplerState smp : register(s0); SamplerComparisonState cmp : register(s1);
static const float2 F = float2(CAMX, CAMY);
static const float FAR = DEPTHA, NEAR = DEPTHB;
struct V { float4 pos : SV_Position; float2 uv : UV; float4 col : COL; float3 eye : EYE; float3 nor : NOR; float2 flat2 : FLAT; float fogv : FOG; };
float2 at(float2 p) { return float2((p.x - 256) * fit.x + fit.z, (p.y - 416) * fit.y + fit.w); }
// the chip's depth is larger the nearer something is: kept that way round
float depth(float z) { return z / 4e6; }
float4 seen(float3 p) { float w = FAR / (p.z + NEAR); float3 e = mul(cam, float4((p.x - 256) * w / F.x, (p.y - 208) * w / F.y, w, 1)).xyz; return float4(256 + e.x * F.x / e.z, 208 + e.y * F.y / e.z, FAR / e.z - NEAR, e.z); }

V mesh_vs(float4 a : A, float2 st : B, float4 c : C, uint4 n : D) {
    V o; float4 v = a; o.uv = st;
    if (ring > 0) {   // the clouds that go round
        float3 p = a.xyz - float3(AXISX, 0, AXISZ);
        p = float3(p.x * turn.x + p.z * turn.y, p.y, p.z * turn.x - p.x * turn.y) + float3(AXISX, 0, AXISZ);
        float3 e = float3(dot(p, float3(R0, R3, R6)), dot(p, float3(R1, R4, R7)), dot(p, float3(R2, R5, R8))) + float3(T0, T1, T2);
        v = float4(256 + e.x * F.x / e.z, 208 + e.y * F.y / e.z, FAR / e.z - NEAR, 1 / e.z);
        if (e.z < 1) v = float4(1e6, 1e6, 0, 1);
    }
    float w = 1 / v.w;
    if (ring <= 0) o.uv *= w;
    o.flat2 = float2((v.x - 256) * w, (208 - v.y) * w); o.col = c * (255.0 / 128); o.fogv = n.x / 255.0; o.eye = float3((v.x - 256) * w / F.x, (v.y - 208) * w / F.y, w);
    o.nor = (float3(n.yzw) - 256 * (n.yzw > 127)) / 127;
    float4 g = float4(v.xyz, w);
    if (moved > 0) { g = seen(v.xyz); if (v.w == 1) g.w = 1; }
    o.pos = float4(at(g.xy) * g.w, depth(g.z) * g.w, g.w);
    return o;
}
V body_vs(float4 a : A, float4 b : E, float2 st : B, float4 c : C, float4 n : D) {
    V o; o.eye = lerp(a.xyz, b.xyz, mixv) * place.w + place.xyz;
    float3 e = moved > 0 ? mul(cam, float4(o.eye, 1)).xyz : o.eye;
    float2 v = float2(256 + e.x * F.x / e.z, 208 + e.y * F.y / e.z);
    o.uv = st; o.flat2 = 0; o.col = c * (255.0 / 128); o.fogv = 1; o.nor = n.xyz; o.pos = float4(at(v) * e.z, depth(FAR / e.z - NEAR) * e.z, e.z);
    return o;
}
float4 dark_vs(float4 a : A, float4 b : E) : SV_Position { return mul(lamp, float4(lerp(a.xyz, b.xyz, mixv) * place.w + place.xyz, 1)); }

// The console's textures are small: where one is seen larger than it is, it is read with a sharper filter than the card's own
float4 sharp(float2 q, float2 gx, float2 gy) {
    float2 n; tex.GetDimensions(n.x, n.y);
    float2 dx = gx * n, dy = gy * n; float big = saturate(1 - max(dot(dx, dx), dot(dy, dy)) * 1.6); float4 a = tex.SampleGrad(smp, q, gx, gy);
    if (big <= 0) return a;
    float2 p = q * n, c = floor(p - .5) + .5, f = p - c, w0 = f * (-.5 + f * (1 - .5 * f)), w1 = 1 + f * f * (-2.5 + 1.5 * f), w2 = f * (.5 + f * (2 - 1.5 * f)), w3 = f * f * (-.5 + .5 * f), w = w1 + w2, m = (c + w2 / w) / n, l = (c - 1) / n, h = (c + 2) / n;
    float4 b = tex.SampleGrad(smp, float2(m.x, l.y), gx, gy) * w.x * w0.y + tex.SampleGrad(smp, float2(l.x, m.y), gx, gy) * w0.x * w.y + tex.SampleGrad(smp, m, gx, gy) * w.x * w.y + tex.SampleGrad(smp, float2(h.x, m.y), gx, gy) * w3.x * w.y + tex.SampleGrad(smp, float2(m.x, h.y), gx, gy) * w.x * w3.y;
    b /= w.x * (w0.y + w.y + w3.y) + w.y * (w0.x + w3.x);
    return lerp(a, saturate(b), big);
}
// Rock and sand by the camera: a fine grain (the same texture, small) where the console's has nothing more to show. It lies on the still camera's picture, twice as fine at twice the distance, and stays on the ground
// when the camera moves
float lum(float2 q, float2 gx, float2 gy) { return dot(tex.SampleGrad(smp, frac(q), gx, gy).rgb, .333); }
float rock(float2 p, float w, float2 gx, float2 gy) { float k = log2(w / 22), f = floor(k); return lerp(lum(p * exp2(f), gx * exp2(f), gy * exp2(f)), lum(p * exp2(f + 1) + .37, gx * exp2(f + 1), gy * exp2(f + 1)), k - f); }
float fire_lit(float3 e, float2 px) {   // how much of the fire's light gets here
    float4 p = mul(lamp, float4(e, 1));
    if (p.w < .5) return 1;
    float3 c = p.xyz / p.w; float2 u = c.xy * float2(.5, -.5) + .5;
    if (any(abs(u - .5) > .495)) return 1;
    float s = 0, r = .0022 + .0035 * smoothstep(12, 60, p.w), a = 6.283 * frac(52.98 * frac(dot(px, float2(.0671, .00584))));
    for (int i = 0; i < 12; i++) { float k = sqrt((i + .5) / 12) * r, t = a + i * 2.4; s += dark.SampleCmpLevelZero(cmp, u + k * float2(cos(t), sin(t)), c.z - .0006); }
    return s / 12;
}
// Yuna's eyes are real here, but the game never closes their lids in this scene: a fold of skin that comes down over them, with the lashes at its edge. p: dots of the texture; both eyes lie side by side in it
float4 lids(float4 s, float2 p) {
    for (int i = 0; i < 2; i++) {
        float2 c = float2(i == 0 ? 278.5 : 325.4, 191.5); float t = (p.x - c.x) / 23;
        if (abs(t) < 1) {
            float y = lerp(c.y - 12, c.y + 11, lid) + 2.5 * t * t * (1 - 2 * lid);
            s.rgb = lerp(s.rgb, float3(.59, .42, .335) * (1 - .12 * smoothstep(-9, 0, p.y - y)), 1 - smoothstep(y - .5, y + .5, p.y));
            s.rgb = lerp(s.rgb, float3(.15, .08, .055), .92 * smoothstep(0, .12, lid) * (1 - smoothstep(.6, 1.7, abs(p.y - y))));
        }
    }
    return s;
}
float4 mesh_ps(V i) : SV_Target {
    float2 q = i.uv + go, gx = ddx(i.uv), gy = ddy(i.uv); float w = i.eye.z; float2 g = float2(i.flat2.x, i.flat2.y * 1.75) / w * grain, ggx = ddx(g), ggy = ddy(g);
    float4 s = sharp(q, gx, gy);
    if (lid > 0) s = lids(s, q * float2(512, 256));
    if (next > 0) s = lerp(s, tex2.SampleGrad(smp, q, gx, gy), next);
    if (land > 0) { float v = dot(tex.SampleLevel(smp, q, 8).rgb, .333); s.rgb *= clamp(1 + .8 * (rock(g, w, ggx, ggy) / v - 1), .45, 1.7); }
    float3 warm = 0;
    if (fire.w > 0 && dot(i.nor, i.nor) > .2) {
        float3 l = fire.xyz - i.eye; float d = dot(l, l);
        warm = float3(1, .47, .15) * fire.w * max(0, (dot(normalize(i.nor), normalize(l)) + .15) / 1.15) / (1 + d / 900) / (1 + d / 9000);
        if (shade > 0) { float o = fire_lit(i.eye, i.pos.xy); warm *= o; s.rgb *= lerp(1 - .42 / (1 + d / 2600), 1, o); }
    }
    float3 c = lerp(fog.rgb, min(s.rgb * (i.col.rgb + warm), 1), i.fogv); float al = blended > 0 ? min(s.a * i.col.a, 1) : 1;
    if (al < .004) discard;
    if (add > 0 && strength > 0) al = strength;
    return add > 0 ? float4(c * al, 0) : float4(c * al, al);
}
struct L { float4 pos : SV_Position; float2 uv : UV; float4 col : COL; };
L light_vs(float3 a : A, float2 st : B, float4 c : C) { L o; o.uv = st; o.col = c; float3 g = moved > 0 ? seen(a).xyz : a; o.pos = float4(at(g.xy), depth(g.z), 1); return o; }
float4 light_ps(L i) : SV_Target {
    if (kind == 2) { float r = length(i.uv) / .385; return float4(min(i.col.rgb, 1) * i.col.a * .455 * exp(-r * r), 0); }   // the sun's glow: its shape, as measured from the game's picture
    float4 s = tex.Sample(smp, i.uv);
    return kind == 9 ? float4(min(s.rgb * i.col.rgb, 1), 1) : float4(min(s.rgb * i.col.rgb, 1) * s.a * i.col.a, 0);
}
// ---- over all of the picture
struct S { float4 pos : SV_Position; float2 uv : UV; };
S all_vs(uint i : SV_VertexID) { S o; float2 p = float2(i == 1 ? 3 : -1, i == 2 ? 3 : -1); o.pos = float4(p, 0, 1); o.uv = float2(p.x * .5 + .5, .5 - p.y * .5); return o; }
// the darkening at the bottom, for the title and Play, and the night that falls when the game starts: part of the picture, so that the pyreflies at Play fly in front of both. more: how much, night
// place, more.z: a soft dark ground for what is written over the picture, right of and below there, and how much of it is seen
float4 dusk_ps(S i) : SV_Target { float a = more.x * .76 * saturate((.46 - (1 - i.uv.y)) / (.46 * .8)); a = 1 - (1 - a) * (1 - more.z * .80 * smoothstep(place.x - .17, place.x + .03, i.uv.x) * smoothstep(place.y - .20, place.y + .02, i.uv.y)); return float4(float3(20, 14, 10) / 255 * a * (1 - more.y), 1 - (1 - a) * (1 - more.y)); }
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

struct Constants {
    float fit[4], fog[4], fire[4], cam[16], lamp[16], place[4], turn[2], go[2], moved, next, grain, strength, ring, blended, add, land, lid, shade, mixv, kind, more[4];
};
static_assert(sizeof(Constants) % 16 == 0);
enum Vs { kMeshVs, kBodyVs, kDarkVs, kLightVs, kAllVs, kQuadVs, kVsCount };
enum Ps { kMeshPs, kLightPs, kDuskPs, kShownPs, kDrawnPs, kLayerPs, kLinePs, kPsCount };
constexpr double kCam[2] = {435.508, 629.067}, kTurned[9] = {-.993734, .00653519, .11158, 0, .998289, -.0584691, -.111772, -.0581027, -.992034}, kMoved[3] = {46.3963, 13.2451, 66.357};   // (as in assets\launcher\stage.txt)
constexpr double kDepth[2] = {16770300, 254.894}, kRing[2] = {40, 70}, kRingTurn = .000195052, kFog[3] = {182, 120, 70.5};
constexpr double kDrift[2][2] = {{.00156, .00047}, {.00063, .000265}}, kGlitterDrift[2] = {.00063, .00078}, kSway[2] = {-.188, -.4715}, kSwayRound = 1447, kSwayLow = 251, kStill = 60;   // the water does not go on: it sways, once there and back in 48 seconds; the place of its texture is the one of picture 60. The others: how far each texture goes in a picture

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
    Com<ID3D11InputLayout> mesh, body, dark, light;
    std::string why;
    // first: what the window itself needs, while the rest is made; then the campsite's
    bool make(ID3D11Device *d, bool first) {
        const HMODULE dll = LoadLibraryW(L"d3dcompiler_47.dll");
        using Compile = HRESULT(WINAPI *)(const void *, SIZE_T, const char *, const D3D_SHADER_MACRO *, ID3DInclude *, const char *, const char *, UINT, UINT, ID3DBlob **, ID3DBlob **);
        const auto compile = dll ? reinterpret_cast<Compile>(reinterpret_cast<void *>(GetProcAddress(dll, "D3DCompile"))) : nullptr;
        if (!compile) return why = "no d3dcompiler_47.dll", false;
        std::vector<std::string> text;
        const auto num = [&](double v) { char t[32]; std::snprintf(t, sizeof t, "%.9g", v); std::string s = t; if (s.find_first_of(".e") == std::string::npos) s += ".0"; text.push_back("(" + s + ")"); };
        for (const double v : {kCam[0], kCam[1], kDepth[0], kDepth[1], kRing[0], kRing[1]}) num(v);
        for (const double v : kTurned) num(v);
        for (const double v : kMoved) num(v);
        static const char *const names[] = {"CAMX", "CAMY", "DEPTHA", "DEPTHB", "AXISX", "AXISZ", "R0", "R1", "R2", "R3", "R4", "R5", "R6", "R7", "R8", "T0", "T1", "T2"};
        std::vector<D3D_SHADER_MACRO> macros;
        for (size_t i = 0; i < text.size(); ++i) macros.push_back({names[i], text[i].c_str()});
        macros.push_back({nullptr, nullptr});
        const auto blob = [&](const char *entry, const char *kind, Com<ID3DBlob> &b) {
            Com<ID3DBlob> says;
            const HRESULT r = compile(kShaders, sizeof kShaders - 1, "scene", macros.data(), nullptr, entry, kind, 1u << 15, 0, b.out(), says.out());   // (the best code)
            if (FAILED(r)) why += std::string(entry) + ": " + (says ? std::string(static_cast<const char *>(says->GetBufferPointer()), says->GetBufferSize()) : "?") + "\n";
            return SUCCEEDED(r);
        };
        static const char *const v[] = {"mesh_vs", "body_vs", "dark_vs", "light_vs", "all_vs", "quad_vs"}, *const p[] = {"mesh_ps", "light_ps", "dusk_ps", "shown_ps", "drawn_ps", "layer_ps", "line_ps"};
        bool ok = true;
        const auto item = [](const char *n, DXGI_FORMAT f, UINT slot, UINT at) { return D3D11_INPUT_ELEMENT_DESC{n, 0, f, slot, at, D3D11_INPUT_PER_VERTEX_DATA, 0}; };
        for (int i = 0; i < kVsCount; ++i) {
            Com<ID3DBlob> b;
            if ((i == kAllVs || i == kQuadVs) != first) continue;
            if (!blob(v[i], "vs_4_0", b)) { ok = false; continue; }
            ok = SUCCEEDED(d->CreateVertexShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, vs[i].out())) && ok;
            const auto layout = [&](std::initializer_list<D3D11_INPUT_ELEMENT_DESC> e, Com<ID3D11InputLayout> &to) { ok = SUCCEEDED(d->CreateInputLayout(e.begin(), static_cast<UINT>(e.size()), b->GetBufferPointer(), b->GetBufferSize(), to.out())) && ok; };
            if (i == kMeshVs) layout({item("A", DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 0), item("B", DXGI_FORMAT_R32G32_FLOAT, 0, 16), item("C", DXGI_FORMAT_R8G8B8A8_UNORM, 0, 24), item("D", DXGI_FORMAT_R8G8B8A8_UINT, 0, 28)}, mesh);
            if (i == kBodyVs) layout({item("A", DXGI_FORMAT_R16G16B16A16_SNORM, 0, 0), item("E", DXGI_FORMAT_R16G16B16A16_SNORM, 1, 0), item("B", DXGI_FORMAT_R32G32_FLOAT, 2, 0), item("C", DXGI_FORMAT_R8G8B8A8_UNORM, 2, 8), item("D", DXGI_FORMAT_R8G8B8A8_SNORM, 2, 12)}, body);
            if (i == kDarkVs) layout({item("A", DXGI_FORMAT_R16G16B16A16_SNORM, 0, 0), item("E", DXGI_FORMAT_R16G16B16A16_SNORM, 1, 0)}, dark);
            if (i == kLightVs) layout({item("A", DXGI_FORMAT_R32G32B32_FLOAT, 0, 0), item("B", DXGI_FORMAT_R32G32_FLOAT, 0, 12), item("C", DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 20)}, light);
        }
        for (int i = 0; i < kPsCount; ++i) {
            Com<ID3DBlob> b;
            if ((i != kMeshPs && i != kLightPs && i != kDuskPs) != first) continue;
            ok = blob(p[i], "ps_4_0", b) && SUCCEEDED(d->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, ps[i].out())) && ok;
        }
        return ok;
    }
};

// The campsite on the card: everything of stage.hpp in the form it is drawn from. Made by the thread that loads (a device may be used by several for that): nothing of it is seen before all of it is there
struct World {
    std::shared_ptr<const stage::Stage> s;
    Com<ID3D11Buffer> corners, index, ring;
    std::map<u32, Com<ID3D11ShaderResourceView>> textures;
    UINT ring_first[3] = {}, ring_count = 0;
    struct Body { const stage::Person *p; Com<ID3D11Buffer> places, still, index; };
    std::vector<Body> people;
    std::vector<stage::Corner> moving;   // those whose colour changes, from number `steady` on
    size_t steady = 0;
    static Com<ID3D11Buffer> buffer(ID3D11Device *d, const void *data, size_t bytes, UINT kind) {
        Com<ID3D11Buffer> b;
        const D3D11_BUFFER_DESC k{static_cast<UINT>(bytes), D3D11_USAGE_IMMUTABLE, kind, 0, 0, 0};
        const D3D11_SUBRESOURCE_DATA from{data, 0, 0};
        if (bytes) d->CreateBuffer(&k, &from, b.out());
        return b;
    }
    static Com<ID3D11ShaderResourceView> texture(ID3D11Device *d, const stage::Texture &t) {   // with all its smaller sizes
        std::vector<std::vector<stage::u8>> level{t.rgba};
        std::vector<D3D11_SUBRESOURCE_DATA> from;
        for (UINT w = t.w, h = t.h;; w = std::max(1u, w / 2), h = std::max(1u, h / 2)) {
            if (w == 1 && h == 1) break;
            const UINT nw = std::max(1u, w / 2), nh = std::max(1u, h / 2);
            std::vector<stage::u8> n(static_cast<size_t>(nw) * nh * 4);
            const std::vector<stage::u8> &o = level.back();
            for (UINT y = 0; y < nh; ++y)
                for (UINT x = 0; x < nw; ++x)
                    for (UINT c = 0; c < 4; ++c) {
                        const auto px = [&](UINT a, UINT b) { return static_cast<unsigned>(o[(static_cast<size_t>(std::min(b, h - 1)) * w + std::min(a, w - 1)) * 4 + c]); };
                        n[(static_cast<size_t>(y) * nw + x) * 4 + c] = static_cast<stage::u8>((px(x * 2, y * 2) + px(x * 2 + 1, y * 2) + px(x * 2, y * 2 + 1) + px(x * 2 + 1, y * 2 + 1) + 2) / 4);
                    }
            level.push_back(std::move(n));
        }
        for (size_t i = 0; i < level.size(); ++i) from.push_back({level[i].data(), std::max(1u, t.w >> i) * 4, 0});
        Com<ID3D11Texture2D> made;
        Com<ID3D11ShaderResourceView> v;
        const D3D11_TEXTURE2D_DESC k{t.w, t.h, static_cast<UINT>(level.size()), 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_IMMUTABLE, D3D11_BIND_SHADER_RESOURCE, 0, 0};
        if (SUCCEEDED(d->CreateTexture2D(&k, from.data(), made.out()))) d->CreateShaderResourceView(made, nullptr, v.out());
        return v;
    }
    bool make(ID3D11Device *d, std::shared_ptr<const stage::Stage> from, const std::function<void(double)> &tell) {
        s = std::move(from);
        // the corners that change their colour are the last ones: they stay here too, and go to the card anew for each picture
        steady = s->pulses.empty() ? s->corners.size() : s->pulses.front().from, moving.assign(s->corners.begin() + static_cast<std::ptrdiff_t>(steady), s->corners.end());
        const D3D11_BUFFER_DESC kept{static_cast<UINT>(s->corners.size() * sizeof(stage::Corner)), D3D11_USAGE_DEFAULT, D3D11_BIND_VERTEX_BUFFER, 0, 0, 0};
        const D3D11_SUBRESOURCE_DATA first{s->corners.data(), 0, 0};
        if (kept.ByteWidth) d->CreateBuffer(&kept, &first, corners.out());
        index = buffer(d, s->index.data(), s->index.size() * 4, D3D11_BIND_INDEX_BUFFER);
        // the ring: three panels, three times round; neighbours share their edge to the last bit
        std::vector<stage::Corner> r;
        const double ninth = 2 * stage::kPi / 9;
        for (int panel = 0; panel < 3; ++panel) {
            ring_first[panel] = static_cast<UINT>(r.size());
            for (int again = 0; again < 3; ++again)
                for (int row = 0; row < 4; ++row)
                    for (int column = 0; column < 2; ++column)
                        for (const auto &[a, b] : {std::pair{0, 0}, {1, 0}, {0, 1}, {1, 0}, {1, 1}, {0, 1}}) {
                            const int x = column + a, y = row + b, half = ((panel + again * 3) * 2 + x) % 18;
                            const float *k = s->ring_row[y];
                            stage::Corner c{};
                            const double turn = s->ring_from + half * ninth / 2;
                            c.x = static_cast<float>(kRing[0] + k[0] * std::sin(turn)), c.y = k[1], c.z = static_cast<float>(kRing[1] + k[0] * std::cos(turn)), c.q = 1;
                            c.s = static_cast<float>((.5 + x * .5 * 255) / 256), c.t = k[2], c.fog = 255;
                            std::memcpy(c.colour, s->ring_colour[panel][y * 3 + x], 4);
                            r.push_back(c);
                        }
        }
        ring_count = static_cast<UINT>(r.size() / 3), ring = buffer(d, r.data(), r.size() * sizeof r[0], D3D11_BIND_VERTEX_BUFFER);
        double done = 0;
        for (const stage::Texture &t : s->textures) {
            if (!(textures[t.name] = texture(d, t))) return false;
            tell(.7 * ++done / static_cast<double>(s->textures.size()));
        }
        for (const stage::Person &p : s->people) {
            const size_t v = p.corner_of.size();
            Body b{&p, {}, {}, {}};
            struct Still { float st[2]; stage::u8 colour[4]; stage::i8 normal[4]; };
            std::vector<Still> still(v);
            for (size_t i = 0; i < v; ++i) std::memcpy(still[i].st, &p.st[i * 2], 8), std::memcpy(still[i].colour, &p.colour[i * 4], 4), std::memcpy(still[i].normal, &p.normal[i * 3], 3), still[i].normal[3] = 0;
            std::vector<stage::i16> at(v * p.keys * 4);
            for (size_t k = 0; k < p.keys; ++k) for (size_t i = 0; i < v; ++i) std::memcpy(&at[(k * v + i) * 4], &p.places[(k * p.corners + p.corner_of[i]) * 3], 6);
            b.places = buffer(d, at.data(), at.size() * 2, D3D11_BIND_VERTEX_BUFFER), b.still = buffer(d, still.data(), v * sizeof(Still), D3D11_BIND_VERTEX_BUFFER), b.index = buffer(d, p.index.data(), p.index.size() * 2, D3D11_BIND_INDEX_BUFFER);
            if (!b.places || !b.still || !b.index) return false;
            people.push_back(b), tell(.7 + .3 * static_cast<double>(people.size()) / static_cast<double>(s->people.size()));
        }
        return corners && index && ring;
    }
    ID3D11ShaderResourceView *of(u32 name) const { const auto i = textures.find(name); return i == textures.end() ? nullptr : i->second.p; }
};

// From the window's dots to the console's picture and back
struct Fit {
    double ax = 1, ay = 1, bx = 0, by = -1;   // clip = (x - 256) * ax + bx, (y - 416) * ay + by
    double w = 1, h = 1;                      // the window
    void to(double width, double height) {    // 512 x 416 of the console are 16:9 here; the picture fills the window, with a hair more: it ends exactly at its edge
        w = width, h = height;
        const double c = std::max(w / 1280, h / 720) * 1.004, vx = 1280.0 / 512 * c, vy = 720.0 / 416 * c;
        const double left = std::min(std::max((w - 512 * vx) * .5, w - 512 * vx), 0.0);
        ax = 2 * vx / w, ay = -2 * vy / h, bx = 2 * (left + 256 * vx) / w - 1, by = -1;
    }
    std::array<double, 2> console(double x, double y) const { return {(x / w * 2 - 1 - bx) / ax + 256, (1 - y / h * 2 - by) / ay + 416}; }
};

struct Look {   // what is to be drawn
    double picture = stage::kJoin, burn = 0;   // the game's pictures since the beginning, 30 a second; the fire's clock in seconds
    double since_play = -1;                    // seconds, -1: Play was not pressed
    double darker = 1, night = 0;              // the darkening at the bottom; the black after Play
    double ground = 0, ground_x = 0, ground_y = 0;   // the dark ground under what is written over the picture: how much of it is seen, and its left and top as parts of the window
    double seen = 1;                           // the picture itself: it comes up when all of it is there
    double drawn_clock = 0;                    // the dusk of our own
};
class Screen {
public:
    Card card;
    Programs programs;
    Fit fit;
    std::shared_ptr<World> world;
    Motes motes;
    std::string log;
    double worked_ms = 0;   // how long the card took for a picture, about
    int width() const { return W; }
    int height() const { return H; }

    bool open(HWND window, bool processor) {   // the card and the programs; may be called by the thread that loads
        close();
        if (!card.open(processor)) return false;
        if (!programs.make(card.device, true)) return log += programs.why, false;
        ID3D11Device *d = card.device;
        const D3D11_BUFFER_DESC k{sizeof(Constants), D3D11_USAGE_DYNAMIC, D3D11_BIND_CONSTANT_BUFFER, D3D11_CPU_ACCESS_WRITE, 0, 0};
        bool ok = SUCCEEDED(d->CreateBuffer(&k, nullptr, constants.out()));
        for (int x = 0; x < 2; ++x)
            for (int y = 0; y < 2; ++y) {
                D3D11_SAMPLER_DESC s{};
                s.Filter = D3D11_FILTER_ANISOTROPIC, s.MaxAnisotropy = card.by_processor ? 2 : 16, s.MaxLOD = D3D11_FLOAT32_MAX, s.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
                s.AddressU = x ? D3D11_TEXTURE_ADDRESS_WRAP : D3D11_TEXTURE_ADDRESS_CLAMP, s.AddressV = y ? D3D11_TEXTURE_ADDRESS_WRAP : D3D11_TEXTURE_ADDRESS_CLAMP;
                ok = SUCCEEDED(d->CreateSamplerState(&s, sampler[x][y].out())) && ok;
            }
        D3D11_SAMPLER_DESC s{};
        s.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR, s.AddressU = s.AddressV = s.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP, s.MaxLOD = D3D11_FLOAT32_MAX;
        ok = SUCCEEDED(d->CreateSamplerState(&s, plain.out())) && ok;
        s.Filter = D3D11_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT, s.ComparisonFunc = D3D11_COMPARISON_LESS_EQUAL;
        ok = SUCCEEDED(d->CreateSamplerState(&s, compare.out())) && ok;
        D3D11_BLEND_DESC b{};
        b.RenderTarget[0] = {TRUE, D3D11_BLEND_ONE, D3D11_BLEND_INV_SRC_ALPHA, D3D11_BLEND_OP_ADD, D3D11_BLEND_ONE, D3D11_BLEND_INV_SRC_ALPHA, D3D11_BLEND_OP_ADD, D3D11_COLOR_WRITE_ENABLE_ALL};
        ok = SUCCEEDED(d->CreateBlendState(&b, over.out())) && ok;
        b.RenderTarget[0].DestBlend = b.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE;
        ok = SUCCEEDED(d->CreateBlendState(&b, added.out())) && ok;
        for (int i = 0; i < kDepths; ++i) {   // the nearer, the larger
            D3D11_DEPTH_STENCIL_DESC z{};
            z.DepthEnable = i != kNoDepth, z.DepthWriteMask = i == kWrite || i == kNearerWrite || i == kShadow ? D3D11_DEPTH_WRITE_MASK_ALL : D3D11_DEPTH_WRITE_MASK_ZERO;
            z.DepthFunc = i == kShadow ? D3D11_COMPARISON_LESS_EQUAL : i == kAlways ? D3D11_COMPARISON_ALWAYS : i == kNearerWrite || i == kNearer ? D3D11_COMPARISON_GREATER : D3D11_COMPARISON_GREATER_EQUAL;
            ok = SUCCEEDED(d->CreateDepthStencilState(&z, depth[i].out())) && ok;
        }
        for (int i = 0; i < 2; ++i) {
            D3D11_RASTERIZER_DESC r{};
            r.FillMode = D3D11_FILL_SOLID, r.CullMode = i ? D3D11_CULL_BACK : D3D11_CULL_NONE, r.FrontCounterClockwise = TRUE, r.DepthClipEnable = TRUE, r.MultisampleEnable = TRUE;
            ok = SUCCEEDED(d->CreateRasterizerState(&r, raster[i].out())) && ok;
        }
        const D3D11_TEXTURE2D_DESC t{kShadowSize, kShadowSize, 1, 1, DXGI_FORMAT_R32_TYPELESS, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE, 0, 0};
        Com<ID3D11Texture2D> shadow;
        D3D11_DEPTH_STENCIL_VIEW_DESC dv{};
        dv.Format = DXGI_FORMAT_D32_FLOAT, dv.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
        D3D11_SHADER_RESOURCE_VIEW_DESC sv{};
        sv.Format = DXGI_FORMAT_R32_FLOAT, sv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D, sv.Texture2D.MipLevels = 1;
        ok = SUCCEEDED(d->CreateTexture2D(&t, nullptr, shadow.out())) && SUCCEEDED(d->CreateDepthStencilView(shadow, &dv, shadow_to.out())) && SUCCEEDED(d->CreateShaderResourceView(shadow, &sv, shadow_from.out())) && ok;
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
        W = std::max(16, w), H = std::max(16, h), fit.to(W, H), targets();
    }
    bool lost() { return !card.device || FAILED(card.device->GetDeviceRemovedReason()); }

    // ---- the campsite, or the dusk of our own, into its own picture
    void draw_picture(const Look &l, bool campsite) {
        if (!picture_to) return;
        begin_clock();
        ID3D11DeviceContext *c = card.to;
        ID3D11RenderTargetView *const t = picture_to;
        ID3D11ShaderResourceView *const none[3] = {};
        c->PSSetShaderResources(0, 3, none);
        if (campsite && world) the_campsite(l);
        else {
            viewport(PW, PH), c->OMSetRenderTargets(1, &t, nullptr), c->OMSetDepthStencilState(depth[kNoDepth], 0), c->RSSetState(raster[0]);
            k = {}, set4(k.more, l.drawn_clock, static_cast<double>(W) / H, 1, -1), all_of_it(kDrawnPs, over);
        }
        if (samples > 1) c->ResolveSubresource(picture_one, 0, picture, 0, DXGI_FORMAT_R8G8B8A8_UNORM);
        end_clock();
    }
    // ---- the window: the picture, then the layers over it
    bool begin_window(double seen) {
        ID3D11DeviceContext *c = card.to;
        if (!back && !take_back()) return false;
        ID3D11RenderTargetView *const t = back;
        viewport(W, H), c->OMSetRenderTargets(1, &t, nullptr), c->OMSetDepthStencilState(depth[kNoDepth], 0), c->RSSetState(raster[0]);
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
    // A picture is drawn and nobody sees it: after this everything has been on the card once, and nothing has to be made when it is shown
    void draw_unseen(const Look &l) {
        draw_picture(l, true);
        Com<ID3D11Query> q;
        const D3D11_QUERY_DESC e{D3D11_QUERY_EVENT, 0};
        if (FAILED(card.device->CreateQuery(&e, q.out()))) return;
        card.to->End(q), card.to->Flush();
        BOOL done = FALSE;
        for (const ULONGLONG since = GetTickCount64(); card.to->GetData(q, &done, sizeof done, 0) == S_FALSE && GetTickCount64() - since < 10000;) Sleep(1);   // (S_FALSE: not yet. An error is no reason to wait: the card is lost)
    }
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
    int samples_now() const { return static_cast<int>(samples); }
    int picture_width() const { return PW; }
    int picture_height() const { return PH; }

private:
    struct Tag {};
    explicit Screen(Tag) {}
    static constexpr UINT kShadowSize = 1024;
    enum Depth { kWrite, kKeep, kNearerWrite, kNearer, kAlways, kNoDepth, kShadow, kDepths };
    HWND hwnd = nullptr;
    int W = 0, H = 0, PW = 0, PH = 0, ease = 0;
    ULONGLONG eased = 0;
    UINT samples = 1;
    Com<IDXGISwapChain1> chain;
    Com<ID3D11RenderTargetView> back, picture_to;
    Com<ID3D11Texture2D> picture, picture_one;
    Com<ID3D11ShaderResourceView> picture_view, shadow_from;
    Com<ID3D11DepthStencilView> picture_depth, shadow_to;
    Com<ID3D11Buffer> constants, moving;
    UINT moving_room = 0;
    Com<ID3D11SamplerState> sampler[2][2], plain, compare;
    Com<ID3D11BlendState> over, added;
    Com<ID3D11DepthStencilState> depth[kDepths];
    Com<ID3D11RasterizerState> raster[2];
    struct Clock { Com<ID3D11Query> whole, from, to; bool on = false; } clocks[4];
    unsigned clock_no = 0;
    unsigned clock_beat = 0;
    int times = 0;   // how often it was measured at this size
    bool timed = false;
    Constants k{};
    std::vector<LightCorner> list;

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
        const double most = std::sqrt(2e7 / (static_cast<double>(W) * H)), more = card.by_processor ? 1 : std::max(1.0, std::min(ease == 0 ? 1.5 : ease == 1 ? 1.25 : 1.0, most));
        PW = static_cast<int>(std::lround(W * more)), PH = static_cast<int>(std::lround(H * more)), samples = 1;
        for (const UINT n : {4u, 2u}) {
            UINT a = 0, b = 0;
            if (samples == 1 && ease < 3 && SUCCEEDED(d->CheckMultisampleQualityLevels(DXGI_FORMAT_R8G8B8A8_UNORM, n, &a)) && SUCCEEDED(d->CheckMultisampleQualityLevels(DXGI_FORMAT_D32_FLOAT, n, &b)) && a && b) samples = n;
        }
        picture.drop(), picture_one.drop(), picture_view.drop(), picture_to.drop(), picture_depth.drop();
        D3D11_TEXTURE2D_DESC e{static_cast<UINT>(PW), static_cast<UINT>(PH), 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {samples, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET | (samples == 1 ? D3D11_BIND_SHADER_RESOURCE : 0u), 0, 0};
        d->CreateTexture2D(&e, nullptr, picture.out());
        if (picture) d->CreateRenderTargetView(picture, nullptr, picture_to.out());
        if (samples > 1) e.SampleDesc.Count = 1, e.BindFlags = D3D11_BIND_SHADER_RESOURCE, d->CreateTexture2D(&e, nullptr, picture_one.out());
        else picture_one = picture;
        if (picture_one) d->CreateShaderResourceView(picture_one, nullptr, picture_view.out());
        Com<ID3D11Texture2D> z;
        e.Format = DXGI_FORMAT_D32_FLOAT, e.SampleDesc.Count = samples, e.BindFlags = D3D11_BIND_DEPTH_STENCIL;
        if (SUCCEEDED(d->CreateTexture2D(&e, nullptr, z.out()))) d->CreateDepthStencilView(z, nullptr, picture_depth.out());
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
    void cover(u32 name, bool x, bool y, UINT slot = 0) {
        ID3D11ShaderResourceView *const v = world->of(name);
        card.to->PSSetShaderResources(slot, 1, &v);
        if (!slot) { ID3D11SamplerState *const s = sampler[x][y]; card.to->PSSetSamplers(0, 1, &s); }
    }

    // ---- the campsite
    void the_campsite(const Look &l) {
        const stage::Stage &s = *world->s;
        ID3D11DeviceContext *c = card.to;
        const double T = l.picture, t = std::fmod(T, stage::round_of(s));
        colours(s, T);
        Constants all{};
        set4(all.fit, fit.ax, fit.ay, fit.bx, fit.by), set4(all.fog, kFog[0] / 255, kFog[1] / 255, kFog[2] / 255, 0);
        // the camera goes in, through the real depth of the game's picture (the weapons are 38 away, Tidus 46, Yuna 63, the ruins 200 to 1200)
        const double in = l.since_play > 0 ? stage::way_in(l.since_play) : 0;
        for (int i = 0; i < 4; ++i) all.cam[i * 5] = 1;
        all.cam[11] = static_cast<float>(-in), all.moved = in > 0;
        // the fire flickers and wanders a little; what it sees: whoever stands in its light. It looks to the left, over the sand in front of us
        const auto wander = [&](double q) { return stage::noise(l.burn * 3.1 + q) - .5; };
        const double at[3] = {stage::kFire[0] + 1.6 * wander(7), stage::kFire[1] - 1.5 + 1.2 * wander(23), stage::kFire[2] + 1.6 * wander(41)}, bright = stage::kGlow * (.51 + .66 * stage::flame(l.burn));
        set4(all.fire, at[0], at[1], at[2], bright);
        {
            const double close = 2, end = 140, wide = 1 / std::tan(66 * stage::kPi / 180);
            const double row[3][3] = {{0, 0, 1}, {0, -1, 0}, {-1, 0, 0}};   // right: away from us; up: up; forward: to the left
            for (int r = 0; r < 4; ++r)
                for (int j = 0; j < 4; ++j) {
                    const double *e = row[std::min(r, 2)];
                    const double v = j < 3 ? e[j] : -(e[0] * at[0] + e[1] * at[1] + e[2] * at[2]);
                    all.lamp[r * 4 + j] = static_cast<float>(r < 2 ? v * wide : r == 3 ? v : v * end / (end - close) - (j == 3 ? end * close / (end - close) : 0));
                }
        }
        ID3D11SamplerState *const cs = compare;
        c->PSSetSamplers(1, 1, &cs);
        // the shadows
        viewport(kShadowSize, kShadowSize), c->OMSetRenderTargets(0, nullptr, shadow_to), c->ClearDepthStencilView(shadow_to, D3D11_CLEAR_DEPTH, 1, 0), c->OMSetDepthStencilState(depth[kShadow], 0), c->RSSetState(raster[0]);
        for (const World::Body &b : world->people) k = all, pose(b, T), use(kDarkVs, -1, programs.dark), send(), c->DrawIndexed(static_cast<UINT>(b.p->index.size()), 0, 0);
        // what stands still, and between the solid and the see-through the people
        const float dark_blue[4] = {29 / 255.0f, 36 / 255.0f, 36 / 255.0f, 1};
        ID3D11RenderTargetView *const to = picture_to;
        viewport(PW, PH), c->OMSetRenderTargets(1, &to, picture_depth), c->ClearRenderTargetView(picture_to, dark_blue), c->ClearDepthStencilView(picture_depth, D3D11_CLEAR_DEPTH, 0, 0);
        ID3D11ShaderResourceView *const sh = shadow_from;
        c->PSSetShaderResources(2, 1, &sh);
        bool people = false;
        for (const stage::Part &p : s.parts) {
            if (!people && p.blended && p.kind != stage::kCloth) bodies(all, l), people = true;
            k = all, k.shade = 1, k.grain = .0058f, k.blended = p.blended, k.add = p.add != 0, k.strength = p.add == 2 ? p.strength / 128.0f : 0, k.land = p.land;
            u32 name = p.texture;
            if (p.kind == stage::kWater || p.kind == stage::kGlitter) {   // two pictures each
                const std::vector<u32> &list = p.kind == stage::kWater ? s.water : s.glitter;
                const double q = T / 2, i = std::floor(q);
                name = list[static_cast<size_t>(i) % list.size()], k.next = static_cast<float>(q - i);
                cover(list[(static_cast<size_t>(i) + 1) % list.size()], p.repeat_x, p.repeat_y, 1);
            }
            const double *drift = p.kind == stage::kGlitter ? kGlitterDrift : p.kind == stage::kSlowA ? kDrift[0] : p.kind == stage::kSlowB ? kDrift[1] : nullptr;
            if (drift) k.go[0] = static_cast<float>(std::fmod(drift[0] * T, 1)), k.go[1] = static_cast<float>(std::fmod(drift[1] * T, 1));
            if (p.kind == stage::kWater) for (int e = 0; e < 2; ++e) k.go[e] = static_cast<float>(kSway[e] * (std::cos(2 * stage::kPi * (T - kSwayLow) / kSwayRound) - std::cos(2 * stage::kPi * (kStill - kSwayLow) / kSwayRound)));
            if (p.flow) {   // one that changes: each goes over into the next
                const stage::Flow &f = s.flows[p.flow - 1u];
                const double n = static_cast<double>(f.textures.size()), q = std::fmod((T - f.from) / f.every + n * 1e6, n), i = std::floor(q);
                name = f.textures[static_cast<size_t>(i) % f.textures.size()], k.next = static_cast<float>(q - i), cover(f.textures[(static_cast<size_t>(i) + 1) % f.textures.size()], p.repeat_x, p.repeat_y, 1);
            }
            const bool ring = p.kind == stage::kRing;
            c->OMSetDepthStencilState(depth[p.nearer ? p.no_depth ? kNearer : kNearerWrite : p.no_depth || ring ? kKeep : kWrite], 0), c->OMSetBlendState(over, nullptr, ~0u), c->RSSetState(raster[0]), use(kMeshVs, kMeshPs, programs.mesh);
            const UINT stride = sizeof(stage::Corner), zero = 0;
            ID3D11Buffer *const v = ring ? world->ring : world->corners;
            c->IASetVertexBuffers(0, 1, &v, &stride, &zero);
            if (ring) {
                k.ring = 1, k.turn[0] = static_cast<float>(std::cos(kRingTurn * T)), k.turn[1] = static_cast<float>(std::sin(kRingTurn * T)), send();
                for (int i = 0; i < 3; ++i) cover(s.ring_texture[i], false, false), c->Draw(world->ring_count, world->ring_first[i]);
            } else cover(name, p.repeat_x, p.repeat_y), send(), c->IASetIndexBuffer(world->index, DXGI_FORMAT_R32_UINT, 0), c->DrawIndexed(p.count, p.first, 0);
        }
        if (!people) bodies(all, l);
        // the ribbon, then every light
        list.clear(), ribbon(s, t, list), cover(s.cloth_texture, true, true), lights(all, 9, kWrite, over, true);
        for (const int n : stage::kLightOrder) {
            list.clear();
            if (t < stage::kJoin) sprites(s, t, t / stage::kJoin, n, list), sprites(s, t + stage::round_of(s), 1 - t / stage::kJoin, n, list);
            else sprites(s, t, 1, n, list);
            if (list.empty()) continue;
            if (n != 2) cover(s.light_texture[n], false, false);
            lights(all, n, n < 2 ? kAlways : kKeep, added, true);
        }
        const double night = l.night * l.night * (3 - 2 * l.night);
        c->OMSetDepthStencilState(depth[kNoDepth], 0), k = all, set4(k.more, l.darker, night, l.ground, 0), set4(k.place, l.ground_x, l.ground_y, 0, 0), all_of_it(kDuskPs, over);
        for (const int n : {5, 0, 1}) {   // and the pyreflies at Play, over the darkening and the night
            list.clear(), motes.draw(s, n, list);
            if (!list.empty()) cover(s.light_texture[n], false, false), lights(all, n, kAlways, added, false);
        }
    }
    // The colours that change: the fire's light on the ground, as the game has it, and the shimmer on the water and in the air
    void colours(const stage::Stage &s, double T) {
        std::vector<stage::Corner> &v = world->moving;
        if (v.empty()) return;
        for (const stage::Pulse &p : s.pulses) {
            const size_t keys = p.colour.size() / 4 / p.count;
            const auto put = [&](double x, double part, bool more) {   // as at picture x; more: added to what is there
                const double q = x / p.every, i = std::floor(q), f = q - i;
                const size_t a = static_cast<size_t>(i) % keys, b = p.period ? (a + 1) % keys : std::min(a + 1, keys - 1);
                const stage::u8 *const k = &p.colour[a * p.count * 4], *const n = &p.colour[b * p.count * 4];
                for (size_t c = 0; c < p.count; ++c) for (size_t e = 0; e < 4; ++e) {
                    stage::u8 &to = v[p.from - world->steady + c].colour[e];
                    to = static_cast<stage::u8>(std::clamp((k[c * 4 + e] + (n[c * 4 + e] - k[c * 4 + e]) * f) * part + (more ? to : 0) + .5, 0.0, 255.0));
                }
            };
            if (p.period) { put(std::fmod(T, p.period), 1, false); continue; }
            const double t = std::fmod(T, stage::round_of(s)), w = std::min(1.0, t / stage::kJoin);   // (the end goes over into the beginning, as with the lights)
            put(t, w, false);
            if (w < 1) put(t + stage::round_of(s), 1 - w, true);
        }
        const D3D11_BOX part{static_cast<UINT>(world->steady * sizeof(stage::Corner)), 0, 0, static_cast<UINT>((world->steady + v.size()) * sizeof(stage::Corner)), 1, 1};
        card.to->UpdateSubresource(world->corners, 0, &part, v.data(), 0, 0);
    }
    void pose(const World::Body &b, double T) {   // each goes round its own time
        const stage::Person &p = *b.p;
        const double q = std::fmod(T, p.length) / p.length * p.keys, i = std::floor(q);
        const UINT v = static_cast<UINT>(p.corner_of.size()) * 8, a = static_cast<UINT>(i) % p.keys, n = (a + 1) % p.keys, strides[3] = {8, 8, 16}, at[3] = {a * v, n * v, 0};
        ID3D11Buffer *const from[3] = {b.places, b.places, b.still};
        card.to->IASetVertexBuffers(0, 3, from, strides, at), card.to->IASetIndexBuffer(b.index, DXGI_FORMAT_R16_UINT, 0);
        set4(k.place, p.centre[0], p.centre[1], p.centre[2], p.size), k.mixv = static_cast<float>(q - i);
    }
    // How far her eyelids are down: every three to six seconds they close quickly and open a little slower; now and then twice
    static double lid(double t) {
        const double n = std::floor(t / 4.3), a = t - n * 4.3 - .6 - 2.4 * stage::some(n * 3.7 + 1);
        const auto one = [](double x) { return x <= 0 || x >= .34 ? 0 : x < .09 ? stage::soft(x / .09) : x < .13 ? 1 : 1 - stage::soft((x - .13) / .21); };
        return std::max(one(a), stage::some(n * 9.1) > .8 ? one(a - .42) : 0);
    }
    void bodies(const Constants &all, const Look &l) {
        ID3D11DeviceContext *c = card.to;
        c->OMSetDepthStencilState(depth[kWrite], 0), c->OMSetBlendState(over, nullptr, ~0u), c->RSSetState(raster[1]);   // (what looks away is left out, as the game does)
        for (const World::Body &b : world->people) {
            if (!b.p->seen) continue;
            for (const auto &g : b.p->groups) {
                k = all, k.fire[3] *= .22f, k.blended = 1, pose(b, l.picture), k.lid = g.eyes ? static_cast<float>(lid(l.burn)) : 0;
                use(kBodyVs, kMeshPs, programs.body), cover(g.texture, false, false), send(), c->DrawIndexed(g.count, g.first, 0);
            }
        }
    }
    void lights(const Constants &all, int kind, Depth z, ID3D11BlendState *b, bool camera) {
        ID3D11DeviceContext *c = card.to;
        const UINT n = static_cast<UINT>(list.size()), stride = sizeof(LightCorner), zero = 0;
        if (!n) return;
        if (n > moving_room) {
            moving_room = std::max(8192u, n * 2);
            const D3D11_BUFFER_DESC e{moving_room * stride, D3D11_USAGE_DYNAMIC, D3D11_BIND_VERTEX_BUFFER, D3D11_CPU_ACCESS_WRITE, 0, 0};
            if (FAILED(card.device->CreateBuffer(&e, nullptr, moving.out()))) { moving_room = 0; return; }
        }
        D3D11_MAPPED_SUBRESOURCE m{};
        if (FAILED(c->Map(moving, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) return;
        std::memcpy(m.pData, list.data(), list.size() * stride), c->Unmap(moving, 0);
        ID3D11Buffer *const v = moving;
        k = all, k.kind = static_cast<float>(kind);
        if (!camera) k.moved = 0;
        c->IASetVertexBuffers(0, 1, &v, &stride, &zero), c->OMSetDepthStencilState(depth[z], 0), c->OMSetBlendState(b, nullptr, ~0u), c->RSSetState(raster[0]), use(kLightVs, kLightPs, programs.light), send(), c->Draw(n, 0);
    }
    // The lights of one kind in picture t, on their way to where they are in the next one. One that has no place in the next picture fades out on the way there, one that comes up in it fades in: together they
    // always give the same light
    static void sprites(const stage::Stage &s, double t, double much, int only, std::vector<LightCorner> &to) {
        const u32 i = std::min(static_cast<u32>(t), s.pictures - 1);
        const double f = t - i;
        const u32 A = s.light_at[i], C = s.light_at[i + 1], B = f > 0 && i + 2 <= s.pictures ? s.light_at[i + 2] : C;
        thread_local std::vector<bool> comes;
        comes.assign(B - C, false);
        for (u32 j = A; j < C && B > C; ++j) if (s.light_next[j] >= 0) comes[static_cast<size_t>(s.light_next[j])] = true;
        for (u32 j = A; j < B; ++j) {
            const bool up = j >= C;
            if (s.light_kind[j] != only || (up && comes[j - C])) continue;
            const int next = up || B == C ? -1 : s.light_next[j];
            const size_t p = j * size_t{6}, q = next < 0 ? p : (C + static_cast<size_t>(next)) * 6, m = next < 0 ? j : C + static_cast<size_t>(next);
            const bool goes = next >= 0;
            const stage::i16 *x = s.light_xy.data();
            const auto g = [&](size_t e) { return (x[p + e] + (x[q + e] - x[p + e]) * (goes ? f : 0)) / 16; };
            const auto c = [&](size_t e) { const double a = s.light_colour[j * 4 + e]; return goes ? a + (s.light_colour[m * 4 + e] - a) * f : e == 3 ? a * (up ? f : 1 - f) : a; };
            const double al = c(3) / 128 * much;
            if (al <= .002) continue;
            double ax = g(2), ay = g(3), bx = g(4), by = g(5), X = g(0) + (ax + bx) / 2, Y = g(1) + (ay + by) / 2;
            if (goes) {   // a shape that turns: half way it is turned half way, not squashed
                const double d = (static_cast<double>(x[p + 2]) * x[q + 2] + static_cast<double>(x[p + 3]) * x[q + 3]) / std::max(1.0, std::hypot(x[p + 2], x[p + 3]) * std::hypot(x[q + 2], x[q + 3]));
                if (d < .97) {
                    const auto turn = [&](size_t e, double w, double &tx, double &ty) {
                        const double a = std::atan2(x[p + e + 1], x[p + e]), from = std::hypot(x[p + e], x[p + e + 1]), end = std::hypot(x[q + e], x[q + e + 1]), r = (from + (end - from) * f) / 16;
                        double o = std::atan2(x[q + e + 1], x[q + e]) - a;
                        o -= std::round((o - w) / (2 * stage::kPi)) * 2 * stage::kPi, tx = r * std::cos(a + o * f), ty = r * std::sin(a + o * f);
                        return o;
                    };
                    const double o = turn(2, 0, ax, ay);
                    turn(4, o, bx, by);
                }
            }
            X -= (ax + bx) / 2, Y -= (ay + by) / 2;
            const double z = s.light_z[j] + (static_cast<double>(s.light_z[m]) - s.light_z[j]) * (goes ? f : 0);
            const float cr = static_cast<float>(c(0) / 128), cg = static_cast<float>(c(1) / 128), cb = static_cast<float>(c(2) / 128);
            const stage::u8 *u = &s.light_st[j * size_t{4}];
            for (const int n : {0, 1, 2, 1, 3, 2}) {
                const int h = n & 1, v = n >> 1;
                LightCorner e{{static_cast<float>(X + h * ax + v * bx), static_cast<float>(Y + h * ay + v * by), static_cast<float>(z)}, {u[h] / 240.0f, u[2 + v] / 240.0f}, {cr, cg, cb, static_cast<float>(al)}};
                if (only == 2) e.st[0] = static_cast<float>(h * 2 - 1), e.st[1] = static_cast<float>(v * 2 - 1);
                to.push_back(e);
            }
        }
    }
    // The ribbon: its corners as the game has them; between its four stations it bends instead of breaking
    static void ribbon(const stage::Stage &s, double t, std::vector<LightCorner> &to) {
        const size_t n = s.ribbon.size() / 3 / s.pictures, A = s.cloth[0].st.size() / 2;
        std::vector<std::array<double, 3>> v(n);
        const auto at = [&](double x, size_t j, size_t e) {
            const size_t i = std::min(static_cast<size_t>(x), static_cast<size_t>(s.pictures) - 1), k = std::min(i + 1, static_cast<size_t>(s.pictures) - 1);
            const double a = s.ribbon[(i * n + j) * 3 + e], b = s.ribbon[(k * n + j) * 3 + e];
            return a + (b - a) * (x - static_cast<double>(i));
        };
        for (size_t j = 0; j < n; ++j) for (size_t e = 0; e < 3; ++e) { v[j][e] = at(t, j, e); if (t < stage::kJoin) { const double o = at(t + stage::round_of(s), j, e); v[j][e] = o + (v[j][e] - o) * t / stage::kJoin; } }
        const auto bend = [](double a, double b, double c, double d, double f) { return .5 * (2 * b + (c - a) * f + (2 * a - 5 * b + 4 * c - d) * f * f + (3 * b - a - 3 * c + d) * f * f * f); };
        const auto put = [&](const stage::Cloth &c, const std::array<double, 3> &p, double sx, double sy, const std::array<double, 3> &colour) {
            (void)c, to.push_back({{static_cast<float>(p[0]), static_cast<float>(p[1]), static_cast<float>(p[2])}, {static_cast<float>(sx), static_cast<float>(sy)}, {static_cast<float>(colour[0] / 128), static_cast<float>(colour[1] / 128), static_cast<float>(colour[2] / 128), 1}});
        };
        const stage::Cloth &a = s.cloth[0], &b = s.cloth[1];
        for (int i = 0; i < 3; ++i)
            for (int part = 0; part < 8; ++part)
                for (const int k : {0, 1, 2, 1, 3, 2}) {
                    const size_t side = static_cast<size_t>(k & 1);
                    const double f = (part + (k >> 1)) / 8.0;
                    const auto station = [&](int q) { return static_cast<size_t>(std::clamp(q, 0, 3)) * 2 + side; };
                    std::array<double, 3> p{}, c{};
                    for (size_t e = 0; e < 3; ++e) p[e] = bend(v[station(i - 1)][e], v[station(i)][e], v[station(i + 1)][e], v[station(i + 2)][e], f), c[e] = a.colour[station(i) * 4 + e] + (a.colour[station(i + 1) * 4 + e] - a.colour[station(i) * 4 + e]) * f;
                    put(a, p, a.st[station(i) * 2] + (a.st[station(i + 1) * 2] - a.st[station(i) * 2]) * f, a.st[station(i) * 2 + 1], c);
                }
        for (const stage::u8 e : b.triangles) put(b, v[A + e], b.st[e * size_t{2}], b.st[e * size_t{2} + 1], {static_cast<double>(b.colour[e * size_t{4}]), static_cast<double>(b.colour[e * size_t{4} + 1]), static_cast<double>(b.colour[e * size_t{4} + 2])});
    }
};
}  // namespace scene
