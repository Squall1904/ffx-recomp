// The disc has two models of each main character: a simple one for walking and battles, and a detailed one for close-ups. The game goes on with the simple one: it loads it, moves it and asks it where things are.
// Only when it draws, it is handed a second figure with the detailed model, which stands as the simple one does. That second figure is in memory of its own above the console's 32 MB (kFarSize, memory.hpp), so
// the game has as much room as ever, and nothing of it is in a saved state. The game's own routines build it and draw it.
//
// How it stands: the detailed file has a table that says which of its bones each bone of the simple one is. Those stand where the simple one's do. The others (fingers, face) keep their place under the bone
// they belong to, and then the fingers bend as the simple hand's do.
//
// Its cloth (sleeves, skirts, hair) is moved by the game's own routine, as the simple one's is.
//
// How it talks: the game says of each figure whether it talks (Ch_MouthSetAutoTalk), line by line, and then wags the simple one's jaw at random. The close-up scenes on the disc have the detailed one's mouth in
// long talks, all its bones moved by hand: pieces of those are read and played on the mouth alone while the figure talks. With a voice, each picture takes the one of the next few mouths of the piece that is as
// open as the voice is loud; without one (a line that is only written), the piece goes on at its own pace.
//
// How it looks: the simple figure's face is one picture, and the game puts other pictures of the eyes and brows on it (a blink, a frown, eyes wide open). Which one it shows now says how the detailed one
// looks: the same face, or a part of the way to it, as a close-up scene on the disc has it. Tidus has 23 such pictures, the others fewer, some with the mouth in them (a smile); Auron and Kimahri only blink.
//
// PS2_DETAILED=1 (or a list of figures; 0: off). Host flag 4 switches it while playing (the quick menu's Game options); PS2_DETAILED_LOG=1: what was built, who talks. PS2_MOUTH_LOG=1: the mouth at each picture. PS2_MODEL_LOOK=<picture>: tests, always that one.
#include "models.hpp"

