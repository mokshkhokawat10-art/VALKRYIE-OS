// The File Manager (ROADMAP 9.8, include/filemanager/filemanager.hpp).
//
//   toolbar      Up, Root, New folder, New file, Rename, Delete, Refresh
//   path bar     the directory shown
//   list         its entries in name order; click selects, double click or
//                Enter opens a folder; the wheel and the arrow keys scroll
//   preview      the selected file's size, date, attributes and first lines
//   status bar   the last result, or the name being typed
//
// Keys: Up/Down/PageUp/PageDown/Home/End, a letter (the next entry starting with
// it), Enter, Backspace (parent folder), Delete, F2 (rename), F4 (new file), F5
// (refresh), F7 (new folder); while a name is typed, Enter and Esc. It starts in
// the current directory it inherited.
// The entries are read again from the file system for each frame, so the
// window needs no list of its own and shows what the shell changes too.

#include "filemanager/filemanager.hpp"

#include <stddef.h>
#include <stdint.h>

#include "apps/ui.hpp"
#include "lib/fixed_string.hpp"
#include "lib/string_view.hpp"
#include "sys/fs.hpp"
#include "sys/gui.hpp"
#include "sys/system.hpp"
#include "sys/types.hpp"

namespace valk::filemanager {

namespace {

using namespace apps::ui;

constexpr int32_t kRowHeight = 20;
constexpr size_t kMaxEntries = 4096;  // counted at most; more are not shown
constexpr int32_t kToolbarTop = 8;
constexpr int32_t kPathTop = kToolbarTop + kButtonHeight + 8;
constexpr int32_t kListTop = kPathTop + 22 + 8;
constexpr int32_t kStatusHeight = 26;
constexpr size_t kPreviewBytes = 1536;

constexpr Color kFolderText = rgb(0xF5, 0xC1, 0x4E);

enum class Mode : uint8_t { kBrowse, kNewFolder, kNewFile, kRename, kConfirmDelete };

enum ButtonId : uint8_t { kUp, kRoot, kNewFolderButton, kNewFileButton, kRenameButton,
                          kDeleteButton, kRefresh, kButtonCount };

struct State {
    Window m_window = sys::gui::kNoWindow;
    int32_t m_width = 0;
    int32_t m_height = 0;
    char m_path[sys::kMaxPath + 1] = {};
    size_t m_count = 0;
    int32_t m_selected = -1;
    size_t m_scroll = 0;
    Mode m_mode = Mode::kBrowse;
    LineInput<sys::kMaxName> m_input;
    lib::FixedString<96> m_message;
    bool m_message_error = false;
    int32_t m_hot = -1;
    ClickTracker m_clicks;
    Button m_buttons[kButtonCount] = {{{}, "Up"},       {{}, "Root"},   {{}, "New folder"},
                                      {{}, "New file"}, {{}, "Rename"}, {{}, "Delete"},
                                      {{}, "Refresh"}};
};

// One window at a time (see the header). The flag is taken atomically.
constinit State state;
constinit bool running = false;

// ---- Paths ---------------------------------------------------------------------------

[[nodiscard]] lib::StringView path() {
    return view_of(state.m_path, sizeof(state.m_path));
}

// `dir`/`name` into `out`; false if too long.
[[nodiscard]] bool join(lib::StringView dir, lib::StringView name,
                        char (&out)[sys::kMaxPath + 1]) {
    size_t size = 0;
    const auto put = [&](lib::StringView part) {
        for (const char c : part) {
            if (size >= sys::kMaxPath) {
                return false;
            }
            out[size++] = c;
        }
        return true;
    };
    const bool ok = put(dir) && (dir == "/" || put("/")) && put(name);
    out[size] = '\0';
    return ok;
}

void set_path(lib::StringView text) {
    sys::copy_string(text, state.m_path);
}

// The last component of the path shown ("" at the root).
[[nodiscard]] lib::StringView last_component() {
    const lib::StringView p = path();
    for (size_t i = p.size(); i > 0; --i) {
        if (p[i - 1] == '/') {
            return p.substr(i, p.size() - i);
        }
    }
    return p;
}

// ---- Entries -------------------------------------------------------------------------

// Entry `index` of the directory shown.
[[nodiscard]] bool entry(size_t index, sys::DirEntry& out) {
    sys::Handle handle = 0;
    if (sys::open(path(), sys::kOpenRead, handle) != sys::Status::kOk) {
        return false;
    }
    const bool found = sys::read_dir(handle, index, out) == sys::Status::kOk;
    static_cast<void>(sys::close(handle));
    return found;
}

void set_message(bool error, lib::StringView what, lib::StringView subject = {},
                 sys::Status status = sys::Status::kOk) {
    state.m_message_error = error;
    if (status != sys::Status::kOk) {
        state.m_message.format("%s %s: %s", what, subject, sys::status_name(status));
    } else if (!subject.empty()) {
        state.m_message.format("%s %s", what, subject);
    } else {
        state.m_message.format("%s", what);
    }
}

// Counts the entries again and keeps the selection in range.
void refresh() {
    state.m_count = 0;
    sys::Handle handle = 0;
    if (const sys::Status status = sys::open(path(), sys::kOpenRead, handle);
        status != sys::Status::kOk) {
        set_message(true, "Cannot open", path(), status);
    } else {
        sys::DirEntry entry_info;
        while (state.m_count < kMaxEntries &&
               sys::read_dir(handle, state.m_count, entry_info) == sys::Status::kOk) {
            ++state.m_count;
        }
        static_cast<void>(sys::close(handle));
    }
    if (state.m_selected >= static_cast<int32_t>(state.m_count)) {
        state.m_selected = static_cast<int32_t>(state.m_count) - 1;
    }
    if (state.m_selected < 0 && state.m_count > 0) {
        state.m_selected = 0;
    }
}

// Selects the entry called `name`, if there is one.
void select_named(lib::StringView name) {
    for (size_t i = 0; i < state.m_count; ++i) {
        sys::DirEntry e;
        if (entry(i, e) && view_of(e.m_name, sizeof(e.m_name)) == name) {
            state.m_selected = static_cast<int32_t>(i);
            return;
        }
    }
}

void go_to(lib::StringView directory) {
    set_path(directory);
    state.m_selected = -1;
    state.m_scroll = 0;
    refresh();
    state.m_message_error = false;
    state.m_message.format("%u entries", state.m_count);
}

void go_up() {
    const lib::StringView p = path();
    if (p == "/") {
        return;
    }
    char child[sys::kMaxName + 1] = {};
    sys::copy_string(last_component(), child);
    size_t cut = p.size();
    while (cut > 0 && p[cut - 1] != '/') {
        --cut;
    }
    const size_t keep = cut > 1 ? cut - 1 : 1;  // "/a/b" -> "/a", "/a" -> "/"
    char parent[sys::kMaxPath + 1] = {};
    sys::copy_string(p.substr(0, keep), parent);
    go_to(view_of(parent, sizeof(parent)));
    select_named(view_of(child, sizeof(child)));
}

// The selected entry's name and full path; false without a selection.
[[nodiscard]] bool selected(sys::DirEntry& e, char (&full)[sys::kMaxPath + 1]) {
    if (state.m_selected < 0 || !entry(static_cast<size_t>(state.m_selected), e)) {
        return false;
    }
    return join(path(), view_of(e.m_name, sizeof(e.m_name)), full);
}

void open_selected() {
    sys::DirEntry e;
    char full[sys::kMaxPath + 1] = {};
    if (!selected(e, full)) {
        return;
    }
    if (e.m_type == sys::FileType::kDirectory) {
        go_to(view_of(full, sizeof(full)));
    } else {
        set_message(false, "File", view_of(e.m_name, sizeof(e.m_name)));
    }
}

void start_input(Mode mode) {
    state.m_input.clear();
    if (mode == Mode::kRename || mode == Mode::kConfirmDelete) {
        sys::DirEntry e;
        char full[sys::kMaxPath + 1] = {};
        if (!selected(e, full)) {
            set_message(true, "Select an entry first");
            return;
        }
        if (mode == Mode::kRename) {
            for (const char c : view_of(e.m_name, sizeof(e.m_name))) {
                sys::gui::Event typed;
                typed.m_key = sys::gui::Key::kCharacter;
                typed.m_character = c;
                static_cast<void>(state.m_input.key(typed));
            }
        }
    }
    state.m_mode = mode;
}

// Enter while a name is typed, or on a delete question.
void finish_input() {
    const Mode mode = state.m_mode;
    state.m_mode = Mode::kBrowse;
    char target[sys::kMaxPath + 1] = {};
    if (mode != Mode::kConfirmDelete &&
        (state.m_input.empty() || !join(path(), state.m_input.view(), target))) {
        set_message(true, "No name, or the name is too long");
        return;
    }
    sys::DirEntry e;
    char current[sys::kMaxPath + 1] = {};
    sys::Status status = sys::Status::kOk;
    switch (mode) {
    case Mode::kNewFolder:
        status = sys::make_directory(view_of(target, sizeof(target)));
        if (status == sys::Status::kOk) {
            set_message(false, "Created folder", state.m_input.view());
        }
        break;
    case Mode::kNewFile:
        status = sys::create_file(view_of(target, sizeof(target)));
        if (status == sys::Status::kOk) {
            set_message(false, "Created file", state.m_input.view());
        }
        break;
    case Mode::kRename:
        if (!selected(e, current)) {
            return;
        }
        status = sys::rename(view_of(current, sizeof(current)), view_of(target, sizeof(target)));
        if (status == sys::Status::kOk) {
            set_message(false, "Renamed to", state.m_input.view());
        }
        break;
    case Mode::kConfirmDelete:
        if (!selected(e, current)) {
            return;
        }
        status = sys::remove(view_of(current, sizeof(current)));
        if (status == sys::Status::kOk) {
            set_message(false, "Deleted", view_of(e.m_name, sizeof(e.m_name)));
        }
        break;
    case Mode::kBrowse:
        return;
    }
    if (status != sys::Status::kOk) {
        set_message(true, "Failed:", mode == Mode::kConfirmDelete || mode == Mode::kRename
                                         ? view_of(e.m_name, sizeof(e.m_name))
                                         : state.m_input.view(),
                    status);
    }
    refresh();
    if (status == sys::Status::kOk && mode != Mode::kConfirmDelete) {
        select_named(state.m_input.view());
    }
}

// ---- Layout and drawing --------------------------------------------------------------

[[nodiscard]] Rect list_rect() {
    const int32_t width = (state.m_width - 3 * kMargin) * 3 / 5;
    return Rect{kMargin, kListTop, width, state.m_height - kListTop - kStatusHeight - 8};
}

[[nodiscard]] Rect preview_rect() {
    const Rect list = list_rect();
    const int32_t x = list.m_x + list.m_width + kMargin;
    return Rect{x, kListTop, state.m_width - kMargin - x, list.m_height};
}

[[nodiscard]] size_t visible_rows() {
    const int32_t rows = (list_rect().m_height - 4) / kRowHeight;
    return rows > 0 ? static_cast<size_t>(rows) : 1;
}

void keep_selection_visible() {
    if (state.m_selected < 0) {
        return;
    }
    const auto sel = static_cast<size_t>(state.m_selected);
    if (sel < state.m_scroll) {
        state.m_scroll = sel;
    } else if (sel >= state.m_scroll + visible_rows()) {
        state.m_scroll = sel + 1 - visible_rows();
    }
}

void draw_list() {
    const Rect list = list_rect();
    panel(state.m_window, list);
    sys::Handle handle = 0;
    if (sys::open(path(), sys::kOpenRead, handle) != sys::Status::kOk) {
        return;
    }
    const size_t rows = visible_rows();
    for (size_t row = 0; row < rows && state.m_scroll + row < state.m_count; ++row) {
        const size_t index = state.m_scroll + row;
        sys::DirEntry e;
        if (sys::read_dir(handle, index, e) != sys::Status::kOk) {
            break;
        }
        const int32_t y = list.m_y + 2 + static_cast<int32_t>(row) * kRowHeight;
        const Rect row_rect{list.m_x + 2, y, list.m_width - 4, kRowHeight};
        if (static_cast<int32_t>(index) == state.m_selected) {
            fill(state.m_window, row_rect, kSelection);
        }
        const bool folder = e.m_type == sys::FileType::kDirectory;
        drawn(sys::gui::draw_icon(state.m_window,
                                  folder ? sys::gui::Icon::kFolder : sys::gui::Icon::kFile,
                                  row_rect.m_x + 4, y + 2, 16));
        lib::FixedString<24> size;
        if (folder) {
            size.format("folder");
        } else if (e.m_size < 10 * 1024) {
            size.format("%u B", e.m_size);
        } else {
            size.format("%u KiB", e.m_size >> 10);
        }
        const int32_t size_x = row_rect.m_x + row_rect.m_width - text_width(size.view()) - 6;
        const lib::StringView name = view_of(e.m_name, sizeof(e.m_name));
        text(state.m_window, row_rect.m_x + 26, y + 2, fit(name, size_x - row_rect.m_x - 32),
             folder ? kFolderText : kText);
        text(state.m_window, size_x, y + 2, size.view(), kDim);
    }
    static_cast<void>(sys::close(handle));
    if (state.m_count == 0) {
        text(state.m_window, list.m_x + 10, list.m_y + 8, "(empty folder)", kDim);
    }
}

void draw_preview() {
    const Rect area = preview_rect();
    panel(state.m_window, area);
    const int32_t x = area.m_x + 8;
    int32_t y = area.m_y + 6;
    const int32_t width = area.m_width - 16;
    sys::DirEntry e;
    char full[sys::kMaxPath + 1] = {};
    if (!selected(e, full)) {
        text(state.m_window, x, y, "Nothing selected", kDim);
        return;
    }
    const lib::StringView name = view_of(e.m_name, sizeof(e.m_name));
    text(state.m_window, x, y, fit(name, width), kText);
    y += kLine;
    sys::FileStat info;
    if (sys::stat(view_of(full, sizeof(full)), info) != sys::Status::kOk) {
        text(state.m_window, x, y, "No information", kDim);
        return;
    }
    lib::FixedString<64> line;
    const bool folder = info.m_type == sys::FileType::kDirectory;
    if (folder) {
        line.format("Folder, %u entries", info.m_size);
    } else {
        line.format("File, %u bytes", info.m_size);
    }
    text(state.m_window, x, y, fit(line.view(), width), kDim);
    y += kLine;
    if (info.m_has_times && info.m_modified.m_year != 0) {
        line.format("Modified %04u-%02u-%02u %02u:%02u", info.m_modified.m_year,
                    info.m_modified.m_month, info.m_modified.m_day, info.m_modified.m_hour,
                    info.m_modified.m_minute);
        text(state.m_window, x, y, fit(line.view(), width), kDim);
        y += kLine;
    }
    line.format("On %s%s%s%s", view_of(info.m_fs_type, sizeof(info.m_fs_type)),
                info.m_read_only ? ", read-only mount" : "",
                (info.m_attributes & sys::kAttrReadOnly) != 0 ? ", read-only" : "",
                (info.m_attributes & sys::kAttrHidden) != 0 ? ", hidden" : "");
    text(state.m_window, x, y, fit(line.view(), width), kDim);
    y += kLine + 4;
    if (folder) {
        return;
    }
    drawn(sys::gui::draw_line(state.m_window, x, y - 3, x + width, y - 3, kPanelEdge));
    // The first lines, as text: other bytes show as '.'.
    sys::Handle handle = 0;
    if (sys::open(view_of(full, sizeof(full)), sys::kOpenRead, handle) != sys::Status::kOk) {
        return;
    }
    const auto columns = static_cast<size_t>(width / kGlyphWidth);
    char row[96] = {};
    size_t used = 0;
    size_t total = 0;
    const auto flush = [&]() {
        if (y + kGlyphHeight <= area.m_y + area.m_height - 4) {
            text(state.m_window, x, y, lib::StringView{row, used}, kText);
        }
        y += kGlyphHeight + 2;
        used = 0;
    };
    char chunk[128];
    while (total < kPreviewBytes && y + kGlyphHeight <= area.m_y + area.m_height - 4) {
        size_t got = 0;
        if (sys::read(handle, lib::Span<char>{chunk, sizeof(chunk)}, got) != sys::Status::kOk ||
            got == 0) {
            break;
        }
        for (size_t i = 0; i < got && total < kPreviewBytes; ++i, ++total) {
            const char c = chunk[i];
            if (c == '\n') {
                flush();
            } else if (c != '\r') {
                if (used < columns && used < sizeof(row)) {
                    row[used++] = c >= ' ' && c <= '~' ? c : '.';
                }
            }
        }
    }
    if (used > 0) {
        flush();
    }
    static_cast<void>(sys::close(handle));
}

void draw_status() {
    const Rect bar{0, state.m_height - kStatusHeight, state.m_width, kStatusHeight};
    fill(state.m_window, bar, kPanel);
    drawn(sys::gui::draw_line(state.m_window, 0, bar.m_y, state.m_width, bar.m_y, kPanelEdge));
    const int32_t y = bar.m_y + (kStatusHeight - kGlyphHeight) / 2;
    lib::FixedString<128> line;
    switch (state.m_mode) {
    case Mode::kBrowse:
        text(state.m_window, kMargin, y, fit(state.m_message.view(), state.m_width - 2 * kMargin),
             state.m_message_error ? kError : kDim);
        return;
    case Mode::kNewFolder:
        line.format("New folder name: %s_   (Enter: create, Esc: cancel)", state.m_input.view());
        break;
    case Mode::kNewFile:
        line.format("New file name: %s_   (Enter: create, Esc: cancel)", state.m_input.view());
        break;
    case Mode::kRename:
        line.format("Rename to: %s_   (Enter: rename, Esc: cancel)", state.m_input.view());
        break;
    case Mode::kConfirmDelete: {
        sys::DirEntry e;
        char full[sys::kMaxPath + 1] = {};
        if (selected(e, full)) {
            line.format("Delete %s? Enter: delete, Esc: keep",
                        view_of(e.m_name, sizeof(e.m_name)));
        }
        break;
    }
    }
    text(state.m_window, kMargin, y, fit(line.view(), state.m_width - 2 * kMargin), kAccentHover);
}

void redraw() {
    if (sys::gui::client_size(state.m_window, state.m_width, state.m_height) !=
        sys::Status::kOk) {
        return;
    }
    fill(state.m_window, Rect{0, 0, state.m_width, state.m_height}, kBackground);
    lay_out_buttons(state.m_buttons, kMargin, kToolbarTop);
    for (size_t i = 0; i < kButtonCount; ++i) {
        draw_button(state.m_window, state.m_buttons[i], static_cast<int32_t>(i) == state.m_hot);
    }
    const Rect bar{kMargin, kPathTop, state.m_width - 2 * kMargin, 22};
    panel(state.m_window, bar);
    text(state.m_window, bar.m_x + 6, bar.m_y + 3, "Path", kDim);
    text(state.m_window, bar.m_x + 6 + 6 * kGlyphWidth, bar.m_y + 3,
         fit(path(), bar.m_width - 12 - 6 * kGlyphWidth), kText);
    keep_selection_visible();
    draw_list();
    draw_preview();
    draw_status();
    drawn(sys::gui::present(state.m_window));
}

// ---- Input ---------------------------------------------------------------------------

void move_selection(int32_t delta) {
    if (state.m_count == 0) {
        return;
    }
    int32_t next = state.m_selected + delta;
    const auto last = static_cast<int32_t>(state.m_count) - 1;
    next = next < 0 ? 0 : (next > last ? last : next);
    state.m_selected = next;
}

void press_button(int32_t button) {
    switch (button) {
    case kUp:
        go_up();
        break;
    case kRoot:
        go_to("/");
        break;
    case kNewFolderButton:
        start_input(Mode::kNewFolder);
        break;
    case kNewFileButton:
        start_input(Mode::kNewFile);
        break;
    case kRenameButton:
        start_input(Mode::kRename);
        break;
    case kDeleteButton:
        start_input(Mode::kConfirmDelete);
        break;
    case kRefresh:
        refresh();
        set_message(false, "Refreshed");
        break;
    default:
        break;
    }
}

[[nodiscard]] constexpr char lower(char c) {
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

// Type-ahead: the next entry after the selection whose name starts with `letter`,
// case ignored, wrapping around. True if the selection moved.
[[nodiscard]] bool select_by_letter(char letter) {
    if (state.m_count == 0) {
        return false;
    }
    const size_t start = state.m_selected < 0 ? 0 : static_cast<size_t>(state.m_selected) + 1;
    for (size_t step = 0; step < state.m_count; ++step) {
        const size_t index = (start + step) % state.m_count;
        sys::DirEntry e;
        if (entry(index, e) && lower(e.m_name[0]) == lower(letter)) {
            state.m_selected = static_cast<int32_t>(index);
            return true;
        }
    }
    return false;
}

// A key press; true if the window must be drawn again.
[[nodiscard]] bool handle_key(const sys::gui::Event& event) {
    using sys::gui::Key;
    if (state.m_mode != Mode::kBrowse) {
        if (event.m_key == Key::kEnter) {
            finish_input();
            return true;
        }
        if (event.m_key == Key::kEscape) {
            state.m_mode = Mode::kBrowse;
            set_message(false, "Cancelled");
            return true;
        }
        return state.m_mode != Mode::kConfirmDelete && state.m_input.key(event);
    }
    const auto page = static_cast<int32_t>(visible_rows());
    switch (event.m_key) {
    case Key::kUp:
        move_selection(-1);
        return true;
    case Key::kDown:
        move_selection(1);
        return true;
    case Key::kPageUp:
        move_selection(-page);
        return true;
    case Key::kPageDown:
        move_selection(page);
        return true;
    case Key::kHome:
        move_selection(-static_cast<int32_t>(state.m_count));
        return true;
    case Key::kEnd:
        move_selection(static_cast<int32_t>(state.m_count));
        return true;
    case Key::kEnter:
        open_selected();
        return true;
    case Key::kBackspace:
        go_up();
        return true;
    case Key::kDelete:
        start_input(Mode::kConfirmDelete);
        return true;
    case Key::kF2:
        start_input(Mode::kRename);
        return true;
    case Key::kF5:
        refresh();
        set_message(false, "Refreshed");
        return true;
    case Key::kF4:
        start_input(Mode::kNewFile);
        return true;
    case Key::kF7:
        start_input(Mode::kNewFolder);
        return true;
    case Key::kCharacter:
        return select_by_letter(event.m_character);
    default:
        return false;
    }
}

// The list row under (x, y), or -1.
[[nodiscard]] int32_t row_at(int32_t x, int32_t y) {
    const Rect list = list_rect();
    if (!inside(list, x, y)) {
        return -1;
    }
    const int32_t row = (y - list.m_y - 2) / kRowHeight;
    const size_t index = state.m_scroll + static_cast<size_t>(row < 0 ? 0 : row);
    return index < state.m_count ? static_cast<int32_t>(index) : -1;
}

void run_window() {
    // The current directory this process inherited: the shell's for `run
    // filemanager`, "/" from the desktop (ROADMAP 9.8).
    char start[sys::kMaxPath + 1] = {};
    size_t length = 0;
    if (sys::current_directory(lib::Span<char>{start, sizeof(start)}, length) ==
            sys::Status::kOk &&
        length > 0) {
        go_to(lib::StringView{start, length});
    } else {
        go_to("/");
    }
    set_message(false, "Enter opens, Backspace goes up, F2 renames, F4 new file, F7 new folder.");
    redraw();
    for (;;) {
        sys::gui::Event event;
        if (sys::gui::wait_event(state.m_window, event) != sys::Status::kOk) {
            return;  // the window is gone
        }
        bool dirty = false;
        switch (event.m_type) {
        case sys::gui::EventType::kClose:
            drawn(sys::gui::destroy_window(state.m_window));
            return;
        case sys::gui::EventType::kResize:
            dirty = true;
            break;
        case sys::gui::EventType::kKey:
            dirty = event.m_pressed && handle_key(event);
            break;
        case sys::gui::EventType::kMouseMove: {
            const int32_t hot = button_at(state.m_buttons, event.m_x, event.m_y);
            dirty = hot != state.m_hot;
            state.m_hot = hot;
            break;
        }
        case sys::gui::EventType::kMouseDown: {
            if (event.m_button != sys::gui::kButtonLeft) {
                break;
            }
            const int32_t button = button_at(state.m_buttons, event.m_x, event.m_y);
            if (button >= 0) {
                state.m_mode = Mode::kBrowse;
                press_button(button);
                dirty = true;
                break;
            }
            const int32_t row = row_at(event.m_x, event.m_y);
            if (row >= 0) {
                state.m_selected = row;
                if (state.m_clicks.press(row, sys::uptime_ms())) {
                    open_selected();
                }
                dirty = true;
            }
            break;
        }
        case sys::gui::EventType::kMouseWheel: {
            const int32_t delta = event.m_wheel > 0 ? 3 : -3;
            const int32_t limit = static_cast<int32_t>(state.m_count) -
                                  static_cast<int32_t>(visible_rows());
            int32_t scroll = static_cast<int32_t>(state.m_scroll) + delta;
            scroll = scroll > limit ? limit : scroll;
            scroll = scroll < 0 ? 0 : scroll;
            state.m_scroll = static_cast<size_t>(scroll);
            if (state.m_selected >= 0 &&
                (static_cast<size_t>(state.m_selected) < state.m_scroll ||
                 static_cast<size_t>(state.m_selected) >= state.m_scroll + visible_rows())) {
                state.m_selected = static_cast<int32_t>(state.m_scroll);
            }
            dirty = true;
            break;
        }
        case sys::gui::EventType::kFocusOut:
            dirty = state.m_hot >= 0;
            state.m_hot = -1;
            break;
        default:
            break;
        }
        if (dirty) {
            redraw();
        }
    }
}

}  // namespace

void main(void*) {
    if (__atomic_exchange_n(&running, true, __ATOMIC_ACQ_REL)) {
        return;  // one window at a time
    }
    // Fresh state, field by field: a State temporary would not fit the stack rule.
    state.m_selected = -1;
    state.m_scroll = 0;
    state.m_mode = Mode::kBrowse;
    state.m_input.clear();
    state.m_hot = -1;
    state.m_clicks = ClickTracker{};
    sys::gui::WindowSpec spec;
    sys::copy_string("File Manager", spec.m_title);
    spec.m_width = 680;
    spec.m_height = 440;
    spec.m_flags = sys::gui::kClosable | sys::gui::kMinimizable | sys::gui::kResizable;
    spec.m_background = kBackground;
    spec.m_icon = sys::gui::Icon::kFolder;
    if (sys::gui::create_window(spec, state.m_window) == sys::Status::kOk) {
        run_window();
    }
    __atomic_store_n(&running, false, __ATOMIC_RELEASE);
}

}  // namespace valk::filemanager
