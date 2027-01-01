// paint.inc: words, lines and shapes of the launcher's window. Drawn by Windows' own Direct2D and DirectWrite with the processor, into pictures in memory (layers) and only when something in them changed; the
// graphics card then lays them over the scene (scene.inc), and without one they are laid over a plain picture. Everything is measured in the drawing's own units: the window is 690 of them high, whatever its size.
#include <d2d1.h>
#include <d2d1helper.h>
#include <dwrite_3.h>
#include <wincodec.h>

namespace paint {
using scene::Com;
struct Colour { float r, g, b, a; };
constexpr Colour rgb(int r, int g, int b, double a = 1) { return {static_cast<float>(r) / 255, static_cast<float>(g) / 255, static_cast<float>(b) / 255, static_cast<float>(a)}; }
constexpr Colour with(Colour c, double a) { return {c.r, c.g, c.b, static_cast<float>(c.a * a)}; }
struct Box { double x = 0, y = 0, w = 0, h = 0; bool has(double px, double py) const { return px >= x && px < x + w && py >= y && py < y + h; } double right() const { return x + w; } double bottom() const { return y + h; } };
struct Style { double size = 20, line = 0; bool bold = false, mono = false; };   // line: the height of a line, 0: as the letters need it

static Com<ID2D1Factory> g_d2d;
static Com<IDWriteFactory> g_dw;
static Com<IWICImagingFactory> g_wic;
static Com<IDWriteFontCollection> g_own;          // the letters that come with the launcher (Japanese)
static Com<IDWriteTypography> g_lining;           // figures as tall as capitals: Constantia's usual ones go up and down
static std::wstring g_family = L"Georgia";
static bool open() {
    if (g_wic) return true;
    const HMODULE a = LoadLibraryW(L"d2d1.dll"), b = LoadLibraryW(L"dwrite.dll");
    using MakeA = HRESULT(WINAPI *)(D2D1_FACTORY_TYPE, REFIID, const D2D1_FACTORY_OPTIONS *, void **);
    using MakeB = HRESULT(WINAPI *)(DWRITE_FACTORY_TYPE, REFIID, IUnknown **);
    const auto make_a = a ? reinterpret_cast<MakeA>(reinterpret_cast<void *>(GetProcAddress(a, "D2D1CreateFactory"))) : nullptr;
    const auto make_b = b ? reinterpret_cast<MakeB>(reinterpret_cast<void *>(GetProcAddress(b, "DWriteCreateFactory"))) : nullptr;
    if (!make_a || !make_b || FAILED(make_a(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory), nullptr, reinterpret_cast<void **>(g_d2d.out()))) ||
        FAILED(make_b(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown **>(g_dw.out()))) || FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(g_wic.out())))) return false;
    Com<IDWriteFontCollection> system;
    g_dw->GetSystemFontCollection(system.out());
    for (const wchar_t *f : {L"Constantia", L"Palatino Linotype", L"Georgia", L"Times New Roman", L"Segoe UI"}) {
        UINT32 at = 0;
        BOOL there = FALSE;
        if (system && SUCCEEDED(system->FindFamilyName(f, &at, &there)) && there) { g_family = f; break; }
    }
    if (SUCCEEDED(g_dw->CreateTypography(g_lining.out()))) g_lining->AddFontFeature({DWRITE_FONT_FEATURE_TAG_LINING_FIGURES, 1}), g_lining->AddFontFeature({DWRITE_FONT_FEATURE_TAG_KERNING, 1}), g_lining->AddFontFeature({DWRITE_FONT_FEATURE_TAG_STANDARD_LIGATURES, 1});
    Com<IDWriteFactory5> five;   // (Windows 10 from 2017 on; before that Japanese is in Windows' own letters)
    Com<IDWriteFontSetBuilder1> set;
    if (SUCCEEDED(g_dw->QueryInterface(IID_PPV_ARGS(five.out()))) && SUCCEEDED(five->CreateFontSetBuilder(set.out()))) {
        bool all = true;
        for (const wchar_t *f : {L"\\ja-regular.ttf", L"\\ja-bold.ttf"}) {
            Com<IDWriteFontFile> file;
            all = SUCCEEDED(g_dw->CreateFontFileReference((fonts_folder() + f).c_str(), nullptr, file.out())) && SUCCEEDED(set->AddFontFile(file)) && all;
        }
        Com<IDWriteFontSet> made;
        Com<IDWriteFontCollection1> own;
        if (all && SUCCEEDED(set->CreateFontSet(made.out())) && SUCCEEDED(five->CreateFontCollectionFromFontSet(made, own.out()))) own->QueryInterface(IID_PPV_ARGS(g_own.out()));
    }
    return true;
}

