#pragma once

#include <cstdint>
#include <functional>
#include <string>

namespace ps2::state {
class Stream;
}

namespace ps2::iop::spu2 {

void state(ps2::state::Stream &s);

void reset();
// The IOP queue that held the next sound tick was emptied (an IOP reset): the next register access schedules a new one.
void restart_ticks();
std::uint16_t *ram();
std::uint32_t read(std::uint32_t a, unsigned size);
void write(std::uint32_t a, std::uint32_t v, unsigned size);
void dma(int core, std::uint32_t madr, std::uint32_t words, bool to_spu, int channel);
void dma_stop(int core);
void dump_audio(const char *path);
void dump_voices();
// The sound lines of the F9 problem report: voices started, sound data loaded, the stream, volumes, loudness, and a
// one-line reading. Safe to call from any thread; it only reads counters the emulation thread keeps (not part of a save state).
std::string summary();
void set_sink(std::function<void(const std::int16_t *samples, std::size_t frames)> sink);
// (twin) What the chip lets out, for a game whose sound program is known (twin.cpp): everything, only the music, or everything but the music.
// `voices`: where the program keeps its table of the chip's 48 voices, in the memory of the IOP. `at_once`: no fading (nobody hears this side now).
enum class Part { kAll, kMusic, kRest };
void set_part(Part part, std::uint32_t voices, bool at_once);
// How loud the speech is: the loudest since the last call, of 32767 (0: nobody speaks, or nobody wanted to know: want_speech_level(true) first). What is heard stays the same.
void want_speech_level(bool on);
int speech_level();
int music_level();   // how loud the music that was left out was at most since the last call (kRest), of 32767

}
