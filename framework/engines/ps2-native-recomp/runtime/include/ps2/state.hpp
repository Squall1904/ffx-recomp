#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <deque>
#include <map>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <vector>

namespace ps2::state {

// The graphics memory of a save that the game does not wait for (gs.cpp render_state asks for it, gpu.cpp copy_state has the chip copy it): it
// is left out of Writer::out and put in by the thread that writes the file (quick_keys.inc whole_state), so the file is the same.
struct Later {
    std::atomic<int> stage{0};             // 0 on its way, 1 `words` can be read, 2 the writing thread has read it, 3 it cannot be had
    const std::uint32_t *words = nullptr;  // the graphics memory with every sample, then the palette memory
    std::uint32_t scale = 1;
    std::size_t vram_words = 0, clut_words = 0;
    std::size_t memory_at = 0, vram_at = 0, clut_at = 0;  // where in Writer::out the console-size memory (sample 0), the memory and the palette belong
};
class Writer;

class Stream {
public:
    explicit Stream(bool saving) : saving_(saving) {}
    virtual ~Stream() = default;
    bool saving() const { return saving_; }
    bool loading() const { return !saving_; }
    void set_version(std::uint32_t v) { version_ = v; }
    std::uint32_t version() const { return version_; }
    virtual void bytes(void *data, std::size_t size) = 0;
    virtual Writer *writer() { return nullptr; }

    template <typename T>
    void pod(T &v) {
        static_assert(std::is_trivially_copyable_v<T>);
        bytes(&v, sizeof v);
    }

    void size(std::size_t &v) {
        std::uint64_t wide = v;
        pod(wide);
        v = static_cast<std::size_t>(wide);
    }

    void tag(const char *name) {
        char text[8] = {};
        std::strncpy(text, name, sizeof text);
        char got[8];
        std::memcpy(got, text, sizeof got);
        bytes(got, sizeof got);
        if (loading() && std::memcmp(got, text, sizeof got) != 0) throw std::runtime_error(std::string("state section mismatch at ") + name);
    }

    std::uint32_t count(std::size_t n) {
        std::uint32_t v = static_cast<std::uint32_t>(n);
        pod(v);
        return v;
    }

    void str(std::string &s) {
        const std::uint32_t n = count(s.size());
        if (loading()) s.resize(n);
        bytes(s.data(), n);
    }

    template <typename T>
    void vec(std::vector<T> &v) {
        static_assert(std::is_trivially_copyable_v<T>);
        const std::uint32_t n = count(v.size());
        if (loading()) v.resize(n);
        bytes(v.data(), static_cast<std::size_t>(n) * sizeof(T));
    }

    template <typename T, typename F>
    void vec(std::vector<T> &v, F each) {
        const std::uint32_t n = count(v.size());
        if (loading()) v.assign(n, T{});
        for (T &item : v) each(item);
    }

    template <typename T>
    void deque(std::deque<T> &d) {
        static_assert(std::is_trivially_copyable_v<T>);
        const std::uint32_t n = count(d.size());
        if (loading()) d.assign(n, T{});
        for (T &item : d) pod(item);
    }

    template <typename T, typename F>
    void deque(std::deque<T> &d, F each) {
        const std::uint32_t n = count(d.size());
        if (loading()) d.assign(n, T{});
        for (T &item : d) each(item);
    }

    template <typename T>
    void set(std::set<T> &s) {
        static_assert(std::is_trivially_copyable_v<T>);
        const std::uint32_t n = count(s.size());
        if (saving()) {
            for (T item : s) pod(item);
            return;
        }
        s.clear();
        for (std::uint32_t i = 0; i < n; ++i) {
            T item{};
            pod(item);
            s.insert(item);
        }
    }

    template <typename K, typename V, typename F>
    void map(std::map<K, V> &m, F each) {
        static_assert(std::is_trivially_copyable_v<K>);
        const std::uint32_t n = count(m.size());
        if (saving()) {
            for (auto &[k, v] : m) {
                K key = k;
                pod(key);
                each(v);
            }
            return;
        }
        m.clear();
        for (std::uint32_t i = 0; i < n; ++i) {
            K key{};
            pod(key);
            each(m[key]);
        }
    }

    template <typename K, typename V>
    void map(std::map<K, V> &m) {
        map(m, [this](V &v) { pod(v); });
    }

    template <typename V, typename F>
    void string_map(std::map<std::string, V> &m, F each) {
        const std::uint32_t n = count(m.size());
        if (saving()) {
            for (auto &[k, v] : m) {
                std::string key = k;
                str(key);
                each(v);
            }
            return;
        }
        m.clear();
        for (std::uint32_t i = 0; i < n; ++i) {
            std::string key;
            str(key);
            each(m[key]);
        }
    }

private:
    bool saving_;
    std::uint32_t version_{};
};

class Writer : public Stream {
public:
    Writer() : Stream(true) {}
    void bytes(void *data, std::size_t size) override {
        const auto *p = static_cast<const std::uint8_t *>(data);
        out.insert(out.end(), p, p + size);
    }
    Writer *writer() override { return this; }
    std::vector<std::uint8_t> out;
    bool can_wait = false;         // whoever made it puts `later` in, when there is one
    std::shared_ptr<Later> later;
};

class Reader : public Stream {
public:
    Reader(const std::uint8_t *data, std::size_t size) : Stream(false), at_(data), end_(data + size) {}
    void bytes(void *data, std::size_t size) override {
        if (static_cast<std::size_t>(end_ - at_) < size) throw std::runtime_error("state file is truncated");
        std::memcpy(data, at_, size);
        at_ += size;
    }

private:
    const std::uint8_t *at_;
    const std::uint8_t *end_;
};

}