// ---- words
static bool japanese(const std::wstring &s) {   // Constantia has none of these
    if (g_lang == 6) return true;
    for (const wchar_t c : s) if (c >= 0x3000) return true;
    return false;
}
struct Words {
    Com<IDWriteTextLayout> layout;
    double w = 0, h = 0;   // as it is written
    int lines = 1;
};
static std::map<std::wstring, Words> g_words;   // (made once: the window is drawn anew for every movement of the mouse that changes something)
static void tidy() { if (g_words.size() > 1500) g_words.clear(); }   // (between two drawings only: whoever draws still holds the ones it asked for)
static const Words &words(const std::wstring &s, const Style &t, double width = 0, bool wrap = false, DWRITE_TEXT_ALIGNMENT to = DWRITE_TEXT_ALIGNMENT_LEADING) {
    wchar_t head[96];
    std::swprintf(head, 96, L"%d|%.2f|%.2f|%d%d%d|%.1f|%d|", g_lang == 6, t.size, t.line, t.bold, t.mono, wrap, width, static_cast<int>(to));
    const auto [at, fresh] = g_words.try_emplace(head + s);
    Words &r = at->second;
    if (!fresh) return r;
    const bool ja = japanese(s);
    const double size = ja ? t.size * .93 : t.size;   // (its characters fill their square)
    Com<IDWriteTextFormat> f;
    const wchar_t *const family = t.mono ? L"Consolas" : ja ? g_own ? L"Recomp Sans JP" : L"Yu Gothic UI" : g_family.c_str();
    if (FAILED(g_dw->CreateTextFormat(family, ja && !t.mono ? g_own.p : nullptr, t.bold ? DWRITE_FONT_WEIGHT_BOLD : DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, static_cast<float>(size), L"en-us", f.out()))) return r;
    f->SetTextAlignment(to), f->SetWordWrapping(wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
    if (!wrap && width > 0) {
        Com<IDWriteInlineObject> dots;
        const DWRITE_TRIMMING cut{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
        if (SUCCEEDED(g_dw->CreateEllipsisTrimmingSign(f, dots.out()))) f->SetTrimming(&cut, dots);
    }
    if (FAILED(g_dw->CreateTextLayout(s.c_str(), static_cast<UINT32>(s.size()), f, static_cast<float>(width > 0 ? width : 4000), 4000, r.layout.out()))) return r;
    const DWRITE_TEXT_RANGE all{0, static_cast<UINT32>(s.size())};
    if (!ja && !t.mono && g_lining) r.layout->SetTypography(g_lining, all);
    DWRITE_TEXT_METRICS m{};
    r.layout->GetMetrics(&m);
    if (t.line > 0 && m.lineCount) {   // the letters in the middle of a line of that height, whatever the family says of itself
        std::vector<DWRITE_LINE_METRICS> l(m.lineCount);
        UINT32 n = 0;
        if (SUCCEEDED(r.layout->GetLineMetrics(l.data(), m.lineCount, &n)) && n) r.layout->SetLineSpacing(DWRITE_LINE_SPACING_METHOD_UNIFORM, static_cast<float>(t.line), static_cast<float>((t.line - l[0].height) / 2) + l[0].baseline), r.layout->GetMetrics(&m);
    }
    r.w = m.widthIncludingTrailingWhitespace, r.h = m.height, r.lines = static_cast<int>(m.lineCount);
    return r;
}

// ---- outlines (lettering.inc): letters, and the few signs of the window
struct Outline { double width = 0; std::vector<Com<ID2D1PathGeometry>> shapes; };
static Com<ID2D1PathGeometry> outline(const char *d, bool filled = true) {   // M, L, Q, C and Z, as in a web page
    Com<ID2D1PathGeometry> g;
    Com<ID2D1GeometrySink> to;
    if (FAILED(g_d2d->CreatePathGeometry(g.out())) || FAILED(g->Open(to.out()))) return g;
    to->SetFillMode(D2D1_FILL_MODE_WINDING);
    bool begun = false;
    char what = 'M';
    D2D1_POINT_2F p[3];
    const auto point = [&](D2D1_POINT_2F &q) { char *e = nullptr; q.x = std::strtof(d, &e), d = e, q.y = std::strtof(d, &e), d = e; };
    while (*d) {
        if (*d == ' ' || *d == ',') { ++d; continue; }
        if (std::isalpha(static_cast<unsigned char>(*d))) what = *d++;
        if (what == 'Z') { if (begun) to->EndFigure(D2D1_FIGURE_END_CLOSED); begun = false; continue; }
        point(p[0]);
        if (what == 'M') { if (begun) to->EndFigure(D2D1_FIGURE_END_OPEN); to->BeginFigure(p[0], filled ? D2D1_FIGURE_BEGIN_FILLED : D2D1_FIGURE_BEGIN_HOLLOW), begun = true, what = 'L'; }
        else if (what == 'L') to->AddLine(p[0]);
        else if (what == 'Q') point(p[1]), to->AddQuadraticBezier({p[0], p[1]});
        else if (what == 'C') point(p[1]), point(p[2]), to->AddBezier({p[0], p[1], p[2]});
        else break;
    }
    if (begun) to->EndFigure(D2D1_FIGURE_END_OPEN);
    to->Close();
    return g;
}
struct Lettering { const char *name; float width; const char *shapes; };
static const Lettering kLettering[] = {
#include "lettering.inc"
};
static const Outline &lettering(const char *name) {
    static std::map<std::string, Outline> made;
    const auto [at, fresh] = made.try_emplace(name);
    if (fresh)
        for (const Lettering &l : kLettering) {
            if (std::strcmp(l.name, name)) continue;
            at->second.width = l.width;
            std::string all = l.shapes;
            for (size_t from = 0, end; (end = all.find('|', from)) != std::string::npos; from = end + 1) at->second.shapes.push_back(outline(all.substr(from, end - from).c_str()));
        }
    return at->second;
}

// ---- a layer: a picture in memory, see-through where nothing was drawn
class Layer {
public:
    Com<ID3D11ShaderResourceView> on_card;
    int w = 0, h = 0;
    bool old = true;   // to be drawn anew
    bool begin(int width, int height, double unit, double left = 0, double top = 0) {   // unit: dots for one of the drawing's units; left, top: where in the drawing it begins
        if (width != w || height != h || !to) {
            to.drop(), bitmap.drop(), w = std::max(1, width), h = std::max(1, height);
            const D2D1_RENDER_TARGET_PROPERTIES how = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96, 96);
            if (FAILED(g_wic->CreateBitmap(static_cast<UINT>(w), static_cast<UINT>(h), GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, bitmap.out())) || FAILED(g_d2d->CreateWicBitmapRenderTarget(bitmap, how, to.out()))) return false;
            to->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE), brushes.clear();
        }
        k = unit, to->BeginDraw(), to->Clear({0, 0, 0, 0}), to->SetTransform(D2D1::Matrix3x2F::Translation(static_cast<float>(-left), static_cast<float>(-top)) * D2D1::Matrix3x2F::Scale(static_cast<float>(k), static_cast<float>(k)));
        return true;
    }
    void end() { to->SetTransform(D2D1::Matrix3x2F::Identity()), to->EndDraw(), old = false, on_card.drop(); }
    ID2D1RenderTarget *target() const { return to; }
    ID2D1Brush *brush(const Colour &c) {
        const unsigned key = static_cast<unsigned>(c.r * 255 + .5f) << 24 | static_cast<unsigned>(c.g * 255 + .5f) << 16 | static_cast<unsigned>(c.b * 255 + .5f) << 8 | static_cast<unsigned>(c.a * 255 + .5f);
        Com<ID2D1SolidColorBrush> &b = brushes[key];
        if (!b) to->CreateSolidColorBrush(D2D1::ColorF(c.r, c.g, c.b, c.a), b.out());
        return b;
    }
    void fill(const Box &b, const Colour &c) { to->FillRectangle(rect(b), brush(c)); }
    void frame(const Box &b, const Colour &c, double width) { to->DrawRectangle(rect({b.x + width / 2, b.y + width / 2, b.w - width, b.h - width}), brush(c), static_cast<float>(width)); }
    void round(const Box &b, double r, const Colour &c) { to->FillRoundedRectangle({rect(b), static_cast<float>(r), static_cast<float>(r)}, brush(c)); }
    void line(double x0, double y0, double x1, double y1, const Colour &c, double width) { to->DrawLine(at(x0, y0), at(x1, y1), brush(c), static_cast<float>(width)); }
    void circle(double x, double y, double r, const Colour &c, double width = 0) {
        const D2D1_ELLIPSE e{at(x, y), static_cast<float>(r), static_cast<float>(r)};
        width > 0 ? to->DrawEllipse(e, brush(c), static_cast<float>(width)) : to->FillEllipse(e, brush(c));
    }
    void shape(ID2D1Geometry *g, double x, double y, double size, const Colour &c, double width = 0) {   // width: only its line
        D2D1_MATRIX_3X2_F was;
        to->GetTransform(&was), to->SetTransform(D2D1::Matrix3x2F::Scale(static_cast<float>(size), static_cast<float>(size)) * D2D1::Matrix3x2F::Translation(static_cast<float>(x), static_cast<float>(y)) * *D2D1::Matrix3x2F::ReinterpretBaseType(&was));
        if (width > 0) { if (!rounded) g_d2d->CreateStrokeStyle(D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND), nullptr, 0, rounded.out()); to->DrawGeometry(g, brush(c), static_cast<float>(width), rounded); }
        else to->FillGeometry(g, brush(c));
        to->SetTransform(was);
    }
    void letters(const Outline &o, double x, double y, double size, const Colour &c) { for (const auto &g : o.shapes) shape(g, x, y, size, c); }
    void put(const Words &t, double x, double y, const Colour &c) { if (t.layout) to->DrawTextLayout(at(x, y), t.layout, brush(c), D2D1_DRAW_TEXT_OPTIONS_CLIP); }
    void clip(const Box &b) { to->PushAxisAlignedClip(rect(b), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE); }
    void unclip() { to->PopAxisAlignedClip(); }
    void picture(const std::vector<unsigned char> &bgra, int pw, int ph, const Box &from, const Box &b, bool dots) {   // dots: each stays a square
        Com<ID2D1Bitmap> m;
        if (SUCCEEDED(to->CreateBitmap({static_cast<UINT32>(pw), static_cast<UINT32>(ph)}, bgra.data(), static_cast<UINT32>(pw) * 4, D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE)), m.out())))
            to->DrawBitmap(m, rect(b), 1, dots ? D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR : D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, rect(from));
    }
    // What was drawn throws a soft shadow: on a bright sky words are read by it
    void shadow(double units, double down, const Colour &c) {
        Pixels p(bitmap, WICBitmapLockRead | WICBitmapLockWrite);
        if (!p.data) return;
        const int r = std::max(1, static_cast<int>(units * k / 2.6 + .5)), dy = static_cast<int>(down * k + .5);
        int x0 = w, x1 = -1, y0 = h, y1 = -1;
        for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) if (p.at(x, y)[3]) x0 = std::min(x0, x), x1 = std::max(x1, x), y0 = std::min(y0, y), y1 = std::max(y1, y);
        if (x1 < 0) return;
        x0 = std::max(0, x0 - r * 3), x1 = std::min(w - 1, x1 + r * 3), y0 = std::max(0, y0 - r * 3), y1 = std::min(h - 1, y1 + r * 3 + dy);
        const int bw = x1 - x0 + 1, bh = y1 - y0 + 1;
        std::vector<unsigned char> a(static_cast<size_t>(bw) * bh), b(a.size());
        for (int y = 0; y < bh; ++y) for (int x = 0; x < bw; ++x) if (const int from = y + y0 - dy; from >= 0) a[static_cast<size_t>(y) * bw + x] = p.at(x + x0, from)[3];
        const auto blur = [r](const unsigned char *from, unsigned char *out, int n, int step) {   // the mean of 2r + 1
            int sum = 0;
            for (int i = 0; i <= std::min(r, n - 1); ++i) sum += from[i * step];
            for (int i = 0; i < n; ++i) { out[i * step] = static_cast<unsigned char>(sum / (2 * r + 1)); if (i + r + 1 < n) sum += from[(i + r + 1) * step]; if (i - r >= 0) sum -= from[(i - r) * step]; }
        };
        for (int pass = 0; pass < 3; ++pass) {
            for (int y = 0; y < bh; ++y) blur(&a[static_cast<size_t>(y) * bw], &b[static_cast<size_t>(y) * bw], bw, 1);
            for (int x = 0; x < bw; ++x) blur(&b[static_cast<size_t>(x)], &a[static_cast<size_t>(x)], bh, bw);
        }
        for (int y = 0; y < bh; ++y)
            for (int x = 0; x < bw; ++x) {
                unsigned char *q = p.at(x + x0, y + y0);
                const float s = a[static_cast<size_t>(y) * bw + x] * c.a / 255 * (1 - q[3] / 255.0f);
                if (s <= 0) continue;
                q[0] = static_cast<unsigned char>(std::min(255.0f, q[0] + c.b * 255 * s)), q[1] = static_cast<unsigned char>(std::min(255.0f, q[1] + c.g * 255 * s)), q[2] = static_cast<unsigned char>(std::min(255.0f, q[2] + c.r * 255 * s)), q[3] = static_cast<unsigned char>(std::min(255.0f, q[3] + 255 * s));
            }
    }
    ID3D11ShaderResourceView *view(scene::Screen &s) {
        if (!on_card && bitmap) if (Pixels p(bitmap, WICBitmapLockRead); p.data) on_card = s.upload(p.data, w, h, static_cast<int>(p.stride));
        return on_card;
    }
    void over(std::vector<unsigned char> &bgra, int width, int height, int x0, int y0, double seen) {   // onto a picture in memory: without a graphics card
        if (!bitmap || seen <= 0) return;
        Pixels p(bitmap, WICBitmapLockRead);
        for (int y = 0; p.data && y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const unsigned char *q = p.at(x, y);
                const int tx = x + x0, ty = y + y0;
                if (!q[3] || tx < 0 || ty < 0 || tx >= width || ty >= height) continue;
                unsigned char *t = &bgra[(static_cast<size_t>(ty) * static_cast<size_t>(width) + static_cast<size_t>(tx)) * 4];
                for (int c = 0; c < 3; ++c) t[c] = static_cast<unsigned char>(std::min(255.0, q[c] * seen + t[c] * (1 - q[3] * seen / 255)));
            }
    }
    void forget() { on_card.drop(), old = true; }