#include "iop/spu2.hpp"
#include "ps2/cpu.hpp"
#include "ps2/disc.hpp"
#include "ps2/fpu.hpp"
#include "ps2/memory.hpp"
#include "ps2/system.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cfenv>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace ps2::models {
namespace {
constexpr std::uint32_t kCloth = 0x0010CC48, kPosed = 0x0010CC50, kDrawn = 0x0010CF38;   // in the routine that draws the figures: the cloth of each one is about to move (s0); each one's skin was just moved (s0); each one is about to be drawn (s0)
constexpr std::uint32_t kMapFile = 0x00100FF0, kInitBones = 0x001008D8, kTextures = 0x001177C0, kImageBase = 0x0010D380, kClutBase = 0x0010D3A8, kClothStep = 0x00114BA0, kClothReset = 0x00114738, kInitHeap = 0x0011BD90;
constexpr std::uint32_t kHeap = 0x00580448, kHeapSize = 24;
constexpr std::uint32_t kList = 280, kDetailed = 11773, kStep = 5;   // the sector of the list of files; the first detailed model in it (Tidus to Seymour, then Yuna and Seymour as they are dressed for the wedding), and from one to the next
constexpr int kFigures = 10;

constexpr std::uint32_t kRecord = 0x840, kRoom = kFarSize / 16, kStack = 0x8000;
constexpr std::uint32_t kPictures = 0x0078D398, kAnimated = 0x708, kSlot = 0x70C;   // the slots of the figures' changing pictures; of a record: the list of its pictures, its slot
constexpr std::uint32_t kClothTimes = 0x81C, kClothFlags = 0x828, kTalks = 0x4E0, kFlags = 0x1A0, kParts = 0x1C8, kHeader = 0x1CC, kParamAt = 0x1D0, kBones = 0x320, kBone = 0x140, kMatrix = 0x90, kRotation = 0xF0, kPlace = 0x100;
struct Span { std::uint32_t at, size; };
constexpr Span kOwn[] = {{kParts, 12}, {kBones, 8}, {0x6E8, 0x28}, {0x754, 4}, {0x764, 4}};   // what the second figure has of its own; the rest is the first one's
constexpr std::uint64_t kHasCloth = 1ull << 21, kClothNew = 1ull << 23, kNormals = 1, kNormalsOnce = 1ull << 3 | 1ull << 4;

template <class T> T rd(std::uint32_t a) {
    T v{};
    a &= 0x1FFFFFFFu;
    if (a + sizeof(T) <= kRamSize + kFarSize) std::memcpy(&v, g_ram + a, sizeof(T));
    return v;
}
template <class T> void wr(std::uint32_t a, T v) {
    a &= 0x1FFFFFFFu;
    if (a + sizeof(T) <= kRamSize + kFarSize) std::memcpy(g_ram + a, &v, sizeof(T));
}

// 3x3 and a place; the columns are the axes, as in the game's matrices
struct Turn {
    float m[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};   // [column][row]
    float p[3] = {0, 0, 0};
};
Turn operator*(const Turn &a, const Turn &b) {
    Turn r;
    for (int k = 0; k < 3; ++k)
        for (int i = 0; i < 3; ++i) r.m[k][i] = a.m[0][i] * b.m[k][0] + a.m[1][i] * b.m[k][1] + a.m[2][i] * b.m[k][2];
    for (int i = 0; i < 3; ++i) r.p[i] = a.m[0][i] * b.p[0] + a.m[1][i] * b.p[1] + a.m[2][i] * b.p[2] + a.p[i];
    return r;
}
Turn about(int axis, float angle) {
    Turn r;
    const int a = (axis + 1) % 3, b = (axis + 2) % 3;
    r.m[a][a] = r.m[b][b] = std::cos(angle), r.m[a][b] = std::sin(angle), r.m[b][a] = -r.m[a][b];
    return r;
}
Turn only_turn(Turn t) { t.p[0] = t.p[1] = t.p[2] = 0; return t; }
Turn back(const Turn &t) {   // of a turn without a size: its opposite
    Turn r;
    for (int i = 0; i < 3; ++i)
        for (int k = 0; k < 3; ++k) r.m[i][k] = t.m[k][i];
    return r;
}
Turn even(Turn t) {   // each axis of length one
    for (auto &c : t.m) {
        const float l = std::sqrt(c[0] * c[0] + c[1] * c[1] + c[2] * c[2]);
        if (l > 1e-6f) for (float &v : c) v /= l;
    }
    return t;
}
Turn half(const Turn &t) {   // half way of a turn
    const float w = std::sqrt(std::max(0.0f, 1 + t.m[0][0] + t.m[1][1] + t.m[2][2])) / 2;
    if (w < 1e-3f) return t;
    float q[4] = {(t.m[1][2] - t.m[2][1]) / (4 * w), (t.m[2][0] - t.m[0][2]) / (4 * w), (t.m[0][1] - t.m[1][0]) / (4 * w), w + 1};
    const float l = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
    for (float &v : q) v /= l;
    const auto [x, y, z, s] = std::array<float, 4>{q[0], q[1], q[2], q[3]};
    Turn r;
    r.m[0][0] = 1 - 2 * (y * y + z * z), r.m[0][1] = 2 * (x * y + z * s), r.m[0][2] = 2 * (x * z - y * s);
    r.m[1][0] = 2 * (x * y - z * s), r.m[1][1] = 1 - 2 * (x * x + z * z), r.m[1][2] = 2 * (y * z + x * s);
    r.m[2][0] = 2 * (x * z + y * s), r.m[2][1] = 2 * (y * z - x * s), r.m[2][2] = 1 - 2 * (x * x + y * y);
    return r;
}
Turn matrix(std::uint32_t a) {
    Turn r;
    for (std::uint32_t k = 0; k < 3; ++k)
        for (std::uint32_t i = 0; i < 3; ++i) r.m[k][i] = rd<float>(a + k * 16 + i * 4);
    for (std::uint32_t i = 0; i < 3; ++i) r.p[i] = rd<float>(a + 48 + i * 4);
    return r;
}
void set_matrix(std::uint32_t a, const Turn &t) {
    for (std::uint32_t k = 0; k < 3; ++k) {
        for (std::uint32_t i = 0; i < 3; ++i) wr(a + k * 16 + i * 4, t.m[k][i]);
        wr(a + k * 16 + 12, 0.0f);
    }
    for (std::uint32_t i = 0; i < 3; ++i) wr(a + 48 + i * 4, t.p[i]);
    wr(a + 60, 1.0f);
}

// A finger of the detailed hand: its five bones (the first inside the hand), and the two of the simple hand it bends with (the thumb has one)
struct Finger { std::uint16_t hand, first, near, far; };
// A piece of a talk in a close-up: the file, where the movement is in it, its first picture (30 a second) and how many. Only pieces whose open mouths are mostly wide, as in most scenes: some are nearly all round
struct Talk { std::uint32_t file, at, first, count; };
// A look: one picture of a movement in a close-up. What the simple figure's picture stands for: a look (-1: none) and how much of it; `lids`: it is of the eye alone, the brows stay
struct Look { std::uint32_t file, at, picture; };
struct Shown { std::int8_t look; float much; bool lids; };
struct Face {
    std::vector<std::uint16_t> bones;                // of the mouth
    std::uint16_t jaw, lower, upper;                 // those that say how far it is open
    std::vector<Talk> talks;
    std::vector<std::uint16_t> around;               // the bones of brows, lids and cheeks
    std::uint16_t first_lid, last_lid;
    std::vector<Look> looks;
    std::vector<Shown> shown;                        // for each picture of the simple figure's
    bool mouths;                                     // the pictures have the mouth too (a smile)
    std::uint16_t whose = 0;                         // the same face on another model: the movements are for that one, of so many bones, and there the bones above are these
    std::vector<std::uint16_t> bones_there{}, around_there{};
    const std::vector<std::uint16_t> &read_bones() const { return whose ? bones_there : bones; }
    const std::vector<std::uint16_t> &read_around() const { return whose ? around_there : around; }
};
struct Kind {
    std::uint16_t bones, simple;   // of the detailed model, of the simple one
    std::vector<Finger> fingers;
    Face face;
    std::uint16_t id = 0;          // the game's number of the figure
};
const Kind *kind(int figure) {
    static const Kind tidus{217, 136, {{17, 23, 18, 19}, {17, 33, 18, 19}, {17, 28, 20, 21}, {17, 38, 20, 21}, {17, 43, 22, 0}, {63, 79, 44, 45}, {63, 69, 44, 45}, {63, 84, 46, 47}, {63, 74, 46, 47}, {63, 89, 48, 0}}, {{104, 105, 106, 107, 108, 109, 110, 111, 112, 113, 114, 115}, 104, 105, 113, {{4598, 361048, 20, 200}, {4021, 445816, 0, 179}, {2581, 565832, 1300, 200}},
        {116, 117, 118, 119, 120, 121, 122, 123, 124, 125, 126, 127, 128, 129, 130, 131, 132}, 129, 132,
        // shut, in pain, shut with the brows up, angry, wide open, brows up
        {{5551, 476368, 18}, {4598, 361048, 153}, {2581, 565832, 1026}, {2960, 24, 1089}, {7621, 122232, 1146}, {1699, 727656, 525}},
        {{-1, 0, true}, {0, 1, true},
         {3, 0.3f, false}, {1, 0.4f, false}, {1, 0.8f, false}, {1, 1, false},
         {5, 0.3f, false}, {5, 0.6f, false}, {5, 0.9f, false},
         {3, 0.3f, false}, {3, 0.55f, false}, {3, 0.8f, false}, {3, 1, false},
         {2, 0.15f, false}, {2, 0.4f, false}, {2, 0.75f, false}, {2, 1, false},
         {4, 0.35f, false}, {4, 0.7f, false}, {4, 1, false},
         {3, 0.35f, false}, {3, 0.7f, false}, {3, 1, false}}, false}};
    static const Kind yuna{225, 142, {{17, 28, 18, 19}, {17, 33, 18, 19}, {17, 23, 20, 21}, {17, 38, 20, 21}, {17, 43, 22, 0}, {62, 78, 43, 44}, {62, 73, 43, 44}, {62, 83, 45, 46}, {62, 68, 45, 46}, {62, 88, 47, 0}},
        {{103, 104, 105, 106, 109, 110, 111, 112, 113, 114}, 103, 104, 112, {{4598, 510104, 200, 200}, {2263, 355024, 160, 200}, {2581, 1608552, 680, 200}},
        {115, 116, 117, 118, 119, 120, 121, 122, 123, 124, 125, 126, 127, 128, 129, 130, 131, 132, 133}, 128, 133,
        // mouths too: shut, angry, smiling, laughing, sad, wide open
        {{1628, 357616, 0}, {6435, 86424, 20}, {2582, 843240, 284}, {2941, 1834224, 1348}, {6436, 327712, 148}, {5551, 543832, 56}},
        {{-1, 0, true}, {0, 1, true}, {1, 0.8f, false}, {1, 0.8f, false}, {2, 0.5f, false}, {2, 0.5f, false}, {3, 1, false}, {3, 1, false}, {4, 0.9f, false}, {4, 0.9f, false}, {5, 1, false}, {5, 1, false}}, true}};
    static const Kind auron{243, 153, {{95, 122, 60, 61}, {95, 117, 60, 61}, {95, 112, 58, 59}, {95, 107, 58, 59}, {95, 127, 57, 0}, {168, 180, 108, 109}, {168, 185, 108, 109}, {168, 190, 106, 107}, {168, 195, 106, 107}, {168, 175, 105, 0}},
        {{49, 50, 51, 52, 53, 54, 55, 70, 71, 72, 73}, 49, 50, 71, {{2583, 744872, 160, 200}, {6308, 158888, 40, 200}, {5032, 208968, 40, 200}},
        {56, 57, 58, 59, 60, 61, 62, 63, 64, 65, 66, 67, 68, 69, 74, 75}, 67, 69,
        // shut
        {{2527, 661096, 12}},
        {{-1, 0, true}, {0, 1, true}}, false}};
    static const Kind kimahri{232, 156, {{64, 70, 33, 34}, {64, 75, 33, 34}, {64, 80, 31, 32}, {64, 85, 31, 32}, {64, 90, 29, 30}, {110, 121, 56, 57}, {110, 131, 56, 57}, {110, 126, 58, 59}, {110, 116, 58, 59}, {110, 136, 60, 61}},
        {{25, 26, 27, 28, 29, 30, 38, 40, 41, 44}, 25, 26, 26, {{6290, 232904, 40, 200}, {2242, 116744, 0, 149}, {4021, 786088, 0, 200}},
        {20, 21, 22, 23, 24, 31, 32, 33, 34, 35, 36, 37, 39}, 31, 34,
        // shut
        {{5608, 265496, 48}},
        {{-1, 0, true}, {0, 1, true}}, false}};
    static const Kind wakka{218, 134, {{94, 115, 54, 55}, {94, 110, 54, 55}, {94, 105, 51, 52}, {94, 100, 51, 52}, {94, 120, 53, 0}, {141, 162, 81, 82}, {141, 157, 81, 82}, {141, 152, 79, 80}, {141, 147, 79, 80}, {141, 167, 78, 0}},
        {{45, 46, 47, 48, 51, 69, 70, 71, 72, 73, 74}, 45, 46, 70, {{4508, 185648, 200, 200}, {2365, 819384, 0, 196}, {2961, 250344, 1300, 200}},
        {52, 53, 54, 55, 56, 57, 58, 59, 60, 61, 62, 63, 64, 65, 66, 67, 68}, 65, 68,
        // shut, angry, smiling, laughing
        {{1789, 327984, 32}, {4292, 421976, 8}, {1303, 448360, 180}, {1303, 296808, 92}},
        {{-1, 0, true}, {0, 1, true}, {1, 1, false}, {2, 0.8f, false}, {3, 1, false}, {3, 0.9f, false}}, true}};
    static const Kind lulu{260, 181, {{90, 106, 92, 93}, {90, 111, 92, 93}, {90, 116, 90, 91}, {90, 101, 90, 91}, {90, 96, 94, 0}, {135, 151, 117, 118}, {135, 156, 117, 118}, {135, 161, 115, 116}, {135, 146, 115, 116}, {135, 141, 119, 0}},
        {{212, 213, 214, 215, 216, 217, 233, 234, 235, 236}, 212, 213, 234, {{4021, 927624, 140, 200}, {1574, 287064, 260, 200}, {2995, 1329136, 500, 200}},
        {218, 219, 220, 221, 222, 223, 224, 225, 226, 227, 228, 229, 230, 231, 232, 237, 238}, 229, 232,
        // shut, angry, smiling
        {{2995, 1329136, 716}, {4509, 125480, 108}, {1861, 1224800, 360}},
        {{-1, 0, true}, {0, 1, true}, {1, 0.8f, false}, {2, 0.6f, false}}, true}};
    static const Kind rikku{244, 162, {{15, 26, 17, 18}, {15, 31, 17, 18}, {15, 36, 19, 20}, {15, 41, 19, 20}, {15, 46, 16, 0}, {72, 78, 49, 50}, {72, 83, 49, 50}, {72, 88, 51, 52}, {72, 93, 51, 52}, {72, 98, 48, 0}},
        {{160, 161, 162, 163, 164, 165, 166, 167, 168, 169}, 160, 161, 167, {{5607, 126208, 140, 200}, {2995, 1446832, 0, 200}, {4021, 1128576, 20, 200}},
        {143, 144, 145, 146, 147, 148, 149, 150, 151, 152, 153, 154, 155, 156, 157, 158, 159}, 145, 148,
        // shut, angry, smiling, laughing, sad
        {{2995, 1423080, 4}, {6165, 483096, 208}, {2527, 827968, 96}, {2995, 1616472, 324}, {6165, 391512, 48}},
        {{-1, 0, true}, {0, 1, true}, {1, 0.8f, false}, {2, 1, false}, {3, 1, false}, {4, 0.8f, false}}, true}};
    static const Kind seymour{238, 156, {{148, 164, 108, 109}, {148, 169, 108, 109}, {148, 174, 110, 111}, {148, 159, 110, 111}, {148, 154, 107, 0}, {194, 210, 135, 136}, {194, 205, 135, 136}, {194, 200, 133, 134}, {194, 215, 133, 134}, {194, 220, 137, 0}},
        {{99, 100, 101, 102, 103, 104, 118, 119, 120, 121}, 99, 103, 119, {{4111, 1340032, 740, 200}, {4310, 682608, 100, 200}, {2926, 123016, 60, 200}},
        {105, 106, 107, 108, 109, 110, 111, 112, 113, 114, 115, 116, 117, 122, 123, 124, 125}, 114, 117,
        // shut, stern, smiling
        {{1628, 364232, 116}, {4310, 885368, 800}, {4310, 682608, 404}},
        {{-1, 0, true}, {0, 1, true}, {1, 0.6f, false}, {2, 0.7f, false}}, true}};
    // Dressed for the wedding: other skeletons, but the faces are the same ones, bone for bone. The simple figures only blink.
    const auto blinks = [](Face f, std::uint16_t whose, std::vector<std::uint16_t> there, std::vector<std::uint16_t> around_there) {
        f.looks.resize(1), f.shown = {{-1, 0, true}, {0, 1, true}}, f.mouths = false;
        f.whose = whose, f.bones_there = std::move(there), f.around_there = std::move(around_there);
        return f;
    };
    static const Kind bride{278, 197, {{21, 27, 24, 25}, {21, 42, 24, 25}, {21, 32, 22, 23}, {21, 37, 22, 23}, {21, 47, 26, 0}, {67, 78, 49, 50}, {67, 93, 49, 50}, {67, 83, 47, 48}, {67, 88, 47, 48}, {67, 73, 51, 0}},
        blinks({{109, 110, 114, 115, 116, 117}, 109, 110, 117, yuna.face.talks, {118, 119, 120, 121, 122, 123, 124, 125, 126, 127, 128, 129, 131, 133, 134}, 129, 134, yuna.face.looks, {}, false}, yuna.bones,
               {103, 104, 109, 110, 111, 112}, {115, 116, 117, 118, 119, 120, 121, 122, 123, 126, 127, 128, 130, 132, 133}), 43};
    static const Kind groom{220, 141, {{129, 135, 92, 93}, {129, 140, 92, 93}, {129, 145, 94, 95}, {129, 150, 94, 95}, {129, 155, 91, 0}, {175, 181, 119, 120}, {175, 186, 119, 120}, {175, 191, 117, 118}, {175, 196, 117, 118}, {175, 201, 121, 0}},
        blinks({{83, 84, 88, 104, 105, 106, 107}, 83, 84, 105, seymour.face.talks, {89, 90, 91, 92, 93, 94, 95, 96, 97, 98, 99, 100, 101, 102, 103, 108, 109}, 100, 103, seymour.face.looks, {}, false}, seymour.bones,
               {99, 103, 102, 118, 119, 120, 121}, {105, 106, 107, 108, 109, 110, 111, 112, 113, 124, 125, 114, 115, 116, 117, 122, 123}), 44};
    static const Kind *const all[kFigures] = {&tidus, &yuna, &auron, &kimahri, &wakka, &lulu, &rikku, &seymour, &bride, &groom};
    return figure >= 0 && figure < kFigures ? all[figure] : nullptr;
}

std::uint16_t id_of(int figure) { const Kind *k = kind(figure); return k && k->id ? k->id : static_cast<std::uint16_t>(figure + 1); }
int with_id(std::uint16_t id) {
    for (int f = 0; f < kFigures; ++f)
        if (id_of(f) == id) return f;
    return -1;
}
int named(char c) { return c == 'b' ? 8 : c == 'g' ? 9 : c >= '1' && c <= '8' ? c - '1' : -1; }   // in the options: 1 to 8, b and g for the two of the wedding

using Nine = std::array<float, 9>;   // a bone under its parent: turns in degrees, place, size
struct Mouths {                      // a piece of a talk: every picture of it, every bone of the mouth, and how far it is open (0 to 1)
    std::vector<std::vector<Nine>> pictures;
    std::vector<float> open;
};
struct Mouth {
    std::vector<Nine> shut, now;
    std::vector<Mouths> talks;
    bool talking = false, heard = false;
    std::uint64_t since = 0, last = 0;
    std::size_t talk = 0, turn = 0;
    float at = 0, much = 0, loud = 0, loudest = 7000;
};
struct Eyes {
    std::vector<Nine> plain, now, mouth;             // the mouth while nothing is said, when the pictures have one
    std::vector<std::vector<Nine>> looks, mouths;
    std::uint64_t last = 0;
    int shown = -2;
};
struct Second {
    Mouth mouth;
    Eyes eyes;
    bool tried = false, ready = false, posed = false;
    struct { bool seen = false, anew = false; std::uint16_t times = 0; std::uint64_t flags = 0; } cloth;   // what the game says of the first figure's cloth; its step clears it
    std::uint64_t last = 0;                // when it was last there
    std::uint32_t at = 0;                  // its record
    std::uint16_t bones = 0;
    std::vector<std::uint16_t> from;       // for each bone: the simple one's it stands as, or 0xFFFF
    std::vector<std::uint16_t> parent;
    std::vector<Turn> rest;                // under its parent
};
std::array<Second, kFigures> g_seconds;

unsigned wanted() {
    static const unsigned mask = [] {
        unsigned m = 0;
        if (const char *s = std::getenv("PS2_DETAILED"))
            for (const char *p = s; *p; ++p)
                if (const int f = named(*p); f >= 0) m |= 1u << f;
        return m ? m : (1u << kFigures) - 1;   // none named: all of them, once the option is on
    }();
    return host_flag(4) ? mask : 0;
}
bool logging() {
    static const bool on = std::getenv("PS2_DETAILED_LOG") != nullptr;
    return on;
}
float number(const char *name, float otherwise) {
    const char *s = std::getenv(name);
    return s && *s ? std::strtof(s, nullptr) : otherwise;
}

// A file of the disc's list, unpacked
std::vector<std::uint8_t> file(std::uint32_t k) {
    std::vector<std::uint8_t> list(4096), raw;
    if (!disc::read(kList + k * 4 / 2048, 2, list.data())) return {};
    std::uint32_t a = 0, b = 0;
    std::memcpy(&a, list.data() + k * 4 % 2048, 4), std::memcpy(&b, list.data() + k * 4 % 2048 + 4, 4);
    const std::uint32_t sector = a & 0x3FFFFF, sectors = (b & 0x3FFFFF) - sector;
    if (!sectors || sectors > 2048) return {};
    raw.resize(std::size_t{sectors} * 2048);
    if (!disc::read(sector, sectors, raw.data())) return {};
    raw.resize(raw.size() - (a >> 24) * 8);
    if ((a >> 22 & 3) != 1) return raw;
    std::uint32_t size = 0;
    std::memcpy(&size, raw.data() + 1, 4);
    if ((raw[0] != 1 && raw[0] != 2) || size > 2u << 20) return {};
    std::vector<std::uint8_t> out;
    out.reserve(size + 0x10000);
    const auto left = [&](std::size_t i, std::size_t n) { return i + n <= raw.size(); };
    for (std::size_t i = 5; out.size() < size && left(i, 1);) {
        const std::uint8_t c = raw[i++];
        if (c & 0x80) {
            if (!left(i, 1)) return {};
            const std::size_t n = (raw[0] == 1 ? c >> 3 & 15 : c >> 4 & 7) + 3u, far = ((c & (raw[0] == 1 ? 7u : 15u)) << 8 | raw[i++]) + 1u;
            for (std::size_t j = 0; j < n; ++j) out.push_back(out.size() >= far ? out[out.size() - far] : 0);
        } else if (c == 0) break;
        else if (c < 126) {
            if (!left(i, c)) return {};
            out.insert(out.end(), raw.begin() + static_cast<std::ptrdiff_t>(i), raw.begin() + static_cast<std::ptrdiff_t>(i + c)), i += c;
        } else if (c == 126) {
            if (!left(i, 2)) return {};
            out.insert(out.end(), raw[i] + 4u, raw[i + 1]), i += 2;
        } else {
            if (!left(i, 3)) return {};
            out.insert(out.end(), raw[i] | raw[i + 1] << 8, raw[i + 2]), i += 3;
        }
    }
    if (out.size() < size) return {};
    out.resize(size);
    return out;
}

// A piece of a movement for the detailed figure. Nine curves for each bone (turns, place, size); two bits for each curve: 0, 4096, one number, or a list of steps. 4096 is a whole turn, or the size 1; places are
// a tenth of the model's, cut to whole numbers, so the difference to the plain face's is what counts.
std::vector<std::vector<Nine>> piece(const Talk &w, const std::vector<std::uint16_t> &which, const std::vector<Nine> &plain, std::uint16_t bones) {
    const std::vector<std::uint8_t> d = file(w.file);
    const auto u16 = [&](std::size_t a) { std::uint16_t v = 0; if (a + 2 <= d.size()) std::memcpy(&v, d.data() + a, 2); return v; };
    const auto u32 = [&](std::size_t a) { std::uint32_t v = 0; if (a + 4 <= d.size()) std::memcpy(&v, d.data() + a, 4); return v; };
    if (u16(w.at + 2) != bones || u16(w.at) < w.first + w.count) return {};
    const std::size_t bits = w.at + u32(w.at + 8);
    std::size_t at = w.at + u32(w.at + 12);
    std::vector<std::vector<Nine>> raw(w.count, std::vector<Nine>(which.size()));
    for (std::uint32_t i = 0; i < bones * 9u; ++i) {
        const std::uint32_t kind = u32(bits + i / 32 * 8 + i % 32 / 16 * 4) >> i % 16 * 2 & 3;
        const auto of = std::find(which.begin(), which.end(), i / 9);
        const bool mine = of != which.end();
        const std::size_t b = static_cast<std::size_t>(of - which.begin()), curve = i % 9;
        const auto put = [&](std::uint32_t f, int v) { raw[f][b][curve] = curve < 3 ? static_cast<float>(v) * 360 / 4096 : curve < 6 ? static_cast<float>(v) : static_cast<float>(v) / 4096; };
        if (kind < 3) {
            const int v = kind == 0 ? 0 : kind == 1 ? 4096 : static_cast<std::int16_t>(u16(at));
            if (kind == 2) at += 2;
            for (std::uint32_t f = 0; mine && f < w.count; ++f) put(f, v);
            continue;
        }
        const std::size_t end = at + u16(at) / 2u * 2u;
        if (end <= at || end > d.size()) return {};
        int v = 0, step = 0, again = 0;
        for (std::size_t p = at + 2, f = 0; mine && f < w.first + w.count; ++f) {
            if (again) --again;
            else if (p < end) {
                const int c = d[p++];
                if ((c & 0xC0) == 0xC0) step = (c & 63) | static_cast<std::int8_t>(d[p < end ? p : end - 1]) * 64, ++p;
                else if (c & 0x80) again = c & 63;
                else step = c & 0x40 ? c - 128 : c;
            }
            v += step;
            if (f >= w.first) put(static_cast<std::uint32_t>(f) - w.first, v);
        }
        at = end;
    }
    for (auto &picture : raw)
        for (std::size_t b = 0; b < picture.size(); ++b)
            for (std::size_t i = 3; i < 6; ++i) picture[b][i] = plain[b][i] + (picture[b][i] - std::trunc(plain[b][i] / 10)) * 10;
    return raw;
}
Mouths talk(const Talk &w, const Face &face, const std::vector<Nine> &shut, std::uint16_t bones) {
    Mouths r;
    r.pictures = piece(w, face.read_bones(), shut, face.whose ? face.whose : bones);
    if (r.pictures.empty()) return r;
    const auto index = [&](std::uint16_t b) { return static_cast<std::size_t>(std::find(face.bones.begin(), face.bones.end(), b) - face.bones.begin()); };
    const std::size_t jaw = index(face.jaw), lower = index(face.lower), upper = index(face.upper);
    for (const auto &picture : r.pictures)
        r.open.push_back(std::remainder(picture[jaw][0], 360.0f) * 11 + (picture[lower][4] - shut[lower][4] - picture[upper][4] + shut[upper][4]) * 0.6f);
    std::vector<float> order = r.open;
    std::sort(order.begin(), order.end());
    const float least = order[order.size() / 20], most = std::max(least + 1, order[order.size() * 9 / 10]);
    for (float &v : r.open) v = std::clamp((v - least) / (most - least), 0.0f, 1.0f);
    return r;
}

void follow(const Second &s, std::uint32_t simple) {   // what the first figure is at this moment, without what the second has of its own
    std::array<std::uint8_t, kRecord> kept;
    std::memcpy(kept.data(), g_ram + s.at, kRecord);
    std::memcpy(g_ram + s.at, g_ram + (simple & (kRamSize - 1)), kRecord);
    for (const Span &o : kOwn) std::memcpy(g_ram + s.at + o.at, kept.data() + o.at, o.size);
    std::uint64_t own = 0;
    std::memcpy(&own, kept.data() + kFlags, 8);
    wr(s.at + kFlags, (rd<std::uint64_t>(s.at + kFlags) & ~(kHasCloth | kNormalsOnce)) | (own & kHasCloth) | kNormals);
}

bool build(Cpu &c, int figure, std::uint32_t simple) {
    Second &s = g_seconds[static_cast<std::size_t>(figure)];
    const std::uint32_t base = kRamSize + static_cast<std::uint32_t>(figure) * kRoom, param = base + 0xA00, at = base + 0x1000, top = base + kRoom;
    const std::vector<std::uint8_t> data = file(kDetailed + static_cast<std::uint32_t>(figure) * kStep);
    if (data.size() < 0x100) return false;
    std::memset(g_ram + base, 0, kRoom);
    std::memcpy(g_ram + at, data.data(), data.size());
    s.at = base + 0x100;
    std::memcpy(g_ram + s.at, g_ram + (simple & (kRamSize - 1)), kRecord);
    std::memcpy(g_ram + param, g_ram + (rd<std::uint32_t>(simple + kParamAt) & (kRamSize - 1)), 0x12C);
    for (const Span &o : kOwn) std::memset(g_ram + s.at + o.at, 0, o.size);
    wr(s.at + kFlags, rd<std::uint64_t>(s.at + kFlags) & ~(kHasCloth | 1ull << 37));

    // The game's routines take memory from its own heap: for this moment that is a piece of ours.
    std::array<std::uint8_t, kHeapSize> heap;
    std::array<std::uint8_t, kScratchpadSize> scratch;
    std::memcpy(heap.data(), g_ram + kHeap, kHeapSize), std::memcpy(scratch.data(), g_spr, kScratchpadSize);
    const std::uint32_t stack = top - 0x40, first = (at + static_cast<std::uint32_t>(data.size()) + 0xFFF) & ~0xFFFu, minus = 0xFFFFFFFFu;
    kernel::call_game(c, kInitHeap, stack, 0, first, top - kStack);
    kernel::call_game(c, kMapFile, stack, param, at);
    wr(s.at + kHeader, rd<std::uint32_t>(param + 4)), wr(s.at + kParamAt, param);
    kernel::call_game(c, kInitBones, stack, s.at);
    kernel::call_game(c, kTextures, stack, s.at);
    kernel::call_game(c, kImageBase, stack, s.at, minus, minus);
    kernel::call_game(c, kClutBase, stack, s.at, minus, minus);
    std::memcpy(g_ram + kHeap, heap.data(), kHeapSize), std::memcpy(g_spr, scratch.data(), kScratchpadSize);

    const std::uint32_t header = rd<std::uint32_t>(s.at + kHeader), slots = rd<std::uint32_t>(s.at + kBones), rest = rd<std::uint32_t>(header + 0x1C);   // (its places are made addresses by then)
    const Kind &k = *kind(figure);
    s.bones = rd<std::uint16_t>(header + 0xA);
    if (s.bones != k.bones || slots < kRamSize) return false;
    s.from.assign(s.bones, 0xFFFF), s.parent.assign(s.bones, 0), s.rest.assign(s.bones, Turn{});
    std::uint32_t tables = 0, count = 0;
    std::memcpy(&tables, data.data() + 0x30, 4), std::memcpy(&count, data.data() + 0x34, 4);
    for (std::uint32_t i = 0; i < count; ++i) {
        std::uint32_t t = 0;
        std::memcpy(&t, data.data() + tables + i * 4, 4);
        std::uint16_t h[2];
        std::memcpy(h, data.data() + t, 4);
        if (h[0] != id_of(figure) || h[1] != k.simple) continue;
        for (std::uint16_t b = 0; b < h[1]; ++b) {
            std::uint16_t to = 0;
            std::memcpy(&to, data.data() + t + 8 + b * 2, 2);
            if (to < s.bones) s.from[to] = b;
        }
    }
    for (std::uint16_t b = 0; b < s.bones; ++b) {
        const std::uint32_t slot = slots + b * kBone, above = rd<std::uint32_t>(slot);
        s.parent[b] = above >= slots && above < slot ? static_cast<std::uint16_t>((above - slots) / kBone) : 0xFFFF;
        Turn t = about(2, rd<float>(slot + kRotation + 8)) * about(1, rd<float>(slot + kRotation + 4)) * about(0, rd<float>(slot + kRotation));
        for (std::uint32_t i = 0; i < 3; ++i) {
            // The size from the file: the game's routine cuts it to a whole number, which makes nothing of the lips (4082 of 4096). It does not matter there: in a close-up every movement gives the sizes again.
            for (float &v : t.m[i]) v *= static_cast<float>(rd<std::int16_t>(rest + b * 20u + 14 + i * 2)) / 4096;
            t.p[i] = rd<float>(slot + kPlace + i * 4);
        }
        s.rest[b] = t;
    }
    // The simple heads dressed for the wedding have a jaw too, but in another place: there the mouth, with all that hangs on it, does not follow the table
    for (std::uint16_t b = 0; k.face.whose && b < s.bones; ++b) {
        const std::uint16_t up = s.parent[b];
        if (std::find(k.face.bones.begin(), k.face.bones.end(), b) != k.face.bones.end() || (up < b && s.from[up] == 0xFFFF && std::find(k.face.bones.begin(), k.face.bones.end(), up) != k.face.bones.end())) s.from[b] = 0xFFFF;
    }
    const auto plain = [&](const std::vector<std::uint16_t> &which) {
        std::vector<Nine> r;
        for (const std::uint16_t b : which) {
            Nine n;
            for (std::uint32_t i = 0; i < 9; ++i) n[i] = static_cast<float>(rd<std::int16_t>(rest + b * 20u + 2 + i * 2)) / (i < 3 ? 100.0f : i < 6 ? 1.0f : 4096.0f);
            r.push_back(n);
        }
        return r;
    };
    s.mouth.shut = plain(k.face.bones), s.eyes.plain = plain(k.face.around);
    const std::uint16_t whose = k.face.whose ? k.face.whose : s.bones;
    for (const Look &w : k.face.looks) {
        auto one = piece({w.file, w.at, w.picture, 1}, k.face.read_around(), s.eyes.plain, whose);
        s.eyes.looks.push_back(one.empty() ? s.eyes.plain : std::move(one[0]));
        if (k.face.mouths) {
            auto mouth = piece({w.file, w.at, w.picture, 1}, k.face.read_bones(), s.mouth.shut, whose);
            s.eyes.mouths.push_back(mouth.empty() ? s.mouth.shut : std::move(mouth[0]));
        }
        if (one.empty()) std::fprintf(stderr, "[models] figure %d: no look in file %u\n", figure + 1, w.file);
    }
    for (const Talk &w : k.face.talks)
        if (Mouths m = talk(w, k.face, s.mouth.shut, s.bones); m.open.size() > 20) s.mouth.talks.push_back(std::move(m));
    iop::spu2::want_speech_level(!s.mouth.talks.empty());
    if (logging()) {
        std::uint32_t free = 0;
        for (std::uint32_t a = first, n = 0; a && n < 5000; ++n) {
            const std::uint32_t next = rd<std::uint32_t>(a);
            if (next <= a) break;
            if (!(rd<std::uint32_t>(a + 0xC) & 15)) free += next - a;
            a = next;
        }
        std::fprintf(stderr, "[models] figure %d: detailed, %zu pieces of talk, %u bones, %u of them by the table, %u KB, %u KB left of its room; record %08X header %08X rest %08X (frame %llu)\n", figure + 1, s.mouth.talks.size(), s.bones,
                     static_cast<unsigned>(std::count_if(s.from.begin(), s.from.end(), [](std::uint16_t v) { return v != 0xFFFF; })), static_cast<unsigned>(data.size() >> 10), free >> 10, s.at, header, rest,
                     static_cast<unsigned long long>(frame_count()));
    }
    return true;
}

Turn turn_of(const Nine &n) {
    constexpr float kDegree = 3.14159265f / 180;
    Turn t = about(2, n[2] * kDegree) * about(1, n[1] * kDegree) * about(0, n[0] * kDegree);
    for (std::size_t i = 0; i < 3; ++i) {
        for (float &v : t.m[i]) v *= n[6 + i];
        t.p[i] = n[3 + i];
    }
    return t;
}
Nine between(const Nine &a, const Nine &b, float t) {
    Nine r;
    for (std::size_t i = 0; i < 9; ++i) r[i] = a[i] + (i < 3 ? std::remainder(b[i] - a[i], 360.0f) : b[i] - a[i]) * t;
    return r;
}

// The mouth at this moment: nothing when it is shut and stays so
std::vector<Nine> says(Mouth &m, bool talks, const std::vector<Nine> &still) {
    const std::uint64_t frame = frame_count();
    const float pictures = std::clamp(static_cast<float>(frame - m.last) / 2, 0.0f, 4.0f);   // since the last time, 30 a second
    const int level = iop::spu2::speech_level();
    if (frame < m.last || frame - m.last > 60) m.much = 0, m.talking = false;   // another state was loaded, or it was away
    m.last = frame;
    if (m.talks.empty()) return still;
    if (talks && !m.talking) {
        m.talk = m.turn % m.talks.size(), m.at = static_cast<float>(m.turn * 67 % (m.talks[m.talk].open.size() - 10));
        ++m.turn, m.since = frame, m.heard = false, m.loud = 0;
    }
    m.talking = talks;
    const Mouths &talk = m.talks[m.talk];
    const float most = static_cast<float>(talk.open.size() - 2);
    float wanted = 0;
    if (talks && pictures > 0) {
        const bool anew = level > 250 && !m.heard;
        if (level > 250) m.heard = true;
        m.loudest = std::max({m.loudest * (1 - 0.002f * pictures), static_cast<float>(level), 3000.0f});
        if (m.heard) {
            m.loud = std::min(1.0f, static_cast<float>(level) / m.loudest);
            float best = 1e9f, to = m.at;
            // Mostly the piece just goes on; where it pauses while the voice is loud (or the other way round), a mouth further on. The first one of a line is from anywhere.
            const int far = anew ? static_cast<int>(most) - 1 : 40;
            for (int i = 1; i <= far; ++i) {
                const float a = std::fmod(m.at + static_cast<float>(i) * pictures, most);
                const float off = std::fabs(talk.open[static_cast<std::size_t>(a)] - m.loud) + (i <= 5 ? 0.03f * static_cast<float>(i - 1) : anew ? 0.3f : 0.3f + 0.004f * static_cast<float>(i - 5));
                if (off < best) best = off, to = a;
            }
            m.at = to, wanted = std::min(1.0f, m.loud * 5);
        } else if (frame - m.since > 30) {   // half a second without a voice: a line that is only written
            m.at = m.at + pictures > most ? 0 : m.at + pictures, wanted = 1;
        }
    }
    m.much += (wanted - m.much) * std::min(1.0f, 0.55f * pictures);
    static const bool each = std::getenv("PS2_MOUTH_LOG") != nullptr;
    if (each && talks) std::fprintf(stderr, "[mouth] frame %llu: voice %d, loud %.2f, piece %zu at %.1f open %.2f, %.2f of it\n", static_cast<unsigned long long>(frame), level, m.loud, m.talk, m.at,
                                    talk.open[static_cast<std::size_t>(m.at)], m.much);
    if (m.much < 0.01f) {
        m.now.clear();
        return still;
    }
    std::vector<Nine> r(m.shut.size());
    const std::size_t a = static_cast<std::size_t>(m.at);
    for (std::size_t b = 0; b < r.size(); ++b) {
        Nine says = between(talk.pictures[a][b], talk.pictures[a + 1][b], m.at - static_cast<float>(a));
        if (!still.empty())   // a smile stays by half
            for (std::size_t i = 0; i < 9; ++i) says[i] += (i < 3 ? std::remainder(still[b][i] - m.shut[b][i], 360.0f) : still[b][i] - m.shut[b][i]) / 2;
        r[b] = between(still.empty() ? m.shut[b] : still[b], says, m.much);
        if (!m.now.empty()) r[b] = between(m.now[b], r[b], std::min(1.0f, 0.65f * pictures));   // from one mouth to a distant one without a jump
    }
    m.now = r;
    return r;
}

// Brows and lids at this moment, after the pictures that the simple figure's face shows. Ch_TextureUploadDynamic puts them on one after the other, so the last one counts; those of the eye alone leave the brows.
const std::vector<Nine> &looks(Eyes &e, const Face &face, const std::vector<Nine> &shut, std::uint32_t simple) {
    std::vector<Nine> to = e.plain, mouth;
    if (face.mouths) mouth = shut;
    const std::uint32_t slot = kPictures + (rd<std::uint32_t>(simple + kSlot) & 63) * 0x30, list = rd<std::uint32_t>(slot), work = rd<std::uint32_t>(slot + 4);
    int shown = -1;
    const auto put = [&](std::size_t picture) {
        const Shown &w = face.shown[picture];
        for (std::size_t b = 0; b < to.size(); ++b) {
            if (w.lids && (face.around[b] < face.first_lid || face.around[b] > face.last_lid)) continue;
            to[b] = w.look < 0 ? e.plain[b] : between(e.plain[b], e.looks[static_cast<std::size_t>(w.look)][b], w.much);
        }
        if (!w.lids)
            for (std::size_t b = 0; b < mouth.size(); ++b) mouth[b] = between(shut[b], e.mouths[static_cast<std::size_t>(w.look)][b], w.much);
        shown = static_cast<int>(picture);
    };
    static const float test = number("PS2_MODEL_LOOK", -1);
    if (test >= 0 && test < static_cast<float>(face.shown.size())) put(static_cast<std::size_t>(test));
    else if (rd<std::uint32_t>(simple + kAnimated) && list && work && rd<std::uint8_t>(list) == 2) {
        const std::uint32_t areas = std::min(rd<std::uint32_t>(work), 32u), pictures = list + rd<std::uint32_t>(list + 4);
        for (std::uint32_t i = 0; i < areas; ++i) {
            const std::uint32_t area = work + 8 + i * 0x34, now = rd<std::uint32_t>(area);
            if (!now || rd<std::int8_t>(work + 0xD08 + i) == -1 || rd<std::int16_t>(area + 0x1E) || rd<std::int16_t>(area + 0x1C) == 3) continue;   // (as the routine that puts them on)
            for (std::uint32_t n = 0; n < face.shown.size(); ++n)
                if (list + rd<std::uint32_t>(pictures + n * 12 + 8) == now) { put(n); break; }
        }
    }
    const std::uint64_t frame = frame_count();
    if (logging() && shown != e.shown) std::fprintf(stderr, "[models] figure %u looks: %d (frame %llu)\n", rd<std::uint16_t>(simple), shown, static_cast<unsigned long long>(frame));
    e.shown = shown;
    if (e.now.empty() || frame < e.last || frame - e.last > 60) e.now = to, e.mouth = mouth;
    else {
        const float pictures = std::min(static_cast<float>(frame - e.last) / 2, 4.0f), part = 1 - std::pow(0.4f, pictures);   // most of the way in a tenth of a second
        for (std::size_t b = 0; b < to.size(); ++b) e.now[b] = between(e.now[b], to[b], part);
        for (std::size_t b = 0; b < mouth.size(); ++b) e.mouth[b] = between(e.mouth[b], mouth[b], part);
    }
    e.last = frame;
    return e.now;
}

void pose(Second &s, const Kind &k, std::uint32_t simple) {
    const std::vector<Nine> &eyes = looks(s.eyes, k.face, s.mouth.shut, simple);
    const std::vector<Nine> mouth = says(s.mouth, rd<std::int8_t>(simple + kTalks) != 0, s.eyes.mouth);
    const std::uint32_t slots = rd<std::uint32_t>(s.at + kBones), theirs = rd<std::uint32_t>(simple + kBones);
    const auto stands = [&](std::uint16_t b) { return matrix(theirs + b * kBone + kMatrix); };
    std::vector<Turn> now(s.bones);
    const auto put = [&](std::uint16_t b) { set_matrix(slots + b * kBone + kMatrix, now[b]); };
    for (std::uint16_t b = 0; b < s.bones; ++b) {
        if (s.from[b] != 0xFFFF) now[b] = stands(s.from[b]);
        else {
            Turn local = s.rest[b];
            if (const auto at = std::find(k.face.bones.begin(), k.face.bones.end(), b); at != k.face.bones.end() && !mouth.empty()) local = turn_of(mouth[static_cast<std::size_t>(at - k.face.bones.begin())]);
            if (const auto at = std::find(k.face.around.begin(), k.face.around.end(), b); at != k.face.around.end() && !eyes.empty()) local = turn_of(eyes[static_cast<std::size_t>(at - k.face.around.begin())]);
            now[b] = s.parent[b] == 0xFFFF ? local : now[s.parent[b]] * local;
        }
    }
    for (const Finger &f : k.fingers) {
        const std::uint16_t hand = s.from[f.hand];
        if (hand == 0xFFFF) continue;
        const Turn in = back(even(only_turn(stands(hand)))), near = in * even(only_turn(stands(f.near)));           // the simple finger's turn as the hand sees it: none when it lies flat
        const Turn far = f.far ? in * even(only_turn(stands(f.far))) : near, middle = f.far ? near * half(back(near) * far) : near;
        const Turn bend[5] = {Turn{}, near, middle, far, far};
        Turn flat;       // the bone as the hand sees it at rest
        std::uint16_t above = f.hand;
        for (std::uint16_t i = 0; i < 5; ++i) {
            const std::uint16_t b = static_cast<std::uint16_t>(f.first + i);
            flat = flat * s.rest[b];
            const Turn place = now[above] * s.rest[b];
            now[b] = only_turn(now[f.hand]) * bend[i] * only_turn(flat);
            for (int j = 0; j < 3; ++j) now[b].p[j] = place.p[j];
            above = b;
        }
    }
    for (std::uint16_t b = 0; b < s.bones; ++b) put(b);
}

// The skin of a figure, as the game's routine (0x00107EC8 and the seven it calls) makes it, to the bit: each point of the surface where its bones put it, and how it faces. The game's own works too, but it was written for
// the console's vector unit, which has to be followed step by step here; this is the same sums as plain ones, and many times as fast.
// The console's numbers: products and sums are cut off where this processor rounds them (Cut, for as long as it lives), and of two numbers it adds, the smaller one is first cut off one bit below the last place of the
// larger (plus). What needs Cut is in functions of its own, so that the compiler moves nothing out of it.
struct Cut {
    const int was = std::fegetround();
    Cut() { std::fesetround(FE_TOWARDZERO); }
    ~Cut() { std::fesetround(was); }
};
using Four = float __attribute__((vector_size(16)));
using Bits = std::int32_t __attribute__((vector_size(16)));
using Columns = std::array<Four, 4>;
inline Four cut_to(Four x, Bits places) {
    places = places > 0 ? places : Bits{};
    const Bits some = places < 24;
    return reinterpret_cast<Four>(reinterpret_cast<Bits>(x) & (Bits{-1, -1, -1, -1} << (places & 31)) & some);
}
inline Four plus(Four a, Four b) {
    const Bits d = (reinterpret_cast<Bits>(a) >> 23 & 255) - (reinterpret_cast<Bits>(b) >> 23 & 255);
    return cut_to(a, -d - 1) + cut_to(b, d - 1);
}
inline Four all(float x) { return {x, x, x, x}; }
std::uint8_t *far_at(std::uint32_t a) { return g_ram + (a & (kRamSize + kFarSize - 1)); }
Columns columns(std::uint32_t a) {
    Columns r;
    std::memcpy(r.data(), far_at(a), sizeof r);
    return r;
}
template <bool kMoved> inline Four put(const Columns &m, const std::int16_t *v) {   // a point (moved too), or a direction
    const Four r = plus(plus(m[0] * all(v[0]), m[1] * all(v[1])), m[2] * all(v[2]));
    return kMoved ? plus(r, m[3]) : r;
}
// A piece of the surface. First the points that hang on one bone alone; then those of several, each with its part: the first bone sets them, the others add.
// Two kinds: the part as a 16-bit number with the point's own (wide: times `scale`), or as one byte (`parts` has what each stands for) and the points in pages of 256.
template <bool kMoved> void skin_part(const std::uint8_t *from, std::uint8_t *to, const Columns &m, bool wide, const float *parts, float scale) {
    std::int16_t v[5];
    const auto word = [&] { std::uint16_t n; std::memcpy(&n, from, 2); return n; };
    const auto store = [](std::uint8_t *at, Four a) { a[3] = 1.0f; std::memcpy(at, &a, 16); };
    const auto add = [&](std::uint8_t *at, Four a, float part, bool more) {
        a = a * all(part);
        if (more) {
            Four was;
            std::memcpy(&was, at, 16);
            a = plus(a, was);
        }
        store(at, a);
    };
    std::uint32_t n = word();
    for (from += 4; n; --n, from += 8) std::memcpy(v, from, 8), store(to + static_cast<std::uint16_t>(v[3]) * 16u, put<kMoved>(m, v));
    for (const bool more : {false, true}) {
        if (wide) {
            n = word();
            for (from += 2; n; --n, from += 10) {
                std::memcpy(v, from, 10);
                const std::int16_t part = v[kMoved ? 4 : 3];
                add(to + static_cast<std::uint16_t>(v[kMoved ? 3 : 4]) * 16u, put<kMoved>(m, v), static_cast<float>(part) * scale, more);
            }
            continue;
        }
        while ((n = word()) != 0xFFFF) {
            std::uint16_t page;
            std::memcpy(&page, from + 2, 2);
            from += 4;
            if (!n) break;
            for (; n; --n, from += 8) {
                std::memcpy(v, from, 8);
                const std::uint16_t h = static_cast<std::uint16_t>(v[3]);
                add(to + page * 4096u + (h >> 4 & 0xFF0), put<kMoved>(m, v), parts[h & 255], more);
            }
        }
        from += 4;
    }
}
[[gnu::noinline]] void skin_parts(std::uint32_t record, std::uint32_t globals, const float *by_bytes, const float *by255) {
    const std::uint32_t header = rd<std::uint32_t>(record + kHeader), objects = rd<std::uint32_t>(record + kParts), bones = rd<std::uint32_t>(record + kBones);
    const std::uint32_t places = rd<std::uint32_t>(header + 20), directions = rd<std::uint32_t>(header + 36);
    const float place_part = rd<float>(globals - 31892), direction_part = rd<float>(globals - 31888);
    std::uint32_t under = 0xFFFFFFFF;
    Columns back{};
    for (std::uint32_t i = 0, n = rd<std::uint16_t>(header + 8); i < n; ++i) {
        const std::uint32_t p = places + i * 12, d = directions + i * 12;
        if (const std::uint32_t o = rd<std::uint16_t>(p + 4); o != under) {   // the piece lies in this bone's own space: back into it
            under = o;
            const Columns t = columns(bones + o * kBone + kMatrix);
            for (int k = 0; k < 3; ++k) back[static_cast<std::size_t>(k)] = {t[0][k], t[1][k], t[2][k], 0};
            back[3] = Four{} - plus(plus(back[0] * all(t[3][0]), back[1] * all(t[3][1])), back[2] * all(t[3][2]));
            back[3][3] = t[3][3];
        }
        const Columns b = columns(bones + rd<std::uint16_t>(p) * kBone + kMatrix);
        Columns m;
        for (std::size_t k = 0; k < 4; ++k) m[k] = plus(plus(plus(back[0] * all(b[k][0]), back[1] * all(b[k][1])), back[2] * all(b[k][2])), back[3] * all(b[k][3]));
        skin_part<true>(far_at(rd<std::uint32_t>(p + 8)), far_at(rd<std::uint32_t>(objects + rd<std::uint16_t>(p + 2) * 48u + 8)), m, rd<std::int16_t>(p + 6) != 0, by_bytes, place_part);
        if (const std::uint32_t data = rd<std::uint32_t>(d + 8))
            skin_part<false>(far_at(data), far_at(rd<std::uint32_t>(objects + rd<std::uint16_t>(d + 2) * 48u + 4)), m, rd<std::int16_t>(d + 6) != 0, by255, direction_part);
    }
}
[[gnu::noinline]] void lengths(const Four *v, float *l, std::size_t n) {
    for (std::size_t i = 0; i < n; ++i) {
        const Four q = v[i] * v[i];
        l[i] = std::sqrt((q[0] + q[1]) + q[2]);
    }
}
[[gnu::noinline]] void one_over(float *l, std::size_t n) {   // (a quotient is rounded there too)
    for (std::size_t i = 0; i < n; ++i) l[i] = l[i] > 0 ? 1.0f / l[i] : 3.4028235e38f;
}
[[gnu::noinline]] void times(Four *v, const float *l, std::size_t n) {
    for (std::size_t i = 0; i < n; ++i) v[i] = v[i] * all(l[i]), v[i][3] = 0;
}
void skin(std::uint32_t record, std::uint32_t globals) {
    std::array<float, 256> by_bytes;
    static const std::array<float, 256> by255 = [] {
        std::array<float, 256> q;
        std::uint32_t flags = 0;
        for (std::uint32_t i = 0; i < 256; ++i) q[i] = std::bit_cast<float>(fp::ee::div(flags, fp::cvt_s_w(i), 0x437F0000u));
        return q;
    }();
    std::uint32_t flags = 0;
    for (std::uint32_t i = 0; i < 256; ++i) by_bytes[i] = std::bit_cast<float>(fp::ee::mul(flags, fp::cvt_s_w(i), rd<std::uint32_t>(globals - 31896)));
    { const Cut cut; skin_parts(record, globals, by_bytes.data(), by255.data()); }
    const std::uint32_t header = rd<std::uint32_t>(record + kHeader), objects = rd<std::uint32_t>(record + kParts);
    for (std::uint32_t j = 0, n = rd<std::uint16_t>(header + 6); j < n; ++j) {   // the directions: of length one
        std::uint8_t *at = far_at(rd<std::uint32_t>(objects + j * 48 + 4));
        for (std::size_t left = rd<std::uint16_t>(rd<std::uint32_t>(objects + j * 48) + 22); left;) {
            Four v[128];
            float l[128];
            const std::size_t k = std::min<std::size_t>(left, 128);
            std::memcpy(v, at, k * 16);
            { const Cut cut; lengths(v, l, k); }
            one_over(l, k);
            { const Cut cut; times(v, l, k); }
            std::memcpy(at, v, k * 16);
            at += k * 16, left -= k;
        }
    }
}

int figure_of(std::uint32_t record) {
    const int figure = with_id(rd<std::uint16_t>(record));
    if (figure < 0 || !(wanted() >> figure & 1)) return -1;
    return rd<std::uint16_t>(rd<std::uint32_t>(record + kHeader) + 0xA) == kind(figure)->simple ? figure : -1;   // not the ones that are detailed already
}
}

