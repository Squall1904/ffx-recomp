#include "quickmenu.hpp"
#include "keymap.hpp"   // keymap::tr: the menu in the language the launcher passes (PS2_LANG)

#include <algorithm>
#include <cmath>
#include <cstring>
#include <array>
#include <map>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace quickmenu {
namespace {

// The fallback font (no system font to draw with): 5 x 8 pixels per letter, printable ASCII (32 to 126), drawn for this project (no font
// file, no licence to carry). One letter a line, its 8 rows from the top separated by spaces, '#' a lit pixel.
constexpr const char *kFont[95] = {
    "..... ..... ..... ..... ..... ..... ..... .....",  // space
    "..#.. ..#.. ..#.. ..#.. ..#.. ..... ..#.. .....",  // !
    ".#.#. .#.#. ..... ..... ..... ..... ..... .....",  // "
    ".#.#. .#.#. ##### .#.#. ##### .#.#. .#.#. .....",  // #
    "..#.. .#### #.#.. .###. ..#.# ####. ..#.. .....",  // $
    "##... ##..# ...#. ..#.. .#... #..## ...## .....",  // %
    ".##.. #..#. #.#.. .#... #.#.# #..#. .##.# .....",  // &
    "..#.. ..#.. ..... ..... ..... ..... ..... .....",  // '
    "...#. ..#.. .#... .#... .#... ..#.. ...#. .....",  // (
    ".#... ..#.. ...#. ...#. ...#. ..#.. .#... .....",  // )
    "..... ..#.. #.#.# .###. #.#.# ..#.. ..... .....",  // *
    "..... ..#.. ..#.. ##### ..#.. ..#.. ..... .....",  // +
    "..... ..... ..... ..... ..... .##.. ..#.. .#...",  // ,
    "..... ..... ..... ##### ..... ..... ..... .....",  // -
    "..... ..... ..... ..... ..... .##.. .##.. .....",  // .
    "..... ....# ...#. ..#.. .#... #.... ..... .....",  // /
    ".###. #...# #..## #.#.# ##..# #...# .###. .....",  // 0
    "..#.. .##.. ..#.. ..#.. ..#.. ..#.. .###. .....",  // 1
    ".###. #...# ....# ...#. ..#.. .#... ##### .....",  // 2
    "##### ...#. ..#.. ...#. ....# #...# .###. .....",  // 3
    "...#. ..##. .#.#. #..#. ##### ...#. ...#. .....",  // 4
    "##### #.... ####. ....# ....# #...# .###. .....",  // 5
    "..##. .#... #.... ####. #...# #...# .###. .....",  // 6
    "##### ....# ...#. ..#.. .#... .#... .#... .....",  // 7
    ".###. #...# #...# .###. #...# #...# .###. .....",  // 8
    ".###. #...# #...# .#### ....# ...#. .##.. .....",  // 9
    "..... .##.. .##.. ..... .##.. .##.. ..... .....",  // :
    "..... .##.. .##.. ..... .##.. ..#.. .#... .....",  // ;
    "...#. ..#.. .#... #.... .#... ..#.. ...#. .....",  // <
    "..... ..... ##### ..... ##### ..... ..... .....",  // =
    ".#... ..#.. ...#. ....# ...#. ..#.. .#... .....",  // >
    ".###. #...# ....# ...#. ..#.. ..... ..#.. .....",  // ?
    ".###. #...# ....# .##.# #.#.# #.#.# .###. .....",  // @
    ".###. #...# #...# ##### #...# #...# #...# .....",  // A
    "####. #...# #...# ####. #...# #...# ####. .....",  // B
    ".###. #...# #.... #.... #.... #...# .###. .....",  // C
    "####. #...# #...# #...# #...# #...# ####. .....",  // D
    "##### #.... #.... ####. #.... #.... ##### .....",  // E
    "##### #.... #.... ####. #.... #.... #.... .....",  // F
    ".###. #...# #.... #.### #...# #...# .#### .....",  // G
    "#...# #...# #...# ##### #...# #...# #...# .....",  // H
    ".###. ..#.. ..#.. ..#.. ..#.. ..#.. .###. .....",  // I
    "..### ...#. ...#. ...#. ...#. #..#. .##.. .....",  // J
    "#...# #..#. #.#.. ##... #.#.. #..#. #...# .....",  // K
    "#.... #.... #.... #.... #.... #.... ##### .....",  // L
    "#...# ##.## #.#.# #.#.# #...# #...# #...# .....",  // M
    "#...# #...# ##..# #.#.# #..## #...# #...# .....",  // N
    ".###. #...# #...# #...# #...# #...# .###. .....",  // O
    "####. #...# #...# ####. #.... #.... #.... .....",  // P
    ".###. #...# #...# #...# #.#.# #..#. .##.# .....",  // Q
    "####. #...# #...# ####. #.#.. #..#. #...# .....",  // R
    ".#### #.... #.... .###. ....# ....# ####. .....",  // S
    "##### ..#.. ..#.. ..#.. ..#.. ..#.. ..#.. .....",  // T
    "#...# #...# #...# #...# #...# #...# .###. .....",  // U
    "#...# #...# #...# #...# #...# .#.#. ..#.. .....",  // V
    "#...# #...# #...# #.#.# #.#.# #.#.# .#.#. .....",  // W
    "#...# #...# .#.#. ..#.. .#.#. #...# #...# .....",  // X
    "#...# #...# .#.#. ..#.. ..#.. ..#.. ..#.. .....",  // Y
    "##### ....# ...#. ..#.. .#... #.... ##### .....",  // Z
    ".###. .#... .#... .#... .#... .#... .###. .....",  // [
    "..... #.... .#... ..#.. ...#. ....# ..... .....",  // backslash
    ".###. ...#. ...#. ...#. ...#. ...#. .###. .....",  // ]
    "..#.. .#.#. #...# ..... ..... ..... ..... .....",  // ^
    "..... ..... ..... ..... ..... ..... ##### .....",  // _
    ".#... ..#.. ..... ..... ..... ..... ..... .....",  // `
    "..... ..... .###. ....# .#### #...# .#### .....",  // a
    "#.... #.... #.##. ##..# #...# #...# ####. .....",  // b
    "..... ..... .###. #.... #.... #...# .###. .....",  // c
    "....# ....# .##.# #..## #...# #...# .#### .....",  // d
    "..... ..... .###. #...# ##### #.... .###. .....",  // e
    "..##. .#..# .#... ###.. .#... .#... .#... .....",  // f
    "..... ..... .#### #...# #...# .#### ....# .###.",  // g
    "#.... #.... #.##. ##..# #...# #...# #...# .....",  // h
    "..#.. ..... .##.. ..#.. ..#.. ..#.. .###. .....",  // i
    "...#. ..... ..##. ...#. ...#. ...#. #..#. .##..",  // j
    "#.... #.... #..#. #.#.. ##... #.#.. #..#. .....",  // k
    ".##.. ..#.. ..#.. ..#.. ..#.. ..#.. .###. .....",  // l
    "..... ..... ##.#. #.#.# #.#.# #.#.# #.#.# .....",  // m
    "..... ..... #.##. ##..# #...# #...# #...# .....",  // n
    "..... ..... .###. #...# #...# #...# .###. .....",  // o
    "..... ..... ####. #...# #...# ####. #.... #....",  // p
    "..... ..... .#### #...# #...# .#### ....# ....#",  // q
    "..... ..... #.##. ##..# #.... #.... #.... .....",  // r
    "..... ..... .###. #.... .###. ....# ####. .....",  // s
    ".#... .#... ###.. .#... .#... .#..# ..##. .....",  // t
    "..... ..... #...# #...# #...# #..## .##.# .....",  // u
    "..... ..... #...# #...# #...# .#.#. ..#.. .....",  // v
    "..... ..... #...# #...# #.#.# #.#.# .#.#. .....",  // w
    "..... ..... #...# .#.#. ..#.. .#.#. #...# .....",  // x
    "..... ..... #...# #...# #...# .#### ....# .###.",  // y
    "..... ..... ##### ...#. ..#.. .#... ##### .....",  // z
    "...#. ..#.. ..#.. .#... ..#.. ..#.. ...#. .....",  // {
    "..#.. ..#.. ..#.. ..#.. ..#.. ..#.. ..#.. .....",  // |
    ".#... ..#.. ..#.. ...#. ..#.. ..#.. .#... .....",  // }
    "..... ..... .#... #.#.# ...#. ..... ..... .....",  // ~
};

// ---- colours (straight RGBA, red in the low byte) ----------------------------------------------------------------------------------
constexpr std::uint32_t rgba(int r, int g, int b, int a) {
    return static_cast<std::uint32_t>(r) | static_cast<std::uint32_t>(g) << 8 | static_cast<std::uint32_t>(b) << 16 | static_cast<std::uint32_t>(a) << 24;
}
constexpr std::uint32_t kPanel = rgba(16, 18, 25, 240), kBorder = rgba(255, 255, 255, 26), kShadow = rgba(0, 0, 0, 120),
                        kTitle = rgba(246, 247, 250, 255), kText = rgba(214, 219, 230, 255), kTextLit = rgba(255, 255, 255, 255),
                        kDim = rgba(128, 136, 156, 255), kCaption = rgba(112, 121, 142, 255), kAccent = rgba(242, 193, 78, 255),
                        kAccentSoft = rgba(242, 193, 78, 30), kValue = rgba(184, 192, 210, 255), kValueLit = rgba(250, 216, 140, 255),
                        kChipFill = rgba(255, 255, 255, 8), kChipLine = rgba(255, 255, 255, 46), kDivider = rgba(255, 255, 255, 14),
                        kDanger = rgba(255, 92, 92, 255), kSwitchOff = rgba(78, 84, 100, 255), kKnob = rgba(250, 250, 252, 255),
                        kTrack = rgba(255, 255, 255, 34), kWarn = rgba(255, 150, 70, 255);

// ---- the canvas: rounded shapes with soft edges, blended over what is there ---------------------------------------------------------
struct Canvas {
    Picture &p;
    void blend(int x, int y, std::uint32_t color, float coverage) {
        if (x < 0 || y < 0 || x >= p.width || y >= p.height || coverage <= 0.0f) return;
        std::uint32_t &d = p.rgba[static_cast<std::size_t>(y) * p.width + x];
        const float sa = static_cast<float>(color >> 24) / 255.0f * std::min(coverage, 1.0f);
        if (sa <= 0.0f) return;
        const float da = static_cast<float>(d >> 24) / 255.0f, oa = sa + da * (1.0f - sa);
        std::uint32_t out = 0;
        for (int c = 0; c < 3; ++c) {
            const float s = static_cast<float>((color >> (8 * c)) & 255u), t = static_cast<float>((d >> (8 * c)) & 255u);
            const float v = oa > 0.0f ? (s * sa + t * da * (1.0f - sa)) / oa : 0.0f;
            out |= static_cast<std::uint32_t>(std::clamp(v + 0.5f, 0.0f, 255.0f)) << (8 * c);
        }
        d = out | static_cast<std::uint32_t>(std::clamp(oa * 255.0f + 0.5f, 0.0f, 255.0f)) << 24;
    }
    // signed distance from (px, py) to a rounded rectangle (negative inside)
    static float distance(float px, float py, float x, float y, float w, float h, float r) {
        const float cx = x + w * 0.5f, cy = y + h * 0.5f;
        const float qx = std::fabs(px - cx) - (w * 0.5f - r), qy = std::fabs(py - cy) - (h * 0.5f - r);
        const float ox = std::max(qx, 0.0f), oy = std::max(qy, 0.0f);
        return std::sqrt(ox * ox + oy * oy) + std::min(std::max(qx, qy), 0.0f) - r;
    }
    void round_rect(float x, float y, float w, float h, float r, std::uint32_t color) {
        r = std::min(r, std::min(w, h) * 0.5f);
        for (int j = static_cast<int>(std::floor(y)); j < static_cast<int>(std::ceil(y + h)); ++j)
            for (int i = static_cast<int>(std::floor(x)); i < static_cast<int>(std::ceil(x + w)); ++i)
                blend(i, j, color, std::clamp(0.5f - distance(i + 0.5f, j + 0.5f, x, y, w, h, r), 0.0f, 1.0f));
    }
    void outline(float x, float y, float w, float h, float r, float t, std::uint32_t color) {
        r = std::min(r, std::min(w, h) * 0.5f);
        for (int j = static_cast<int>(std::floor(y)) - 1; j <= static_cast<int>(std::ceil(y + h)); ++j)
            for (int i = static_cast<int>(std::floor(x)) - 1; i <= static_cast<int>(std::ceil(x + w)); ++i) {
                const float d = distance(i + 0.5f, j + 0.5f, x, y, w, h, r);
                blend(i, j, color, std::clamp(0.5f - std::fabs(d + t * 0.5f) + t * 0.5f, 0.0f, 1.0f));
            }
    }
    // a soft shadow under a rounded rectangle: the coverage falls off over `spread` pixels outside it
    void shadow(float x, float y, float w, float h, float r, float spread, std::uint32_t color) {
        for (int j = static_cast<int>(y - spread); j < static_cast<int>(y + h + spread); ++j)
            for (int i = static_cast<int>(x - spread); i < static_cast<int>(x + w + spread); ++i) {
                const float d = distance(i + 0.5f, j + 0.5f, x, y, w, h, r);
                if (d < 0.0f) continue;
                const float t = 1.0f - std::min(d / spread, 1.0f);
                blend(i, j, color, t * t);
            }
    }
    void fill(int x, int y, int w, int h, std::uint32_t color) {
        for (int j = y; j < y + h; ++j)
            for (int i = x; i < x + w; ++i) blend(i, j, color, 1.0f);
    }
};

// ---- text ----------------------------------------------------------------------------------------------------------------------------
// The menu's text in Segoe UI (Windows' own interface font, drawn by GDI with grey-scale smoothing), else in the built-in pixel font.
// px is the height of the letters' em in window pixels.
class Text {
public:
    int width(const std::string &s, int px, bool bold) {
#ifdef _WIN32
        if (ready()) {
            const std::wstring w = wide(s);
            SelectObject(dc_, font(px, bold));
            SIZE size{};
            GetTextExtentPoint32W(dc_, w.c_str(), static_cast<int>(w.size()), &size);
            return size.cx;
        }
#endif
        (void)bold;
        return static_cast<int>(plain(s).size()) * 6 * pixel(px);
    }
    // draws s with its top at y (the line is about 1.3 px tall)
    void draw(Canvas &c, int x, int y, const std::string &s, int px, bool bold, std::uint32_t color) {
        if (s.empty()) return;
#ifdef _WIN32
        if (ready()) {
            const std::wstring w = wide(s);
            HFONT f = font(px, bold);
            SelectObject(dc_, f);
            SIZE size{};
            GetTextExtentPoint32W(dc_, w.c_str(), static_cast<int>(w.size()), &size);
            const int tw = size.cx + px / 2 + 2, th = size.cy + 2;
            BITMAPINFO bi{};
            bi.bmiHeader.biSize = sizeof bi.bmiHeader;
            bi.bmiHeader.biWidth = tw;
            bi.bmiHeader.biHeight = -th;
            bi.bmiHeader.biPlanes = 1;
            bi.bmiHeader.biBitCount = 32;
            bi.bmiHeader.biCompression = BI_RGB;
            void *bits = nullptr;
            HBITMAP bmp = CreateDIBSection(dc_, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
            if (!bmp || !bits) {
                if (bmp) DeleteObject(bmp);
                return;
            }
            HGDIOBJ old = SelectObject(dc_, bmp);
            std::memset(bits, 0, static_cast<std::size_t>(tw) * th * 4);
            SetBkMode(dc_, TRANSPARENT);
            SetTextColor(dc_, RGB(255, 255, 255));
            TextOutW(dc_, 1, 1, w.c_str(), static_cast<int>(w.size()));
            GdiFlush();
            const std::uint32_t *px32 = static_cast<const std::uint32_t *>(bits);
            for (int j = 0; j < th; ++j)
                for (int i = 0; i < tw; ++i) {
                    const std::uint32_t v = px32[static_cast<std::size_t>(j) * tw + i];
                    const int g = static_cast<int>(((v & 255u) + ((v >> 8) & 255u) + ((v >> 16) & 255u)) / 3u);
                    if (g) c.blend(x + i - 1, y + j - 1, color, static_cast<float>(g) / 255.0f);
                }
            SelectObject(dc_, old);
            DeleteObject(bmp);
            return;
        }
#endif
        (void)bold;
        const int s2 = pixel(px);
        int cx = x;
        for (unsigned char ch : plain(s)) {
            const char *glyph = kFont[(ch >= 32 && ch <= 126 ? ch : '?') - 32];
            for (int row = 0; row < 8; ++row)
                for (int col = 0; col < 5; ++col)
                    if (glyph[row * 6 + col] == '#') c.fill(cx + col * s2, y + (px - 8 * s2) / 2 + row * s2, s2, s2, color);
            cx += 6 * s2;
        }
    }
    int line_height(int px) const { return px * 4 / 3; }

private:
    static int pixel(int px) { return std::max(1, px / 9); }
    // the pixel font knows ASCII only: the arrows and dots of the menu become plain letters
    static std::string plain(const std::string &s) {
        std::string out;
        for (std::size_t i = 0; i < s.size(); ++i) {
            const unsigned char ch = static_cast<unsigned char>(s[i]);
            if (ch < 0x80) {
                out += static_cast<char>(ch);
                continue;
            }
            if (s.compare(i, 3, "\xE2\x80\xB9") == 0) out += '<';
            else if (s.compare(i, 3, "\xE2\x80\xBA") == 0) out += '>';
            else if (s.compare(i, 3, "\xE2\x80\xA6") == 0) out += "...";
            else if (s.compare(i, 3, "\xE2\x86\x90") == 0) out += '<';
            else if (s.compare(i, 3, "\xE2\x86\x92") == 0) out += '>';
            else if (s.compare(i, 3, "\xE2\x80\x93") == 0) out += '-';
            else if (s.compare(i, 2, "\xC2\xB7") == 0) out += '-';
            else out += '?';
            while (i + 1 < s.size() && (static_cast<unsigned char>(s[i + 1]) & 0xC0u) == 0x80u) ++i;
        }
        return out;
    }
#ifdef _WIN32
    HDC dc_ = nullptr;
    bool tried_ = false, ok_ = false;
    std::map<int, HFONT> fonts_;
    bool ready() {
        if (!tried_) {
            tried_ = true;
            dc_ = CreateCompatibleDC(nullptr);
            ok_ = dc_ != nullptr;
        }
        return ok_;
    }
    HFONT font(int px, bool bold) {
        const int key = px * 2 + (bold ? 1 : 0);
        auto at = fonts_.find(key);
        if (at != fonts_.end()) return at->second;
        HFONT f = CreateFontW(-px, 0, 0, 0, bold ? FW_SEMIBOLD : FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS,
                              ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
        fonts_[key] = f;
        return f;
    }
    static std::wstring wide(const std::string &s) {
        const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
        std::wstring w(static_cast<std::size_t>(std::max(n, 0)), L'\0');
        if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
        return w;
    }
#endif
};

Text &text() {
    static Text t;
    return t;
}

// ---- the entries -------------------------------------------------------------------------------------------------------------------
// The menu's pages of entries (2026-12-19, the user's request: the main page had grown to 18 lines, taller than a 1440-line screen): the
// main page with what is used while playing and three sub pages. Each entry: what it does, the program's key for the same thing (shown
// in a small box at the right end, "" for none), and a caption above it when it starts a group.
struct Entry {
    Command cmd;
    const char *key;
    const char *group_en, *group_pt;
};
const std::vector<Entry> &entries_of(int page) {   // 0 main, 1 picture, 2 controls
    static const std::vector<Entry> kMain = {
        {Command::resume, "F1", "GAME", "JOGO"}, {Command::save, "F5", "", ""}, {Command::load, "F8", "", ""}, {Command::speed, "F6", "", ""},
        {Command::volume, "", "SETTINGS", "DEFINI\xC3\x87\xC3\x95" "ES"}, {Command::game_options, "", "", ""}, {Command::picture_page, "", "", ""},
        {Command::controls_page, "", "", ""}, {Command::defaults, "", "", ""}, {Command::restart, "", "", ""}, {Command::quit, "", "", ""}};
    static const std::vector<Entry> kPicture = {
        {Command::preset, "", "", ""}, {Command::look, "F2", "", ""}, {Command::aa, "", "", ""}, {Command::shape, "F3", "", ""}, {Command::scale, "", "", ""},
        {Command::sharp_2d, "", "", ""}, {Command::detail, "", "", ""}, {Command::distant, "", "", ""}, {Command::fullscreen, "F11", "", ""},
        {Command::fps, "\xC2\xAB", "", ""}, {Command::vram, "", "", ""}, {Command::back_page, "", "", ""}};
    static const std::vector<Entry> kControls = {
        {Command::icons, "", "", ""}, {Command::keys, "", "", ""}, {Command::change_keys, "", "", ""}, {Command::back_page, "", "", ""}};
    return page == 1 ? kPicture : page == 2 ? kControls : kMain;
}
constexpr int kVisibleRows = 11;  // lines of the keys page shown at once; the page scrolls

const char *const kLeft = "\xE2\x80\xB9", *const kRight = "\xE2\x80\xBA", *const kDot = "  \xC2\xB7  ";

std::string label_of(Command c) {
    using keymap::tr;
    switch (c) {
    case Command::resume: return tr("Resume", "Continuar");
    case Command::save: return tr("Quick save", "Save r\xC3\xA1pido");
    case Command::load: return tr("Quick load", "Carregar save r\xC3\xA1pido");
    case Command::volume: return tr("Volume", "Volume");
    case Command::preset: return tr("Preset", "Predefini\xC3\xA7\xC3\xA3o");
    case Command::look: return tr("Picture look", "Estilo da imagem");
    case Command::aa: return tr("Anti-aliasing", "Anti-aliasing");
    case Command::shape: return tr("Picture shape", "Formato da imagem");
    case Command::scale: return tr("Resolution", "Resolu\xC3\xA7\xC3\xA3o");
    case Command::sharp_2d: return tr("Text and menus", "Texto e menus");
    case Command::detail: return tr("Texture detail", "Detalhe das texturas");
    case Command::distant: return tr("Distant textures", "Texturas ao longe");
    case Command::fullscreen: return tr("Full screen", "Ecr\xC3\xA3 inteiro");
    case Command::fps: return tr("Show FPS", "Mostrar FPS");
    case Command::vram: return tr("Show VRAM", "Mostrar VRAM");
    case Command::speed: return tr("Game speed", "Velocidade do jogo");
    case Command::icons: return tr("Button icons", "\xC3\x8D" "cones dos bot\xC3\xB5" "es");
    case Command::keys: return tr("Show keys", "Ver teclas");
    case Command::change_keys: return tr("Change keys", "Mudar teclas");
    case Command::defaults: return tr("Default settings", "Repor predefini\xC3\xA7\xC3\xB5" "es");
    case Command::restart: return tr("Restart the game", "Recome\xC3\xA7" "ar o jogo");
    case Command::quit: return tr("Quit the game", "Sair do jogo");
    case Command::game_options: return tr("Game options", "Op\xC3\xA7\xC3\xB5" "es do jogo");
    case Command::picture_page: return tr("Picture", "Imagem");
    case Command::controls_page: return tr("Controls", "Controlos");
    case Command::back_page: return tr("Back", "Voltar");
    default: return "";
    }
}

// the value shown at the right of an entry that goes through choices ("" for the others)
std::string value_of(Command c, const Values &v) {
    switch (c) {
    case Command::load: return v.load_choice;
    case Command::speed: return v.speed <= 1 ? keymap::tr("1x (normal)", "1x (normal)") : std::to_string(v.speed) + "x";
    case Command::volume: return std::to_string(v.volume) + "%";
    case Command::preset: return v.preset;
    case Command::look: return v.look;
    case Command::aa: return v.aa;
    case Command::shape: return v.shape;
    case Command::icons: {
        const char *now = v.icons_now ? "Xbox" : "PlayStation";
        return v.icons_choice < 0 ? std::string("Auto") + kDot + now : std::string(now);
    }
    case Command::scale:
        if (v.scale_auto) return "Auto (" + std::to_string(v.scale_now) + "x)";
        return v.scale_next == 1 ? "1x (480p)" : v.scale_next == 2 ? "2x (720p)" : v.scale_next == 3 ? "3x (1080p)" : "4x (1440p / 4K)";
    case Command::sharp_2d: {
        static const char *const kNames[] = {"Soft", "Sharp", "Sharpest"};
        static const char *const kNomes[] = {"Suave", "N\xC3\xADtido", "Muito n\xC3\xADtido"};
        const auto name = [](int n) { const int i = n >= 0 && n <= 2 ? n : 1; return std::string(keymap::tr(kNames[i], kNomes[i])); };
        if (v.sharp_locked) return name(v.sharp_now) + " (PS2_SHARP_2D)";
        return name(v.sharp_next) + (v.sharp_next != v.sharp_now ? std::string(kDot) + keymap::tr("next start", "pr\xC3\xB3ximo arranque") : "");
    }
    case Command::distant: {
        const auto name = [](bool smooth) { return std::string(smooth ? keymap::tr("Smooth", "Suaves") : keymap::tr("Normal", "Normais")); };
        if (v.distant_locked) return name(v.distant_now) + " (PS2_MIN_FILTER)";
        return name(v.distant_next) + (v.distant_next != v.distant_now ? std::string(kDot) + keymap::tr("next start", "pr\xC3\xB3ximo arranque") : "");
    }
    default: return "";
    }
}

// sizes: everything is laid out for a 1080-line window and multiplied by k
struct Scale {
    float k;
    int operator()(float v) const { return std::max(1, static_cast<int>(std::lround(v * k))); }
};

// below 1 while a page would be taller than the window (Menu::draw draws it once more, smaller)
float g_fit = 1.0f;
bool g_fit_pass = false;
Scale scale_for(int window_width, int window_height) {
    return Scale{std::clamp(std::min(window_height / 1080.0f, window_width / 1700.0f) * 1.05f, 0.55f, 3.0f) * g_fit};
}

// the panel's frame: transparent around, a soft shadow, the rounded panel with a thin light border
void frame(Canvas &c, const Scale &u, int w, int h) {
    const float m = static_cast<float>(u(18)), r = static_cast<float>(u(18));
    c.shadow(m, m + u(4), w - 2 * m, h - 2 * m, r, static_cast<float>(u(16)), kShadow);
    c.round_rect(m, m, w - 2 * m, h - 2 * m, r, kPanel);
    c.outline(m, m, w - 2 * m, h - 2 * m, r, std::max(1.0f, u.k), kBorder);
}

// a small box with a key's name in it (F1, F5 ...), its right end at x
// The hints follow the controller when the menu is used with one (Values::pad, set at each drawing): a key written "@0" to "@3" is a
// face button of the layout in use (top, right, bottom, left: Y B A X on an Xbox pad, triangle circle cross square on a PlayStation one),
// drawn as the button itself; the others are written out ("L3 + R3", "LB / RB").
bool g_hint_xbox = true;
float pad_glyph_distance(bool xbox, int which, float px, float py, float d);
std::uint32_t pad_glyph_colour(bool xbox, int which);
int face_width(const Scale &u) { return u(22); }
void face_button(Canvas &c, const Scale &u, int x, int mid_y, int which) {
    const int d = face_width(u), y = mid_y - d / 2;
    c.round_rect(static_cast<float>(x), static_cast<float>(y), static_cast<float>(d), static_cast<float>(d), d * 0.5f, rgba(24, 26, 31, 255));
    c.outline(static_cast<float>(x), static_cast<float>(y), static_cast<float>(d), static_cast<float>(d), d * 0.5f, std::max(1.0f, u.k), rgba(110, 116, 126, 255));
    const float cx = x + d * 0.5f, cy = y + d * 0.5f;
    const std::uint32_t col = pad_glyph_colour(g_hint_xbox, which);
    for (int j = y; j < y + d; ++j)
        for (int i = x; i < x + d; ++i) {
            const float cover = std::clamp(0.5f - pad_glyph_distance(g_hint_xbox, which, i + 0.5f - cx, j + 0.5f - cy, static_cast<float>(d)), 0.0f, 1.0f);
            if (cover > 0.0f) c.blend(i, j, col, cover);
        }
}
bool is_face(const std::string &key) { return key.size() == 2 && key[0] == '@' && key[1] >= '0' && key[1] <= '3'; }

int chip(Canvas &c, const Scale &u, int right, int mid_y, const std::string &key) {
    if (key.empty()) return right;
    if (is_face(key)) {
        face_button(c, u, right - face_width(u), mid_y, key[1] - '0');
        return right - face_width(u);
    }
    Text &t = text();
    const int px = u(13), tw = t.width(key, px, true), w = tw + u(14), h = u(22);
    const int x = right - w, y = mid_y - h / 2;
    c.round_rect(static_cast<float>(x), static_cast<float>(y), static_cast<float>(w), static_cast<float>(h), static_cast<float>(u(6)), kChipFill);
    c.outline(static_cast<float>(x), static_cast<float>(y), static_cast<float>(w), static_cast<float>(h), static_cast<float>(u(6)), std::max(1.0f, u.k * 0.9f), kChipLine);
    t.draw(c, x + (w - tw) / 2, mid_y - t.line_height(px) / 2, key, px, true, kDim);
    return x;
}

// an on / off switch, its right end at x
int toggle(Canvas &c, const Scale &u, int right, int mid_y, bool on) {
    const int w = u(42), h = u(24), x = right - w, y = mid_y - h / 2;
    c.round_rect(static_cast<float>(x), static_cast<float>(y), static_cast<float>(w), static_cast<float>(h), h * 0.5f, on ? kAccent : kSwitchOff);
    const float d = h - 2.0f * u(3);
    c.round_rect(on ? x + w - u(3) - d : static_cast<float>(x + u(3)), static_cast<float>(y + u(3)), d, d, d * 0.5f, kKnob);
    return x;
}

// The flags of the languages, as in the launcher: the United Kingdom for English, Portugal for Portuguese, then France, Spain and
// Germany (2026-12-20). Drawn into a w x h box at x, y
// with rounded corners; a flag that is not the language in use is dimmed (less when the pointer is on it), the one in use has a gold ring.
float segment_distance(float px, float py, float ax, float ay, float bx, float by) {
    const float vx = bx - ax, vy = by - ay, t = std::clamp(((px - ax) * vx + (py - ay) * vy) / (vx * vx + vy * vy), 0.0f, 1.0f);
    const float dx = px - ax - t * vx, dy = py - ay - t * vy;
    return std::sqrt(dx * dx + dy * dy);
}
std::uint32_t flag_colour(int lang, float fx, float fy, float w, float h) {
    if (lang == 2) return fx < w / 3 ? rgba(0, 85, 164, 255) : fx < 2 * w / 3 ? rgba(255, 255, 255, 255) : rgba(239, 65, 53, 255);   // France
    if (lang == 3) return fy < h / 4 || fy >= 3 * h / 4 ? rgba(170, 21, 27, 255) : rgba(241, 191, 0, 255);                        // Spain
    if (lang == 4) return fy < h / 3 ? rgba(0, 0, 0, 255) : fy < 2 * h / 3 ? rgba(221, 0, 0, 255) : rgba(255, 206, 0, 255);       // Germany
    if (lang == 5) return fx < w / 3 ? rgba(0, 146, 70, 255) : fx < 2 * w / 3 ? rgba(255, 255, 255, 255) : rgba(206, 43, 55, 255);   // Italy (21/12)
    if (lang == 1) {
        const float cx = w * 0.4f, cy = h * 0.5f, rr = h * 0.3f;
        const float sw = rr * 1.05f, sh = rr * 1.25f;
        if (std::fabs(fx - cx) < sw * 0.3f && std::fabs(fy - cy) < sh * 0.3f) return rgba(255, 255, 255, 255);
        if (std::fabs(fx - cx) < sw * 0.5f && std::fabs(fy - cy) < sh * 0.5f) return rgba(214, 0, 0, 255);
        if ((fx - cx) * (fx - cx) + (fy - cy) * (fy - cy) < rr * rr) return rgba(255, 221, 0, 255);
        return fx < w * 0.4f ? rgba(0, 102, 0, 255) : rgba(255, 0, 0, 255);
    }
    const float c = h / 3.0f, r = h / 5.0f;
    if (std::fabs(fx - w * 0.5f) < r * 0.5f || std::fabs(fy - h * 0.5f) < r * 0.5f) return rgba(200, 16, 46, 255);
    if (std::fabs(fx - w * 0.5f) < c * 0.5f || std::fabs(fy - h * 0.5f) < c * 0.5f) return rgba(255, 255, 255, 255);
    const float d = std::min(segment_distance(fx, fy, 0, 0, w, h), segment_distance(fx, fy, w, 0, 0, h));
    if (d < h * 0.035f) return rgba(200, 16, 46, 255);
    if (d < h * 0.1f) return rgba(255, 255, 255, 255);
    return rgba(1, 33, 105, 255);
}
void draw_flag(Canvas &c, const Scale &u, int lang, int x, int y, int w, int h, bool chosen, bool hover) {
    const float r = h * 0.18f;
    for (int j = y; j < y + h; ++j)
        for (int i = x; i < x + w; ++i) {
            const float cover = std::clamp(0.5f - Canvas::distance(i + 0.5f, j + 0.5f, static_cast<float>(x), static_cast<float>(y), static_cast<float>(w), static_cast<float>(h), r), 0.0f, 1.0f);
            if (cover <= 0.0f) continue;
            float sum[4] = {};  // 2 x 2 samples inside the pixel: the thin crosses stay smooth
            for (int s = 0; s < 4; ++s) {
                const std::uint32_t col = flag_colour(lang, i - x + 0.25f + 0.5f * (s & 1), j - y + 0.25f + 0.5f * (s >> 1), static_cast<float>(w), static_cast<float>(h));
                for (int k = 0; k < 3; ++k) sum[k] += static_cast<float>((col >> (8 * k)) & 255u) * 0.25f;
            }
            c.blend(i, j, rgba(static_cast<int>(sum[0]), static_cast<int>(sum[1]), static_cast<int>(sum[2]), 255), cover);
            if (!chosen) c.blend(i, j, rgba(6, 8, 13, hover ? 70 : 150), cover);
        }
    const float t = chosen ? std::max(1.0f, u.k * 1.6f) : std::max(1.0f, u.k);
    c.outline(x - t - 0.5f, y - t - 0.5f, w + 2 * t + 1.0f, h + 2 * t + 1.0f, r + t, t, chosen ? kAccent : rgba(255, 255, 255, hover ? 90 : 40));
}

// The four face buttons of a layout, as small round buttons in a row ending at `right` (PlayStation: the green triangle, red circle, blue
// cross and pink square; Xbox: Y, B, A, X in their colours), for the entry of the button icons and the launcher's choice. Returns the left end.
std::uint32_t pad_glyph_colour(bool xbox, int which) {
    static const std::uint32_t kPs[4] = {rgba(64, 226, 160, 255), rgba(255, 102, 102, 255), rgba(124, 178, 232, 255), rgba(255, 105, 248, 255)};
    static const std::uint32_t kXb[4] = {rgba(242, 194, 27, 255), rgba(225, 55, 47, 255), rgba(96, 190, 43, 255), rgba(47, 127, 214, 255)};
    return (xbox ? kXb : kPs)[which & 3];
}
// how far the point (in a button of diameter d, centre at 0, 0) is outside the glyph's stroke (negative inside)
float pad_glyph_distance(bool xbox, int which, float px, float py, float d) {
    const float s = d * 0.27f, stroke = d * (xbox ? 0.085f : 0.07f);
    if (xbox) {  // the letters Y, B, A, X drawn from strokes
        switch (which & 3) {
        case 0: return std::min({segment_distance(px, py, -s * 0.8f, -s, 0, 0), segment_distance(px, py, s * 0.8f, -s, 0, 0), segment_distance(px, py, 0, 0, 0, s)}) - stroke;
        case 1: {  // B: the upright and two bowls
            const float up = segment_distance(px, py, -s * 0.6f, -s, -s * 0.6f, s);
            const float top = std::fabs(std::sqrt((px - s * 0.05f) * (px - s * 0.05f) * 1.4f + (py + s * 0.5f) * (py + s * 0.5f)) - s * 0.5f) + (px < -s * 0.6f ? 1e3f : 0.0f);
            const float low = std::fabs(std::sqrt((px - s * 0.1f) * (px - s * 0.1f) * 1.2f + (py - s * 0.5f) * (py - s * 0.5f)) - s * 0.5f) + (px < -s * 0.6f ? 1e3f : 0.0f);
            return std::min({up, top, low}) - stroke;
        }
        case 2: return std::min({segment_distance(px, py, -s * 0.8f, s, 0, -s), segment_distance(px, py, s * 0.8f, s, 0, -s), segment_distance(px, py, -s * 0.45f, s * 0.25f, s * 0.45f, s * 0.25f)}) - stroke;
        default: return std::min(segment_distance(px, py, -s * 0.8f, -s, s * 0.8f, s), segment_distance(px, py, s * 0.8f, -s, -s * 0.8f, s)) - stroke;
        }
    }
    switch (which & 3) {
    case 0: {  // triangle
        const float ax = 0, ay = -s * 1.05f, bx = -s, by = s * 0.7f, cx = s, cy = s * 0.7f;
        return std::min({segment_distance(px, py, ax, ay, bx, by), segment_distance(px, py, bx, by, cx, cy), segment_distance(px, py, cx, cy, ax, ay)}) - stroke;
    }
    case 1: return std::fabs(std::sqrt(px * px + py * py) - s) - stroke;  // circle
    case 2: return std::min(segment_distance(px, py, -s, -s, s, s), segment_distance(px, py, s, -s, -s, s)) - stroke;  // cross
    default: return std::fabs(std::max(std::fabs(px), std::fabs(py)) - s * 0.85f) - stroke;  // square
    }
}
int pad_glyphs(Canvas &c, const Scale &u, int right, int mid_y, bool xbox, bool lit) {
    const int d = u(22), gap = u(5);
    // Xbox in its diamond order read left to right as Y B A X; PlayStation as triangle, circle, cross, square
    for (int k = 3; k >= 0; --k) {
        const int x = right - d, y = mid_y - d / 2;
        c.round_rect(static_cast<float>(x), static_cast<float>(y), static_cast<float>(d), static_cast<float>(d), d * 0.5f, rgba(24, 26, 31, 255));
        c.outline(static_cast<float>(x), static_cast<float>(y), static_cast<float>(d), static_cast<float>(d), d * 0.5f, std::max(1.0f, u.k), lit ? rgba(150, 156, 168, 255) : rgba(92, 97, 106, 255));
        const float cx = x + d * 0.5f, cy = y + d * 0.5f;
        const std::uint32_t col = pad_glyph_colour(xbox, k);
        for (int j = y; j < y + d; ++j)
            for (int i = x; i < x + d; ++i) {
                const float dist = pad_glyph_distance(xbox, k, i + 0.5f - cx, j + 0.5f - cy, static_cast<float>(d));
                const float cover = std::clamp(0.5f - dist, 0.0f, 1.0f);
                if (cover > 0.0f) c.blend(i, j, col, cover);
            }
        right = x - gap;
    }
    return right + gap;
}

}  // namespace

int Menu::flag_at(int x, int y) const {
    if (page_ != Page::main || !flag_w_) return -1;
    const int pad = flag_h_ / 4;
    for (int f = 0; f < keymap::kLanguageCount; ++f)
        if (x >= flag_x_[f] - pad && x < flag_x_[f] + flag_w_ + pad && y >= flag_y_ - pad && y < flag_y_ + flag_h_ + pad) return f;
    return -1;
}

int Menu::count() const {
    return page_ == Page::keys ? key_rows_ + 2 : page_ == Page::options ? option_rows_ + 1 : static_cast<int>(entries_of(page_ == Page::picture ? 1 : page_ == Page::controls ? 2 : 0).size());
}

void Menu::fit() {
    const int shown = std::min(key_rows_, kVisibleRows);
    if (selected_ < key_rows_) {
        if (selected_ < top_) top_ = selected_;
        if (selected_ >= top_ + shown) top_ = selected_ - shown + 1;
    }
    top_ = std::clamp(top_, 0, std::max(0, key_rows_ - shown));
}

bool Menu::back() {
    if (page_ == Page::main) return false;
    if (page_ == Page::keys) {   // opened from the Controls page: back there
        page_ = Page::controls;
        selected_ = sub_selected_;
    } else {
        page_ = Page::main;
        selected_ = main_selected_;
    }
    capturing_ = false;
    defaults_armed_ = false;
    return true;
}

void Menu::open() {
    open_ = true;
    quit_armed_ = false;
    reset_armed_ = false;
    restart_armed_ = false;
    page_ = Page::main;
    capturing_ = false;
    defaults_armed_ = false;
    top_ = 0;
    selected_ = 0;  // always starts on Resume, so a second press of the key that opened it gives the game back
}

void Menu::move(int delta) {
    quit_armed_ = false;
    reset_armed_ = false;
    restart_armed_ = false;
    defaults_armed_ = false;
    const int n = count();
    selected_ = (selected_ + delta % n + n) % n;
    if (page_ == Page::keys) fit();
}

Command Menu::choose() {
    if (page_ == Page::options) {
        if (selected_ < option_rows_) return Command::option_toggle;
        back();
        return Command::none;
    }
    if (page_ == Page::keys) {
        if (selected_ < key_rows_) {
            capturing_ = true;
            return Command::key_edit;
        }
        if (selected_ == key_rows_) {
            if (!defaults_armed_) {
                defaults_armed_ = true;  // asks once
                return Command::none;
            }
            defaults_armed_ = false;
            return Command::key_defaults;
        }
        back();
        return Command::none;
    }
    const Command c = entries_of(page_ == Page::picture ? 1 : page_ == Page::controls ? 2 : 0)[static_cast<std::size_t>(selected_)].cmd;
    if (c == Command::back_page) {
        back();
        return c;
    }
    if (c == Command::game_options || c == Command::picture_page || c == Command::controls_page) {
        main_selected_ = selected_;
        page_ = c == Command::game_options ? Page::options : c == Command::picture_page ? Page::picture : Page::controls;
        selected_ = 0;
        return c;
    }
    if (c == Command::change_keys) {
        sub_selected_ = selected_;
        page_ = Page::keys;
        selected_ = 0;
        top_ = 0;
        capturing_ = false;
        defaults_armed_ = false;
        return c;
    }
    if (c == Command::defaults) {
        if (!reset_armed_) {
            reset_armed_ = true;  // asks once
            return Command::none;
        }
        reset_armed_ = false;
        restart_armed_ = false;
        return c;
    }
    if (c == Command::restart) {
        if (!restart_armed_) {
            restart_armed_ = true;  // asks once
            return Command::none;
        }
        restart_armed_ = false;
        return c;
    }
    if (c != Command::quit) return c;
    if (quit_armed_) return c;
    quit_armed_ = true;  // asks once
    return Command::none;
}

Command Menu::side() const {
    if (page_ == Page::options) return selected_ < option_rows_ ? Command::option_toggle : Command::none;
    if (page_ == Page::keys) return Command::none;
    const Command c = entries_of(page_ == Page::picture ? 1 : page_ == Page::controls ? 2 : 0)[static_cast<std::size_t>(selected_)].cmd;
    return c == Command::preset || c == Command::load || c == Command::speed || c == Command::volume || c == Command::look || c == Command::aa || c == Command::shape || c == Command::scale || c == Command::sharp_2d || c == Command::detail || c == Command::distant || c == Command::fullscreen || c == Command::fps || c == Command::vram || c == Command::icons ? c
                                                                                                                                              : Command::none;
}

bool Menu::select_at(int x, int y) {
    if ((page_ == Page::keys && capturing_) || x < entry_x_ || x >= entry_x_ + entry_w_) return false;
    for (const Hit &h : hits_)
        if (y >= h.y0 && y < h.y1) {
            if (h.index != selected_) {
                quit_armed_ = false;
                reset_armed_ = false;
                restart_armed_ = false;
                defaults_armed_ = false;
            }
            selected_ = h.index;
            return true;
        }
    return false;
}

namespace {

// the title line: a big title at the left, a pill (or a dim note) at the right; returns the height it took
int title_line(Canvas *c, const Scale &u, int x, int right, int y, const std::string &title, const std::string &pill, bool pill_box) {
    Text &t = text();
    const int px = u(24);
    if (c) {
        t.draw(*c, x, y, title, px, true, kTitle);
        if (!pill.empty()) {
            const int ppx = u(12), pw = t.width(pill, ppx, true), mid = y + t.line_height(px) / 2;
            if (pill_box) {
                const int w = pw + u(20), h = u(24);
                c->round_rect(static_cast<float>(right - w), static_cast<float>(mid - h / 2), static_cast<float>(w), static_cast<float>(h), h * 0.5f, kAccentSoft);
                t.draw(*c, right - w + (w - pw) / 2, mid - t.line_height(ppx) / 2, pill, ppx, true, kAccent);
            } else {
                t.draw(*c, right - pw, mid - t.line_height(ppx) / 2, pill, ppx, true, kDim);
            }
        }
    }
    return t.line_height(px) + u(10);
}

void divider(Canvas *c, const Scale &u, int x, int w, int y) {
    if (c) c->fill(x, y, w, std::max(1, u(1)), kDivider);
}

// the width the footer's pairs take
int hints_width(const Scale &u, const std::vector<std::pair<std::string, std::string>> &pairs) {
    Text &t = text();
    const int px = u(13);
    int w = 0;
    for (const auto &[key, what] : pairs) w += (is_face(key) ? face_width(u) : t.width(key, px, true) + u(14)) + u(8) + t.width(what, px, false) + u(22);
    return w - u(22);
}

// the footer: a key in a box, then what it does, for each pair
void hints(Canvas *c, const Scale &u, int x, int y, const std::vector<std::pair<std::string, std::string>> &pairs) {
    if (!c) return;
    Text &t = text();
    const int px = u(13), mid = y + u(13);
    for (const auto &[key, what] : pairs) {
        const int kw = is_face(key) ? face_width(u) : t.width(key, px, true) + u(14);
        chip(*c, u, x + kw, mid, key);
        x += kw + u(8);
        t.draw(*c, x, mid - t.line_height(px) / 2, what, px, false, kDim);
        x += t.width(what, px, false) + u(22);
    }
}

std::string fit_width(const std::string &s, int px, bool bold, int max_w) {
    Text &t = text();
    if (t.width(s, px, bold) <= max_w) return s;
    std::string cut = s;
    while (!cut.empty() && t.width(cut + "\xE2\x80\xA6", px, bold) > max_w) cut.pop_back();
    while (!cut.empty() && (static_cast<unsigned char>(cut.back()) & 0xC0u) == 0x80u) cut.pop_back();  // not in the middle of a letter
    if (!cut.empty() && static_cast<unsigned char>(cut.back()) >= 0xC0u) cut.pop_back();
    return cut + "\xE2\x80\xA6";
}

}  // namespace

void Menu::draw_keys(int window_width, int window_height, const Values &values, Picture &out) {
    key_rows_ = static_cast<int>(values.key_rows.size());
    fit();
    const int n = key_rows_, shown = std::min(n, kVisibleRows);
    keys_shown_ = shown;
    const Scale u = scale_for(window_width, window_height);
    Text &t = text();
    const int margin = u(18), pad = u(26), row_h = u(36), label_px = u(16), label_w = u(330);   // labels say what the button does in the game
    const int inner_w = u(780);
    out.width = 2 * margin + inner_w;
    const int x0 = margin + pad - u(10), row_w = inner_w - 2 * (pad - u(10));
    const std::string where = n > shown ? std::to_string(top_ + 1) + "\xE2\x80\x93" + std::to_string(top_ + shown) + keymap::tr(" of ", " de ") + std::to_string(n) : "";
    const auto layout = [&](Canvas *c) {
        int y = margin + pad;
        y += title_line(c, u, margin + pad, out.width - margin - pad, y, keymap::tr("Change keys", "Mudar teclas"), where.empty() ? keymap::tr("PAUSED", "EM PAUSA") : where, where.empty());
        divider(c, u, margin + pad, inner_w - 2 * pad, y);
        y += u(10);
        const auto line = [&](int index, const std::string &left, const std::string &right, std::uint32_t left_color) {
            const bool lit = index == selected_;
            if (c) {
                if (lit) {
                    c->round_rect(static_cast<float>(x0), static_cast<float>(y), static_cast<float>(row_w), static_cast<float>(row_h), static_cast<float>(u(10)), kAccentSoft);
                    c->round_rect(static_cast<float>(x0 + u(4)), static_cast<float>(y + u(9)), static_cast<float>(u(3)), static_cast<float>(row_h - u(18)), static_cast<float>(u(2)), kAccent);
                }
                const int ty = y + (row_h - t.line_height(label_px)) / 2;
                t.draw(*c, x0 + u(18), ty, left, label_px, lit, lit && left_color == kText ? kTextLit : left_color);
                if (!right.empty()) {
                    const int rx = x0 + u(18) + label_w, max_w = x0 + row_w - u(16) - rx;
                    const std::string r = fit_width(right, label_px, false, max_w);
                    t.draw(*c, x0 + row_w - u(16) - t.width(r, label_px, false), ty, r, label_px, false, lit ? kValueLit : kValue);
                }
            }
            hits_.push_back({out.y + y, out.y + y + row_h, index});
            y += row_h;
        };
        hits_.clear();
        for (int r = 0; r < shown; ++r) {
            const int index = top_ + r;
            const Values::KeyRow &row = values.key_rows[index];
            if (index == selected_ && capturing_) line(index, keymap::tr("Press a key or mouse button\xE2\x80\xA6  (Esc cancels)", "Carrega numa tecla ou bot\xC3\xA3o do rato\xE2\x80\xA6  (Esc cancela)"), "", kAccent);
            else line(index, row.label, row.keys, kText);
        }
        y += u(8);
        divider(c, u, margin + pad, inner_w - 2 * pad, y);
        y += u(8);
        line(n, defaults_armed_ ? keymap::tr("Press again to restore the default keys", "Carrega outra vez para repor as teclas predefinidas")
                                : keymap::tr("Restore the default keys", "Repor as teclas predefinidas"), "", defaults_armed_ ? kAccent : kText);
        line(n + 1, keymap::tr("Back", "Voltar"), "", kText);
        y += u(8);
        divider(c, u, margin + pad, inner_w - 2 * pad, y);
        y += u(12);
        if (!values.key_note.empty()) {
            if (c) t.draw(*c, margin + pad, y, fit_width(values.key_note, u(14), true, inner_w - 2 * pad), u(14), true, kAccent);
            y += t.line_height(u(14)) + u(8);
        }
        g_hint_xbox = values.icons_now == 1;
        hints(c, u, margin + pad, y, {{values.pad ? "@2" : "Enter", keymap::tr("Change a key", "Mudar uma tecla")}, {values.pad ? "@1" : "Esc", keymap::tr("Back", "Voltar")}});
        y += u(30);
        if (c) t.draw(*c, margin + pad, y, keymap::tr("F1, F2, F3, F5, F8, F9 and F11 belong to the program and cannot be used", "F1, F2, F3, F5, F8, F9 e F11 pertencem ao programa e n\xC3\xA3o podem ser usadas"), u(13), false, kCaption);
        y += t.line_height(u(13)) + pad + margin;
        return y;
    };
    out.x = 0;
    out.y = 0;
    out.height = layout(nullptr);
    out.x = std::max(0, (window_width - out.width) / 2);
    out.y = std::max(0, (window_height - out.height) / 2);
    out.rgba.assign(static_cast<std::size_t>(out.width) * out.height, 0u);
    Canvas canvas{out};
    frame(canvas, u, out.width, out.height);
    layout(&canvas);
    entry_x_ = out.x + x0;
    entry_w_ = row_w;
    entry_h_ = row_h;
}

// The Game options page: the game's own options (the ones its launcher shows too: assets/options.txt), each with its switch; they take
// effect at once and are written to keys.ini, where the launchers read them.
void Menu::draw_options(int window_width, int window_height, const Values &values, Picture &out) {
    option_rows_ = static_cast<int>(values.option_rows.size());
    const int n = option_rows_;
    const Scale u = scale_for(window_width, window_height);
    Text &t = text();
    const int margin = u(18), pad = u(26), row_h = u(40), label_px = u(17);
    const int inner_w = u(780);
    out.width = 2 * margin + inner_w;
    const int x0 = margin + pad - u(10), row_w = inner_w - 2 * (pad - u(10));
    const auto layout = [&](Canvas *c) {
        int y = margin + pad;
        y += title_line(c, u, margin + pad, out.width - margin - pad, y, keymap::tr("Game options", "Op\xC3\xA7\xC3\xB5" "es do jogo"), keymap::tr("PAUSED", "EM PAUSA"), true);
        divider(c, u, margin + pad, inner_w - 2 * pad, y);
        y += u(10);
        hits_.clear();
        const auto line = [&](int index, const std::string &label, int on, bool casual) {   // on: -1 no switch
            const bool lit = index == selected_;
            if (c) {
                if (lit) {
                    c->round_rect(static_cast<float>(x0), static_cast<float>(y), static_cast<float>(row_w), static_cast<float>(row_h), static_cast<float>(u(10)), kAccentSoft);
                    c->round_rect(static_cast<float>(x0 + u(4)), static_cast<float>(y + u(10)), static_cast<float>(u(3)), static_cast<float>(row_h - u(20)), static_cast<float>(u(2)), kAccent);
                }
                const int mid = y + row_h / 2;
                const int right = x0 + row_w - u(14);
                // the warning next to an option that makes the achievements casual (the user's request, 19/12)
                const std::string warn = casual ? keymap::tr("Achievements: casual", "Conquistas: casuais") : std::string();
                const int warn_px = u(13), warn_w = warn.empty() ? 0 : t.width(warn, warn_px, true) + u(16);
                const std::string l = fit_width(label, label_px, lit, right - u(60) - warn_w - (x0 + u(18)));
                t.draw(*c, x0 + u(18), mid - t.line_height(label_px) / 2, l, label_px, lit, lit ? kTextLit : kText);
                if (on >= 0) toggle(*c, u, right, mid, on == 1);
                if (!warn.empty()) t.draw(*c, right - u(42) - u(14) - warn_w + u(16), mid - t.line_height(warn_px) / 2, warn, warn_px, true, kWarn);
            }
            hits_.push_back({out.y + y, out.y + y + row_h, index});
            y += row_h;
        };
        if (n == 0 && c) {
            t.draw(*c, x0 + u(18), y + u(8), keymap::tr("This game has no options of its own.", "Este jogo n\xC3\xA3o tem op\xC3\xA7\xC3\xB5" "es pr\xC3\xB3prias."), u(15), false, kDim);
        }
        if (n == 0) y += row_h;
        for (int i = 0; i < n; ++i) line(i, values.option_rows[i].label, values.option_rows[i].on ? 1 : 0, values.option_rows[i].casual);
        y += u(8);
        divider(c, u, margin + pad, inner_w - 2 * pad, y);
        y += u(8);
        line(n, keymap::tr("Back", "Voltar"), -1, false);
        y += u(8);
        divider(c, u, margin + pad, inner_w - 2 * pad, y);
        y += u(12);
        const std::string note = !values.option_note.empty() ? values.option_note
                                 : selected_ < n ? values.option_rows[selected_].note : std::string();
        if (!note.empty()) {
            if (c) t.draw(*c, margin + pad, y, fit_width(note, u(14), true, inner_w - 2 * pad), u(14), true, !values.option_note.empty() ? kAccent : kDim);
            y += t.line_height(u(14)) + u(8);
        }
        g_hint_xbox = values.icons_now == 1;
        hints(c, u, margin + pad, y, {{values.pad ? "@2" : "Enter", keymap::tr("Switch", "Ligar / desligar")}, {values.pad ? "@1" : "Esc", keymap::tr("Back", "Voltar")}});
        y += u(26) + pad + margin;
        return y;
    };
    out.x = 0;
    out.y = 0;
    out.height = layout(nullptr);
    out.x = std::max(0, (window_width - out.width) / 2);
    out.y = std::max(0, (window_height - out.height) / 2);
    out.rgba.assign(static_cast<std::size_t>(out.width) * out.height, 0u);
    Canvas canvas{out};
    frame(canvas, u, out.width, out.height);
    layout(&canvas);
    entry_x_ = out.x + x0;
    entry_w_ = row_w;
    entry_h_ = row_h;
}

void Menu::draw(int window_width, int window_height, const Values &values, Picture &out) {
    // a page never taller than the window (the main page had 18 lines and was 1466 pixels high on a 1440-line screen): drawn once, and
    // again smaller when it does not fit
    if (!g_fit_pass) {
        g_fit_pass = true;
        g_fit = 1.0f;
        draw(window_width, window_height, values, out);
        const float room = window_height * 0.96f;
        if (out.height > room && out.height > 0) {
            g_fit = std::max(0.4f, room / static_cast<float>(out.height));
            draw(window_width, window_height, values, out);
        }
        g_fit = 1.0f;
        g_fit_pass = false;
        return;
    }
    if (page_ == Page::keys) {
        draw_keys(window_width, window_height, values, out);
        return;
    }
    if (page_ == Page::options) {
        draw_options(window_width, window_height, values, out);
        return;
    }
    const Scale u = scale_for(window_width, window_height);
    Text &t = text();
    const int margin = u(18), pad = u(26), row_h = u(40), label_px = u(17), value_px = u(16), caption_px = u(12);
    // the widest label and value decide the width (at least 620 units)
    int label_w = 0, value_w = 0;
    const int page = page_ == Page::picture ? 1 : page_ == Page::controls ? 2 : 0;
    const std::vector<Entry> &list = entries_of(page);
    for (int pg = 0; pg < 3; ++pg)   // over all three pages, so that the panel keeps its width from page to page
        for (const Entry &e : entries_of(pg)) {
        label_w = std::max(label_w, t.width(label_of(e.cmd), label_px, true));
        value_w = std::max(value_w, t.width(value_of(e.cmd, values), value_px, true) + (e.cmd == Command::volume ? u(162) : e.cmd == Command::icons ? u(122) : 0));
    }
    label_w = std::max(label_w, t.width(keymap::tr("Press again to reset all settings", "Carrega outra vez para repor tudo"), label_px, true));
    const int chevrons = t.width(kLeft, value_px, false) + t.width(kRight, value_px, false) + u(24);
    g_hint_xbox = values.icons_now == 1;
    const std::vector<std::pair<std::string, std::string>> keys_footer = {{"Enter", keymap::tr("Select", "Escolher")}, {"\xE2\x86\x90 \xE2\x86\x92", keymap::tr("Change", "Mudar")},
                                                                          {"Esc", keymap::tr("Back", "Voltar")}, {"F1", keymap::tr("Resume", "Continuar")},
                                                                          {"Tab", keymap::tr("Language (L1 / R1)", "Idioma (L1 / R1)")}};
    const std::vector<std::pair<std::string, std::string>> pad_footer = {{"@2", keymap::tr("Select", "Escolher")}, {"\xE2\x86\x90 \xE2\x86\x92", keymap::tr("Change", "Mudar")},
                                                                         {"@1", keymap::tr("Back", "Voltar")}, {"L3 + R3", keymap::tr("Resume", "Continuar")},
                                                                         {g_hint_xbox ? "LB / RB" : "L1 / R1", keymap::tr("Language", "Idioma")}};
    const auto &footer = values.pad ? pad_footer : keys_footer;
    // (both footers count, so the panel keeps its width when the hints change from the keys to the buttons)
    const int inner_w = std::max({u(620), 2 * pad + u(16) + label_w + u(40) + value_w + chevrons + u(70), 2 * pad + hints_width(u, keys_footer), 2 * pad + hints_width(u, pad_footer)});
    out.width = 2 * margin + inner_w;
    const int x0 = margin + pad - u(10), row_w = inner_w - 2 * (pad - u(10));
    const auto layout = [&](Canvas *c) {
        int y = margin + pad;
        // the flags at the right of the title (English, Portuguese, French, Spanish, German, Italian), the PAUSED pill before them
        const int fw = u(26), fh = u(17), fgap = u(8), title_mid = y + t.line_height(u(24)) / 2;
        const int fx_en = out.width - margin - pad - keymap::kLanguageCount * fw - (keymap::kLanguageCount - 1) * fgap;
        if (page == 0) {   // the flags only on the main page
            for (int l = 0; l < keymap::kLanguageCount; ++l) {
                const int fx = fx_en + l * (fw + fgap);
                if (c) draw_flag(*c, u, l, fx, title_mid - fh / 2, fw, fh, keymap::language() == l, flag_hover_ == l);
                flag_x_[l] = out.x + fx;
            }
            flag_y_ = out.y + title_mid - fh / 2;
            flag_w_ = fw;
            flag_h_ = fh;
        } else {
            flag_w_ = 0;
        }
        const std::string title = page == 1 ? keymap::tr("Picture", "Imagem") : page == 2 ? keymap::tr("Controls", "Controlos") : keymap::tr("Quick menu", "Menu r\xC3\xA1pido");
        y += title_line(c, u, margin + pad, page == 0 ? fx_en - u(18) : out.width - margin - pad, y, title, keymap::tr("PAUSED", "EM PAUSA"), true);
        divider(c, u, margin + pad, inner_w - 2 * pad, y);
        y += u(6);
        hits_.clear();
        int load_bottom = -1;  // where the Quick load line ends (its picture goes under it while it is highlighted)
        for (int i = 0; i < static_cast<int>(list.size()); ++i) {
            const Command cmd = list[static_cast<std::size_t>(i)].cmd;
            if (list[static_cast<std::size_t>(i)].group_en[0]) {
                y += u(i == 0 ? 6 : 12);
                if (c) t.draw(*c, x0 + u(18), y, keymap::tr(list[static_cast<std::size_t>(i)].group_en, list[static_cast<std::size_t>(i)].group_pt), caption_px, true, kCaption);
                y += t.line_height(caption_px) + u(4);
            }
            if (cmd == Command::defaults || cmd == Command::back_page) {
                y += u(10);
                divider(c, u, margin + pad, inner_w - 2 * pad, y);
                y += u(10);
            }
            const bool lit = i == selected_;
            if (c) {
                if (lit) {
                    c->round_rect(static_cast<float>(x0), static_cast<float>(y), static_cast<float>(row_w), static_cast<float>(row_h), static_cast<float>(u(10)), kAccentSoft);
                    c->round_rect(static_cast<float>(x0 + u(4)), static_cast<float>(y + u(10)), static_cast<float>(u(3)), static_cast<float>(row_h - u(20)), static_cast<float>(u(2)), kAccent);
                }
                std::string label = label_of(cmd);
                std::uint32_t color = lit ? kTextLit : kText;
                if (cmd == Command::quit && quit_armed_) label = keymap::tr("Press again to quit", "Carrega outra vez para sair"), color = kDanger;
                if (cmd == Command::quit && lit && !quit_armed_) color = kDanger;
                if (cmd == Command::defaults && reset_armed_) label = keymap::tr("Press again to reset all settings", "Carrega outra vez para repor tudo"), color = kAccent;
                if (cmd == Command::restart && restart_armed_)
                    label = keymap::tr("Press again to restart (what is not saved is lost)", "Carrega outra vez para recome\xC3\xA7" "ar (perde-se o que n\xC3\xA3" "o foi gravado)"), color = kDanger;
                const int mid = y + row_h / 2;
                t.draw(*c, x0 + u(18), mid - t.line_height(label_px) / 2, label, label_px, lit, color);
                // the key boxes have their own column at the right; values and switches line up before it
                std::string key = list[static_cast<std::size_t>(i)].key;
                if (values.pad) {   // with a controller: its own shortcuts (L3 + R3 the menu, L3 the game speed); the keyboard's others go
                    key = cmd == Command::resume ? "L3 + R3" : cmd == Command::speed ? "L3" : "";
                }
                if (!key.empty()) chip(*c, u, x0 + row_w - u(14), mid, key);
                int right = x0 + row_w - u(14) - u(46) - u(14);
                if (cmd == Command::fullscreen || cmd == Command::fps || cmd == Command::vram || cmd == Command::detail) {
                    toggle(*c, u, right, mid, cmd == Command::fps ? values.show_fps : cmd == Command::vram ? values.show_vram : cmd == Command::detail ? values.detail : values.fullscreen);
                } else if (cmd == Command::game_options || cmd == Command::picture_page || cmd == Command::controls_page) {
                    const int rw = t.width(kRight, value_px, true);   // opens a page
                    t.draw(*c, right - rw, mid - t.line_height(value_px) / 2, kRight, value_px, true, lit ? kAccent : kDim);
                } else if (const std::string value = value_of(cmd, values); !value.empty()) {
                    const std::uint32_t arrow = lit ? kAccent : kDim, text_color = lit ? kValueLit : kValue;
                    const int rw = t.width(kRight, value_px, false);
                    t.draw(*c, right - rw, mid - t.line_height(value_px) / 2, kRight, value_px, false, arrow);
                    right -= rw + u(12);
                    const int vw = t.width(value, value_px, lit);
                    t.draw(*c, right - vw, mid - t.line_height(value_px) / 2, value, value_px, lit, text_color);
                    right -= vw + u(12);
                    if (cmd == Command::volume) {  // a bar of the volume between the arrows, before the percent
                        const int bw = u(150), bh = u(6);
                        const float fill = std::clamp(values.volume, 0, 100) / 100.0f;
                        right -= bw;
                        c->round_rect(static_cast<float>(right), static_cast<float>(mid - bh / 2), static_cast<float>(bw), static_cast<float>(bh), bh * 0.5f, kTrack);
                        if (fill > 0.0f)
                            c->round_rect(static_cast<float>(right), static_cast<float>(mid - bh / 2), std::max(static_cast<float>(bh), bw * fill), static_cast<float>(bh), bh * 0.5f, lit ? kAccent : kValue);
                        right -= u(12);
                    }
                    if (cmd == Command::icons) right = pad_glyphs(*c, u, right, mid, values.icons_now == 1, lit) - u(12);  // the drawings of the buttons
                    const int lw = t.width(kLeft, value_px, false);
                    t.draw(*c, right - lw, mid - t.line_height(value_px) / 2, kLeft, value_px, false, arrow);
                }
            }
            hits_.push_back({out.y + y, out.y + y + row_h, i});
            if (cmd == Command::load) load_bottom = y + row_h;
            y += row_h;
        }
        // the chosen quick save's picture, over the lines under Quick load while that line is highlighted (they are not in use then)
        if (c && load_bottom >= 0 && list[static_cast<std::size_t>(selected_)].cmd == Command::load && !values.load_thumb.empty() && values.load_thumb_w > 0 && values.load_thumb_h > 0 &&
            values.load_thumb.size() >= static_cast<std::size_t>(values.load_thumb_w) * values.load_thumb_h) {
            const int tw = u(256), th = tw * 3 / 4, border = u(4);
            const int tx = x0 + row_w - u(14) - tw, ty = load_bottom + u(8);
            c->shadow(static_cast<float>(tx - border), static_cast<float>(ty - border + u(3)), static_cast<float>(tw + 2 * border), static_cast<float>(th + 2 * border), static_cast<float>(u(8)), static_cast<float>(u(12)), kShadow);
            c->round_rect(static_cast<float>(tx - border), static_cast<float>(ty - border), static_cast<float>(tw + 2 * border), static_cast<float>(th + 2 * border), static_cast<float>(u(8)), kPanel);
            for (int j = 0; j < th; ++j)
                for (int i = 0; i < tw; ++i) {
                    const int sx = i * values.load_thumb_w / tw, sy = j * values.load_thumb_h / th;
                    c->blend(tx + i, ty + j, values.load_thumb[static_cast<std::size_t>(sy) * values.load_thumb_w + sx] | 0xFF000000u, 1.0f);
                }
            c->outline(static_cast<float>(tx - border), static_cast<float>(ty - border), static_cast<float>(tw + 2 * border), static_cast<float>(th + 2 * border), static_cast<float>(u(8)), std::max(1.0f, u.k), kAccent);
        }
        y += u(10);
        divider(c, u, margin + pad, inner_w - 2 * pad, y);
        y += u(14);
        hints(c, u, margin + pad, y, footer);
        y += u(26) + pad + margin;
        return y;
    };
    out.x = 0;
    out.y = 0;
    out.height = layout(nullptr);
    out.x = std::max(0, (window_width - out.width) / 2);
    out.y = std::max(0, (window_height - out.height) / 2);
    out.rgba.assign(static_cast<std::size_t>(out.width) * out.height, 0u);
    Canvas canvas{out};
    frame(canvas, u, out.width, out.height);
    layout(&canvas);
    entry_x_ = out.x + x0;
    entry_w_ = row_w;
    entry_h_ = row_h;
}

void Menu::draw_badge(int window_width, int window_height, const std::string &badge, Picture &out) {
    const Scale u = scale_for(window_width, window_height);
    Text &t = text();
    const int px = u(44), edge = std::max(2, u(4)), tw = t.width(badge, px, true), th = t.line_height(px);
    const int margin = u(24);
    out.width = std::min(window_width, tw + px / 2 + 2 * edge + 4);
    out.height = std::min(window_height, th + 2 * edge + 4);
    out.x = std::max(0, margin - edge);
    out.y = std::max(0, window_height - margin - out.height);
    out.rgba.assign(static_cast<std::size_t>(out.width) * out.height, 0u);
    Canvas c{out};
    const std::uint32_t dark = rgba(20, 16, 6, 255), yellow = rgba(255, 214, 0, 255);
    for (int dy = -edge; dy <= edge; ++dy)   // the outline: the text in dark, moved around a circle of the outline's width
        for (int dx = -edge; dx <= edge; ++dx)
            if (dx * dx + dy * dy <= edge * edge && (dx || dy)) t.draw(c, edge + 2 + dx, edge + 2 + dy, badge, px, true, dark);
    t.draw(c, edge + 2, edge + 2, badge, px, true, yellow);
}

void Menu::draw_skip(int window_width, int window_height, bool xbox, bool again, const std::string &key, Picture &out) {
    const Scale u = scale_for(window_width, window_height);
    Text &t = text();
    const std::string before = keymap::tr("Press", "Prima"), after = again ? keymap::tr("again to skip", "outra vez para saltar") : keymap::tr("to skip", "para saltar");
    const int px = u(21), d = u(32), gap = u(11), margin = u(14), pad = u(22), h = u(56);
    const int wb = t.width(before, px, true), wa = t.width(after, px, true);
    const int kpx = u(17), kw = key.empty() ? d : std::max(d, t.width(key, kpx, true) + u(18));   // a key: a chip with its name
    const int inner = wb + gap + kw + gap + wa;
    out.width = std::min(window_width, 2 * margin + 2 * pad + inner);
    out.height = std::min(window_height, 2 * margin + h);
    out.x = std::max(0, window_width - out.width - u(10));
    out.y = std::max(0, window_height - out.height - u(10));
    out.rgba.assign(static_cast<std::size_t>(out.width) * out.height, 0u);
    Canvas c{out};
    const float w = static_cast<float>(out.width - 2 * margin), hf = static_cast<float>(h);
    c.shadow(static_cast<float>(margin), static_cast<float>(margin + u(3)), w, hf, hf * 0.5f, static_cast<float>(u(12)), kShadow);
    c.round_rect(static_cast<float>(margin), static_cast<float>(margin), w, hf, hf * 0.5f, kPanel);
    c.outline(static_cast<float>(margin), static_cast<float>(margin), w, hf, hf * 0.5f, std::max(1.0f, u.k), kBorder);
    const int ty = margin + (h - t.line_height(px)) / 2;
    int x = margin + pad;
    t.draw(c, x, ty, before, px, true, kTitle);
    x += wb + gap;
    const int y = margin + (h - d) / 2;
    if (!key.empty()) {   // the key's name in a rounded chip
        c.round_rect(static_cast<float>(x), static_cast<float>(y), static_cast<float>(kw), static_cast<float>(d), d * 0.25f, rgba(24, 26, 31, 255));
        c.outline(static_cast<float>(x), static_cast<float>(y), static_cast<float>(kw), static_cast<float>(d), d * 0.25f, std::max(1.0f, u.k), rgba(150, 156, 168, 255));
        t.draw(c, x + (kw - t.width(key, kpx, true)) / 2, y + (d - t.line_height(kpx)) / 2, key, kpx, true, kTitle);
    } else {
        c.round_rect(static_cast<float>(x), static_cast<float>(y), static_cast<float>(d), static_cast<float>(d), d * 0.5f, rgba(24, 26, 31, 255));
        c.outline(static_cast<float>(x), static_cast<float>(y), static_cast<float>(d), static_cast<float>(d), d * 0.5f, std::max(1.0f, u.k), rgba(150, 156, 168, 255));
        const float cx = x + d * 0.5f, cy = y + d * 0.5f;
        const std::uint32_t col = pad_glyph_colour(xbox, 0);
        for (int j = y; j < y + d; ++j)
            for (int i = x; i < x + d; ++i) {
                const float dist = pad_glyph_distance(xbox, 0, i + 0.5f - cx, j + 0.5f - cy, static_cast<float>(d));
                const float cover = std::clamp(0.5f - dist, 0.0f, 1.0f);
                if (cover > 0.0f) c.blend(i, j, col, cover);
            }
    }
    x += kw + gap;
    t.draw(c, x, ty, after, px, true, kTitle);
}

void Menu::draw_status(int window_width, int window_height, const std::string &status, Picture &out) {
    const Scale u = scale_for(window_width, window_height);
    Text &t = text();
    const int px = u(18), edge = std::max(1, u(2)), tw = t.width(status, px, false), th = t.line_height(px);
    const int margin = u(18);
    out.width = std::min(window_width, tw + 2 * edge + 4);
    out.height = std::min(window_height, th + 2 * edge + 4);
    out.x = std::max(0, window_width - margin - out.width);
    out.y = std::max(0, window_height - margin - out.height);
    out.rgba.assign(static_cast<std::size_t>(out.width) * out.height, 0u);
    Canvas c{out};
    const std::uint32_t dark = rgba(10, 10, 14, 220), light = rgba(235, 235, 240, 230);
    for (int dy = -edge; dy <= edge; ++dy)
        for (int dx = -edge; dx <= edge; ++dx)
            if (dx * dx + dy * dy <= edge * edge && (dx || dy)) t.draw(c, edge + 2 + dx, edge + 2 + dy, status, px, false, dark);
    t.draw(c, edge + 2, edge + 2, status, px, false, light);
}

void Menu::draw_line(int window_width, int window_height, int x, int y, const std::string &line, Picture &out) {
    const Scale u = scale_for(window_width, window_height);
    Text &t = text();
    const int px = u(15), edge = std::max(1, u(2)), tw = t.width(line, px, false), th = t.line_height(px);
    out.x = std::clamp(x, 0, std::max(0, window_width - 1));
    out.y = std::clamp(y, 0, std::max(0, window_height - 1));
    out.width = std::max(1, std::min(window_width - out.x, tw + 2 * edge + 4));
    out.height = std::max(1, std::min(window_height - out.y, th + 2 * edge + 4));
    out.rgba.assign(static_cast<std::size_t>(out.width) * out.height, 0u);
    Canvas c{out};
    const std::uint32_t dark = rgba(10, 10, 14, 220), light = rgba(235, 235, 240, 230);
    for (int dy = -edge; dy <= edge; ++dy)
        for (int dx = -edge; dx <= edge; ++dx)
            if (dx * dx + dy * dy <= edge * edge && (dx || dy)) t.draw(c, edge + 2 + dx, edge + 2 + dy, line, px, false, dark);
    t.draw(c, edge + 2, edge + 2, line, px, false, light);
}

void Menu::draw_note(int window_width, int window_height, const std::string &note, Picture &out) {
    const Scale u = scale_for(window_width, window_height);
    Text &t = text();
    const int margin = u(14), px = u(17), tw = t.width(note, px, true);
    out.width = std::min(window_width, 2 * margin + tw + u(48));
    out.height = 2 * margin + u(46);
    out.x = std::max(0, (window_width - out.width) / 2);
    out.y = std::max(0, window_height / 20);
    out.rgba.assign(static_cast<std::size_t>(out.width) * out.height, 0u);
    Canvas c{out};
    const float w = static_cast<float>(out.width - 2 * margin), h = static_cast<float>(u(46));
    c.shadow(static_cast<float>(margin), static_cast<float>(margin + u(3)), w, h, h * 0.5f, static_cast<float>(u(12)), kShadow);
    c.round_rect(static_cast<float>(margin), static_cast<float>(margin), w, h, h * 0.5f, kPanel);
    c.outline(static_cast<float>(margin), static_cast<float>(margin), w, h, h * 0.5f, std::max(1.0f, u.k), kBorder);
    c.round_rect(static_cast<float>(margin + u(18)), static_cast<float>(margin) + h * 0.5f - u(4), static_cast<float>(u(8)), static_cast<float>(u(8)), static_cast<float>(u(4)), kAccent);
    t.draw(c, margin + u(34), margin + (u(46) - t.line_height(px)) / 2, note, px, true, kTitle);
}

}  // namespace quickmenu
