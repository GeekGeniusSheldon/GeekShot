#pragma once
// (longshot, smoothness) An ASTC texture's blocks' kinds read ahead of its creation (RX_VK_KINDS_AHEAD, vk_texture.cpp).
// create() reads a BC1/BC5 candidate's storage on the replay thread to tell whether its blocks are all opaque or all gray
// (storage_kinds: its hash, then its blocks): in a first session's area loads, 600 of 880 ms of texture creation in the
// slowest frames (RTX 5080, an eight-area tour). The game announces each texture when it makes it (texture_ahead_made),
// 1 to 5 s before its first draw for most, but fills its storage after: 99 % were written after the announcement. So a
// texture is watched from its announcement, and read on a helper thread once its storage has stayed unwritten for kQuietMs
// (89 % had stayed so for 200 ms or more at their creation). What the helper read is kept with the memory generation it was
// sent at: storage_kinds' memo, which a write after it makes stale, as for a read on the replay thread
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace mkwvk::kinds_ahead {

/// How long a storage stays unwritten before it is read
constexpr int64_t kQuietMs = 100;
/// Watched this long without being read (written all along, or never quiet): let go
constexpr int64_t kStaleMs = 60000;
/// The most watched at once: the game makes three to six times more textures than it draws (4500 in a minute in Kokiri Forest)
constexpr size_t kMost = 16384;

/// A storage to read: where it starts, its bytes and its blocks' footprint
struct Item {
    uint64_t gpu = 0, size = 0;
    uint32_t bw = 0, bh = 0;
};
/// The kinds the helper sends back for a storage. one: a single piece, its blocks read only where the kinds file did not know
/// its content (known; file_kinds, the file's answer). Otherwise what the blocks said: scanned, any (a block that counts) and
/// the kinds they left. A content the file knows gives the file's kinds, not none
inline uint32_t answer(bool one, bool known, uint32_t file_kinds, bool any, uint32_t scanned) {
    if (one && known) return file_kinds;
    return any ? scanned : 0;
}

/// A storage due for reading, with the memory generation it is sent at (no write before it is in what the helper reads) and
/// the token of the announcement it comes from (Live)
struct Due {
    Item item;
    uint64_t gen = 0;
    int64_t made_ms = 0;
    uint64_t token = 0;
};

/// The textures the game has announced and not released, by where their storage starts, each with the token of its latest
/// announcement. The game's threads note announcements and releases here, O(1) under the caller's lock, and nothing else: a
/// storage queued for the helper, or read by it, whose token is no longer current (released, or made again since) is
/// skipped where it is taken, so a release never walks the queue. Not thread-safe: the caller locks
class Live {
public:
    /// Announced: its new token. 0 for a storage not noted, the table full: it is not read ahead, and nothing noted is
    /// let go (a clear here would walk up to kMost * 4 entries on the game's thread, under the caller's lock: BeanBot's F10)
    uint64_t made(uint64_t gpu) {
        if (tokens_.size() >= kMost * 4 && !tokens_.count(gpu)) return 0;
        return tokens_[gpu] = ++next_;
    }
    void gone(uint64_t gpu) { tokens_.erase(gpu); }
    /// Nothing more to do for this announcement (its kinds kept, or it is given up): its entry is let go, unless the storage
    /// was announced again since. So the table holds what is still watched, queued or read, not every texture that is alive
    void done(uint64_t gpu, uint64_t token) {
        const auto it = tokens_.find(gpu);
        if (it != tokens_.end() && it->second == token) tokens_.erase(it);
    }
    bool current(uint64_t gpu, uint64_t token) const {
        const auto it = tokens_.find(gpu);
        return it != tokens_.end() && it->second == token;
    }
    size_t size() const { return tokens_.size(); }

private:
    std::unordered_map<uint64_t, uint64_t> tokens_;
    uint64_t next_ = 0;
};

/// The textures announced and not read yet, by where their storage starts. Not thread-safe: in the renderer, the replay
/// thread's alone
class Watch {
public:
    /// Announced (made again at the same place: watched from now). false: too many watched, not this one
    bool made(const Item& item, int64_t now_ms, uint64_t token = 0) {
        if (watched_.size() >= kMost && !watched_.count(item.gpu)) return false;
        watched_[item.gpu] = {item, now_ms, 0, 0, false, token};
        return true;
    }
    /// Due but not to be read yet: watched again, quiet from the next look, still given up kStaleMs after it was made. false:
    /// too many watched, not this one
    bool again(const Due& d) {
        if (watched_.size() >= kMost && !watched_.count(d.item.gpu)) return false;
        watched_.try_emplace(d.item.gpu, Entry{d.item, d.made_ms, 0, 0, false, d.token});
        return true;
    }
    /// Released by the game
    void gone(uint64_t gpu) { watched_.erase(gpu); }
    /// Once a frame, on the thread that moves the memory generations. written(gpu, size, gen): whether a page of the storage
    /// was written after generation gen. The first look notes the generation; a write since moves the quiet start to now; a
    /// storage quiet for kQuietMs is due (taken out, sent at gen_now); one watched for kStaleMs is taken out into given_up
    template <class Written>
    void look(int64_t now_ms, uint64_t gen_now, Written&& written, std::vector<Due>* due, std::vector<Due>* given_up = nullptr) {
        for (auto it = watched_.begin(); it != watched_.end();) {
            Entry& e = it->second;
            if (now_ms - e.made_ms > kStaleMs) {
                if (given_up) given_up->push_back({e.item, 0, e.made_ms, e.token});
                it = watched_.erase(it);
                continue;
            }
            if (!e.seen || written(e.item.gpu, e.item.size, e.gen)) {
                e.seen = true, e.gen = gen_now, e.quiet_ms = now_ms;
            } else if (now_ms - e.quiet_ms >= kQuietMs) {
                due->push_back({e.item, gen_now, e.made_ms, e.token});
                it = watched_.erase(it);
                continue;
            }
            ++it;
        }
    }
    size_t watched() const { return watched_.size(); }

private:
    struct Entry {
        Item item;
        int64_t made_ms, quiet_ms;
        uint64_t gen;
        bool seen;
        uint64_t token;
    };
    std::unordered_map<uint64_t, Entry> watched_;
};

}  // namespace mkwvk::kinds_ahead