private:
    struct Pixels {
        Com<IWICBitmapLock> lock;
        BYTE *data = nullptr;
        UINT stride = 0;
        Pixels(IWICBitmap *b, DWORD how) { UINT n = 0; if (b && SUCCEEDED(b->Lock(nullptr, how, lock.out())) && SUCCEEDED(lock->GetStride(&stride))) lock->GetDataPointer(&n, &data); }
        unsigned char *at(int x, int y) const { return data + static_cast<size_t>(y) * stride + static_cast<size_t>(x) * 4; }
    };
    static D2D1_RECT_F rect(const Box &b) { return {static_cast<float>(b.x), static_cast<float>(b.y), static_cast<float>(b.x + b.w), static_cast<float>(b.y + b.h)}; }
    static D2D1_POINT_2F at(double x, double y) { return {static_cast<float>(x), static_cast<float>(y)}; }
    double k = 1;
    Com<IWICBitmap> bitmap;
    Com<ID2D1RenderTarget> to;
    Com<ID2D1StrokeStyle> rounded;
    std::map<unsigned, Com<ID2D1SolidColorBrush>> brushes;
};
static bool save_png(const std::wstring &path, const std::vector<unsigned char> &bgra, int w, int h) {
    Com<IWICStream> s;
    Com<IWICBitmapEncoder> e;
    Com<IWICBitmapFrameEncode> f;
    WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGR;
    if (FAILED(g_wic->CreateStream(s.out())) || FAILED(s->InitializeFromFilename(path.c_str(), GENERIC_WRITE)) || FAILED(g_wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, e.out())) || FAILED(e->Initialize(s, WICBitmapEncoderNoCache)) ||
        FAILED(e->CreateNewFrame(f.out(), nullptr)) || FAILED(f->Initialize(nullptr)) || FAILED(f->SetSize(static_cast<UINT>(w), static_cast<UINT>(h))) || FAILED(f->SetPixelFormat(&format))) return false;
    std::vector<unsigned char> row(static_cast<size_t>(w) * 4);
    const bool bgr = IsEqualGUID(format, GUID_WICPixelFormat24bppBGR);
    for (int y = 0; y < h; ++y) {
        const unsigned char *from = &bgra[static_cast<size_t>(y) * w * 4];
        if (bgr) for (int x = 0; x < w; ++x) std::memcpy(&row[static_cast<size_t>(x) * 3], from + static_cast<size_t>(x) * 4, 3);
        else { std::memcpy(row.data(), from, row.size()); for (int x = 0; x < w; ++x) row[static_cast<size_t>(x) * 4 + 3] = 255; }
        if (FAILED(f->WritePixels(1, static_cast<UINT>(w) * (bgr ? 3 : 4), static_cast<UINT>(row.size()), row.data()))) return false;
    }
    return SUCCEEDED(f->Commit()) && SUCCEEDED(e->Commit());
}
}  // namespace paint
