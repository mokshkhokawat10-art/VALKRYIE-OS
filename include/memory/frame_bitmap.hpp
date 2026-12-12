#pragma once

// The physical frame allocator's bookkeeping (ROADMAP 4.1): one bit per 4 KiB
// frame, set when the frame is in use. Pure logic over words that the caller
// provides, constexpr, so tests/compile/ can check it; the PMM
// (memory/pmm.hpp) puts the words in physical memory and adds the locking.
//
// Frames past frame_count() inside the last word stay set for good, so a
// search never returns them.

#include <stddef.h>
#include <stdint.h>

#include "lib/span.hpp"

namespace valk::mm {

inline constexpr uint64_t kFrameSize = 4096;
inline constexpr uint64_t kFrameShift = 12;

class FrameBitmap {
public:
    static constexpr uint64_t kBitsPerWord = 64;

    [[nodiscard]] static constexpr uint64_t words_for(uint64_t frame_count) {
        return (frame_count + kBitsPerWord - 1) / kBitsPerWord;
    }

    constexpr FrameBitmap() = default;

    // Takes `words` for `frame_count` frames and marks every frame used.
    // Precondition: words.size() >= words_for(frame_count).
    constexpr void reset(lib::Span<uint64_t> words, uint64_t frame_count) {
        m_words = words.subspan(0, words_for(frame_count));
        m_frame_count = frame_count;
        m_free_count = 0;
        m_hint = 0;
        for (uint64_t& word : m_words) {
            word = ~uint64_t{0};
        }
    }

    [[nodiscard]] constexpr uint64_t frame_count() const { return m_frame_count; }
    [[nodiscard]] constexpr uint64_t free_count() const { return m_free_count; }
    [[nodiscard]] constexpr uint64_t used_count() const { return m_frame_count - m_free_count; }

    // Frames past frame_count() read as used.
    [[nodiscard]] constexpr bool is_used(uint64_t frame) const {
        return frame >= m_frame_count || (m_words[frame / kBitsPerWord] & bit(frame)) != 0;
    }

    // Marks frames [first, first + count), clipped to frame_count(). Returns
    // how many changed state.
    constexpr uint64_t mark_free(uint64_t first, uint64_t count) {
        return mark(first, count, false);
    }
    constexpr uint64_t mark_used(uint64_t first, uint64_t count) {
        return mark(first, count, true);
    }

    // Takes one free frame: the next one at or after the last allocation, then
    // from the start. False, nothing changed, if every frame is used.
    [[nodiscard]] constexpr bool allocate(uint64_t& frame) {
        if (m_free_count == 0) {
            return false;
        }
        const uint64_t word_count = m_words.size();
        const uint64_t start = m_hint / kBitsPerWord;
        for (uint64_t n = 0; n < word_count; ++n) {
            // Wraps without a division: no 64-bit division by a variable (CLAUDE.md).
            const uint64_t index = start + n < word_count ? start + n : start + n - word_count;
            const uint64_t word = m_words[index];
            if (word == ~uint64_t{0}) {
                continue;
            }
            const uint64_t candidate =
                index * kBitsPerWord + static_cast<uint64_t>(__builtin_ctzll(~word));
            static_cast<void>(mark(candidate, 1, true));
            m_hint = candidate + 1 < m_frame_count ? candidate + 1 : 0;
            frame = candidate;
            return true;
        }
        return false;  // unreachable while m_free_count is right
    }

    // Takes `count` contiguous free frames whose first frame is a multiple of
    // `align` (a power of two, in frames). False, nothing changed, if there is
    // no such run.
    [[nodiscard]] constexpr bool allocate_contiguous(uint64_t count, uint64_t align,
                                                     uint64_t& first) {
        if (count == 0 || count > m_free_count || align == 0 || (align & (align - 1)) != 0) {
            return false;
        }
        uint64_t candidate = 0;
        while (candidate < m_frame_count && count <= m_frame_count - candidate) {
            uint64_t used = candidate;
            while (used < candidate + count && !is_used(used)) {
                ++used;
            }
            if (used == candidate + count) {
                static_cast<void>(mark(candidate, count, true));
                first = candidate;
                return true;
            }
            candidate = (used + align) & ~(align - 1);  // past the used frame, aligned
        }
        return false;
    }

    enum class FreeStatus : uint8_t {
        kOk,
        kOutOfRange,    // the frame is past frame_count()
        kNotAllocated,  // the frame is already free: a double free
    };

    // Returns one frame. Nothing changes unless the status is kOk.
    [[nodiscard]] constexpr FreeStatus release(uint64_t frame) {
        if (frame >= m_frame_count) {
            return FreeStatus::kOutOfRange;
        }
        if (!is_used(frame)) {
            return FreeStatus::kNotAllocated;
        }
        static_cast<void>(mark(frame, 1, false));
        if (frame < m_hint) {
            m_hint = frame;  // keeps allocations low and the free space contiguous
        }
        return FreeStatus::kOk;
    }

private:
    [[nodiscard]] static constexpr uint64_t bit(uint64_t frame) {
        return uint64_t{1} << (frame % kBitsPerWord);
    }

    constexpr uint64_t mark(uint64_t first, uint64_t count, bool used) {
        if (first >= m_frame_count) {
            return 0;
        }
        const uint64_t end = count > m_frame_count - first ? m_frame_count : first + count;
        uint64_t changed = 0;
        uint64_t frame = first;
        while (frame < end) {
            uint64_t& word = m_words[frame / kBitsPerWord];
            if (frame % kBitsPerWord == 0 && end - frame >= kBitsPerWord) {
                // A whole word at once: regions are mostly large.
                const uint64_t target = used ? ~uint64_t{0} : 0;
                changed += static_cast<uint64_t>(__builtin_popcountll(word ^ target));
                word = target;
                frame += kBitsPerWord;
                continue;
            }
            if (((word & bit(frame)) != 0) != used) {
                word = used ? word | bit(frame) : word & ~bit(frame);
                ++changed;
            }
            ++frame;
        }
        m_free_count = used ? m_free_count - changed : m_free_count + changed;
        return changed;
    }

    lib::Span<uint64_t> m_words;
    uint64_t m_frame_count = 0;
    uint64_t m_free_count = 0;
    uint64_t m_hint = 0;  // where the next single-frame search starts
};

}  // namespace valk::mm
