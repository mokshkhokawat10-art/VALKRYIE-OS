#pragma once

// Command history (ROADMAP 5.4): the last kCapacity submitted lines, and the
// state of walking through them with Up and Down. Pure logic, constexpr, no
// screen, like LineEditor.
//
// Walking keeps the line that was being typed: the first older() saves it as
// the draft, and newer() past the newest entry gives it back.

#include <stddef.h>

#include "lib/string_view.hpp"
#include "terminal/line_editor.hpp"

namespace valk::terminal {

class History {
public:
    static constexpr size_t kCapacity = 32;  // a power of two: the ring wraps with a mask
    static constexpr size_t kMaxLength = LineEditor::kMaxLength;
    static_assert((kCapacity & (kCapacity - 1)) == 0);

    constexpr History() = default;

    // Adds `line` as the newest entry, unless it is empty or equal to the
    // newest; the oldest entry goes when the history is full. Ends a walk.
    constexpr void add(lib::StringView line) {
        stop_browsing();
        if (line.empty() || (m_count > 0 && entry(0) == line)) {
            return;
        }
        store(m_entries[m_next], line);
        m_next = (m_next + 1) & (kCapacity - 1);
        if (m_count < kCapacity) {
            ++m_count;
        }
    }

    [[nodiscard]] constexpr size_t size() const { return m_count; }

    // Entry `age`, 0 being the newest. Precondition: age < size().
    [[nodiscard]] constexpr lib::StringView entry(size_t age) const {
        const Entry& e = m_entries[(m_next + kCapacity - 1 - age) & (kCapacity - 1)];
        return {e.m_text, e.m_size};
    }

    // One step back: `out` is the next older entry. The first step saves
    // `current`, the line being edited, as the draft. False, nothing changed,
    // at the oldest entry or with an empty history.
    [[nodiscard]] constexpr bool older(lib::StringView current, lib::StringView& out) {
        if (m_position == m_count) {
            return false;
        }
        if (m_position == 0) {
            store(m_draft, current);
        }
        ++m_position;
        out = entry(m_position - 1);
        return true;
    }

    // One step forward: `out` is the next newer entry, or the draft after the
    // newest. False when not walking.
    [[nodiscard]] constexpr bool newer(lib::StringView& out) {
        if (m_position == 0) {
            return false;
        }
        --m_position;
        out = m_position == 0 ? lib::StringView{m_draft.m_text, m_draft.m_size}
                              : entry(m_position - 1);
        return true;
    }

    [[nodiscard]] constexpr bool browsing() const { return m_position != 0; }
    constexpr void stop_browsing() { m_position = 0; }

private:
    struct Entry {
        char m_text[kMaxLength] = {};
        size_t m_size = 0;
    };

    static constexpr void store(Entry& e, lib::StringView text) {
        e.m_size = text.size() < kMaxLength ? text.size() : kMaxLength;
        for (size_t i = 0; i < e.m_size; ++i) {
            e.m_text[i] = text[i];
        }
    }

    Entry m_entries[kCapacity] = {};
    Entry m_draft = {};
    size_t m_next = 0;      // the slot the next entry goes into
    size_t m_count = 0;     // entries stored, at most kCapacity
    size_t m_position = 0;  // 0: not walking; n: entry(n - 1) is shown
};

}  // namespace valk::terminal