bool at(Cpu &c, std::uint32_t pc) {
    if (pc != kCloth && pc != kPosed && pc != kDrawn) return false;
    static bool was_on = false;
    if (!wanted()) {
        was_on = false;
        return true;
    }
    if (!was_on)   // just switched on: none is drawn before it stands where the first one does
        for (Second &s : g_seconds) s.posed = false;
    was_on = true;
    g_far = true;
    const std::uint32_t simple = c.r[16].w[0];
    if (pc == kPosed && logging()) {   // who talks, and when
        static std::array<int, kFigures> was{};
        const std::uint16_t id = rd<std::uint16_t>(simple);
        const int now = rd<std::int8_t>(simple + 0x4E0);
        if (const int f = with_id(id); f >= 0 && was[static_cast<std::size_t>(f)] != now) was[static_cast<std::size_t>(f)] = now, std::fprintf(stderr, "[models] figure %u talks: %d (frame %llu)\n", id, now, static_cast<unsigned long long>(frame_count()));
    }
    const int figure = figure_of(simple);
    if (figure < 0) return true;
    Second &s = g_seconds[static_cast<std::size_t>(figure)];
    if (pc == kCloth) {
        s.cloth = {true, (rd<std::uint64_t>(simple + kFlags) & kClothNew) != 0, rd<std::uint16_t>(simple + kClothTimes), rd<std::uint64_t>(simple + kClothFlags)};
    } else if (pc == kPosed) {
        if (!s.tried) {
            s.tried = true;
            s.ready = build(c, figure, simple);
            if (!s.ready) std::fprintf(stderr, "[models] figure %d: its detailed model could not be made; it stays the simple one\n", figure + 1);
        }
        if (!s.ready) return true;
        follow(s, simple);
        pose(s, *kind(figure), simple);
        const std::uint32_t stack = kRamSize + static_cast<std::uint32_t>(figure + 1) * kRoom - 0x40;
        skin(s.at, c.r[28].w[0]);
        if (s.cloth.seen && (rd<std::uint64_t>(s.at + kFlags) & kHasCloth)) {   // sleeves, skirts: they start where the skin has them, and then hang and swing by the game's own rules
            const std::uint64_t now = frame_count();
            const bool anew = s.cloth.anew || now < s.last || now - s.last > 30;
            wr(s.at + kClothFlags, s.cloth.flags), wr(s.at + kClothTimes, anew ? std::max<std::uint16_t>(s.cloth.times, 1) : s.cloth.times);
            if (anew) kernel::call_game(c, kClothReset, stack, s.at);
            kernel::call_game(c, kClothStep, stack, s.at);
            s.last = now;
        }
        s.cloth.seen = false;
        s.posed = true;
    } else if (s.ready && s.posed) {
        follow(s, simple);
        c.r[16].sd[0] = static_cast<std::int32_t>(s.at);
    }
    return true;
}
}
