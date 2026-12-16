// FAT32 files and directories as fs::Node (ROADMAP 9.4, fs/fat32.hpp): file
// data over cluster chains, and directory entries with long names; since
// 9.5 metadata, attributes, rename and move. The volume's own work (FAT,
// clusters, slots, the sector cache) is in volume.cpp.

#include <stddef.h>
#include <stdint.h>

#include "core/assert.hpp"
#include "fat32_internal.hpp"
#include "fs/fat32_format.hpp"
#include "fs/node.hpp"
#include "fs/path.hpp"
#include "lib/bytes.hpp"
#include "lib/span.hpp"
#include "lib/string_view.hpp"
#include "storage/io.hpp"

namespace valk::fs::fat32::detail {

namespace io = storage::io;

namespace {

[[nodiscard]] size_t min_size(size_t a, size_t b) {
    return a < b ? a : b;
}

// The clusters `bytes` of file data take.
[[nodiscard]] uint32_t clusters_for(const BootSector& boot, uint64_t bytes) {
    return static_cast<uint32_t>((bytes + boot.cluster_bytes() - 1) >> boot.m_cluster_shift);
}

// A short entry: name, attributes, first cluster, size 0, stamped now.
void make_short_entry(uint8_t (&entry)[kEntryBytes], const uint8_t (&name)[kShortNameBytes],
                      uint8_t attributes, uint32_t cluster, uint16_t date, uint16_t time,
                      uint8_t tenths) {
    lib::fill_bytes(entry, 0, kEntryBytes);
    memcpy(entry, name, kShortNameBytes);
    entry[kOffAttributes] = attributes;
    entry[kOffCreateTenths] = tenths;
    store16(entry, kOffCreateTime, time);
    store16(entry, kOffCreateDate, date);
    store16(entry, kOffAccessDate, date);
    store16(entry, kOffWriteTime, time);
    store16(entry, kOffWriteDate, date);
    set_entry_first_cluster(entry, cluster);
}

// FAT's attribute bits as the VFS's, and back (fs/node.hpp).
[[nodiscard]] uint32_t to_vfs(uint8_t fat) {
    uint32_t out = 0;
    out |= (fat & kAttrReadOnly) != 0 ? kAttributeReadOnly : 0;
    out |= (fat & kAttrHidden) != 0 ? kAttributeHidden : 0;
    out |= (fat & kAttrSystem) != 0 ? kAttributeSystem : 0;
    out |= (fat & kAttrArchive) != 0 ? kAttributeArchive : 0;
    return out;
}

[[nodiscard]] uint8_t to_fat(uint32_t vfs) {
    uint8_t out = 0;
    out |= (vfs & kAttributeReadOnly) != 0 ? kAttrReadOnly : 0;
    out |= (vfs & kAttributeHidden) != 0 ? kAttrHidden : 0;
    out |= (vfs & kAttributeSystem) != 0 ? kAttrSystem : 0;
    out |= (vfs & kAttributeArchive) != 0 ? kAttrArchive : 0;
    return out;
}

}  // namespace

FatNode::FatNode(Volume& volume, uint32_t root_cluster, uint64_t id)
    : m_volume(volume), m_id(id), m_directory(true), m_first_cluster(root_cluster),
      m_attributes(kAttrDirectory) {}

FatNode::FatNode(Volume& volume, FatNode& parent, const Entry& entry, uint64_t id)
    : m_volume(volume), m_parent(&parent), m_id(id), m_directory(entry.is_directory()),
      m_first_cluster(entry_first_cluster(entry.raw())),
      m_file_size(entry.is_directory() ? 0 : load32(entry.raw(), kOffFileSize)),
      m_attributes(entry.m_raw[kOffAttributes]), m_slot(entry.m_slot),
      m_first_slot(entry.m_first_slot), m_entry_lba(entry.m_lba), m_entry_offset(entry.m_offset) {
    m_name_length = entry.m_name_length;
    for (size_t i = 0; i < m_name_length; ++i) {
        m_name[i] = entry.m_name[i];
    }
    take_entry(entry.m_raw);
}

FileSystem* FatNode::file_system() const {
    return &m_volume;
}

uint64_t FatNode::size() const {
    if (!m_directory) {
        return m_file_size;
    }
    if (!m_entry_count_valid && !m_deleted) {
        ScanPosition position;
        Entry entry;
        uint64_t count = 0;
        Status status = m_volume.scan(m_first_cluster, position, entry);
        while (status == Status::kOk) {
            ++count;
            status = m_volume.scan(m_first_cluster, position, entry);
        }
        m_entry_count = count;
        // Cut short by an error: counted again the next time.
        m_entry_count_valid = status == Status::kNotFound;
    }
    return m_entry_count;
}

void FatNode::directory_changed() {
    m_list_valid = false;
    m_entry_count_valid = false;
    m_chain_checked = false;  // the directory may have grown
}

void FatNode::mark_deleted() {
    m_deleted = true;
    unlink();
}

void FatNode::unlink() {
    if (m_parent != nullptr) {
        FatNode** link = &m_parent->m_first_child;
        while (*link != nullptr && *link != this) {
            link = &(*link)->m_next_sibling;
        }
        if (*link == this) {
            *link = m_next_sibling;
        }
    }
    m_parent = nullptr;
    m_next_sibling = nullptr;
}

void FatNode::move_to(FatNode& parent) {
    unlink();
    m_parent = &parent;
    m_next_sibling = parent.m_first_child;
    parent.m_first_child = this;
}

void FatNode::take_entry(const uint8_t (&raw)[kEntryBytes]) {
    const lib::Span<const uint8_t> entry{raw, kEntryBytes};
    m_attributes = raw[kOffAttributes];
    m_create_tenths = raw[kOffCreateTenths];
    m_create_time = load16(entry, kOffCreateTime);
    m_create_date = load16(entry, kOffCreateDate);
    m_write_time = load16(entry, kOffWriteTime);
    m_write_date = load16(entry, kOffWriteDate);
    m_access_date = load16(entry, kOffAccessDate);
}

// ---- Metadata and attributes (ROADMAP 9.5) --------------------------------------------

uint32_t FatNode::attributes() const {
    return to_vfs(m_attributes);
}

Status FatNode::metadata(Metadata& out) const {
    if (m_deleted) {
        return Status::kNotFound;
    }
    out = Metadata{};
    out.m_type = type();
    out.m_size = size();
    out.m_id = m_id;
    out.m_attributes = attributes();
    out.m_created = decode_date_time(m_create_date, m_create_time, m_create_tenths);
    out.m_modified = decode_date_time(m_write_date, m_write_time, 0);
    out.m_accessed = decode_date_time(m_access_date, 0, 0);
    return Status::kOk;
}

Status FatNode::set_attributes(uint32_t attributes) {
    if (m_deleted) {
        return Status::kNotFound;
    }
    if (m_parent == nullptr || (attributes & ~kSettableAttributes) != 0) {
        return Status::kNotSupported;  // the root has no entry to keep them
    }
    if (!m_volume.writable()) {
        return Status::kReadOnly;
    }
    io::DeviceGuard guard;
    if (guard.acquire(m_volume.m_device) != io::Status::kOk) {
        return Status::kBusy;
    }
    uint8_t entry[kEntryBytes] = {};
    if (const Status status = m_volume.read_entry(m_entry_lba, m_entry_offset, entry);
        status != Status::kOk) {
        return status;
    }
    if (!live_entry(entry)) {
        return m_volume.corrupt("directory entry changed under a file", m_first_cluster,
                                Link::kEnd);
    }
    // The directory and volume bits are the entry's kind, not attributes.
    entry[kOffAttributes] = static_cast<uint8_t>(
        (entry[kOffAttributes] & (kAttrDirectory | kAttrVolumeId)) | to_fat(attributes));
    if (const Status status = m_volume.write_entry(m_entry_lba, m_entry_offset, entry);
        status != Status::kOk) {
        return status;
    }
    take_entry(entry);
    return m_volume.commit();
}

// ---- Chains -------------------------------------------------------------------------------

Status FatNode::check_chain() {
    if (m_chain_checked) {
        return Status::kOk;
    }
    ChainInfo chain;
    const Status status =
        m_directory ? m_volume.walk_chain(m_first_cluster, 0, m_volume.max_directory_clusters(),
                                          chain)
                    : m_volume.walk_chain(m_first_cluster,
                                          clusters_for(m_volume.m_boot, m_file_size), 0, chain);
    if (status != Status::kOk) {
        return status;
    }
    m_chain_checked = true;
    m_chain_length = chain.m_clusters;
    m_last_cluster = chain.m_last_cluster;
    m_cursor_index = 0;
    m_cursor_cluster = m_first_cluster;
    return Status::kOk;
}

Status FatNode::cluster_at(uint32_t index, uint32_t& cluster) {
    VALK_ASSERT(m_chain_checked && index < m_chain_length, "fat32: cluster index past the chain");
    if (index == m_chain_length - 1) {
        cluster = m_last_cluster;
        return Status::kOk;
    }
    uint32_t at = 0;
    uint32_t current = m_first_cluster;
    if (m_cursor_cluster != kNoCluster && m_cursor_index <= index) {
        at = m_cursor_index;
        current = m_cursor_cluster;
    }
    while (at < index) {
        uint32_t next = 0;
        Link link = Link::kEnd;
        if (const Status status = m_volume.next_link(current, next, link); status != Status::kOk) {
            return status;
        }
        if (link != Link::kNext) {
            m_chain_checked = false;
            return m_volume.corrupt("chain changed under a file", current, link);
        }
        current = next;
        ++at;
    }
    m_cursor_index = index;
    m_cursor_cluster = current;
    cluster = current;
    return Status::kOk;
}

// ---- Files --------------------------------------------------------------------------------

Status FatNode::read(uint64_t offset, lib::Span<char> out, size_t& count) {
    count = 0;
    if (m_directory) {
        return Status::kIsDirectory;
    }
    if (m_deleted) {
        return Status::kNotFound;
    }
    if (offset >= m_file_size || out.empty()) {
        return Status::kOk;
    }
    if (const Status status = check_chain(); status != Status::kOk) {
        return status;
    }
    const BootSector& boot = m_volume.m_boot;
    const uint32_t shift = boot.m_sector_shift;
    const uint32_t sector_bytes = boot.m_bytes_per_sector;
    const size_t want = min_size(out.size(), static_cast<size_t>(m_file_size - offset));
    size_t done = 0;
    while (done < want) {
        const uint64_t position = offset + done;
        uint32_t cluster = kNoCluster;
        if (const Status status =
                cluster_at(static_cast<uint32_t>(position >> boot.m_cluster_shift), cluster);
            status != Status::kOk) {
            return status;
        }
        const uint32_t in_cluster = static_cast<uint32_t>(position & (boot.cluster_bytes() - 1));
        const uint32_t first_sector = in_cluster >> shift;
        const uint32_t within = in_cluster & (sector_bytes - 1);
        const size_t left = want - done;
        size_t sectors = (within + left + sector_bytes - 1) >> shift;
        sectors = min_size(sectors, boot.m_sectors_per_cluster - first_sector);
        sectors = min_size(sectors, kTransferBytes >> shift);
        const size_t bytes = sectors << shift;
        if (const Status status = m_volume.read_sectors(
                cluster_sector(boot, cluster) + first_sector, static_cast<uint32_t>(sectors),
                lib::Span<uint8_t>{m_volume.m_transfer, bytes});
            status != Status::kOk) {
            count = done;
            return status;
        }
        const size_t piece = min_size(left, bytes - within);
        memcpy(out.data() + done, m_volume.m_transfer + within, piece);
        done += piece;
    }
    count = done;
    return Status::kOk;
}

namespace {

// Writes `data` at `offset` of `node`, whose chain covers the range.
Status write_range(FatNode& node, uint64_t offset, lib::StringView data) {
    Volume& volume = node.m_volume;
    const BootSector& boot = volume.m_boot;
    const uint32_t shift = boot.m_sector_shift;
    const uint32_t sector_bytes = boot.m_bytes_per_sector;
    size_t done = 0;
    while (done < data.size()) {
        const uint64_t position = offset + done;
        uint32_t cluster = kNoCluster;
        if (const Status status =
                node.cluster_at(static_cast<uint32_t>(position >> boot.m_cluster_shift), cluster);
            status != Status::kOk) {
            return status;
        }
        const uint32_t in_cluster = static_cast<uint32_t>(position & (boot.cluster_bytes() - 1));
        const uint32_t first_sector = in_cluster >> shift;
        const uint32_t within = in_cluster & (sector_bytes - 1);
        const size_t left = data.size() - done;
        size_t sectors = (within + left + sector_bytes - 1) >> shift;
        sectors = min_size(sectors, boot.m_sectors_per_cluster - first_sector);
        sectors = min_size(sectors, kTransferBytes >> shift);
        const size_t bytes = sectors << shift;
        const size_t piece = min_size(left, bytes - within);
        const uint64_t lba = cluster_sector(boot, cluster) + first_sector;
        // A partly covered first or last sector keeps the bytes around the piece.
        if (within != 0 || ((within + piece) & (sector_bytes - 1)) != 0) {
            if (const Status status = volume.read_sectors(
                    lba, static_cast<uint32_t>(sectors),
                    lib::Span<uint8_t>{volume.m_transfer, bytes});
                status != Status::kOk) {
                return status;
            }
        }
        memcpy(volume.m_transfer + within, data.data() + done, piece);
        if (const Status status =
                volume.write_data(lba, static_cast<uint32_t>(sectors),
                                  lib::Span<const uint8_t>{volume.m_transfer, bytes});
            status != Status::kOk) {
            return status;
        }
        done += piece;
    }
    return Status::kOk;
}

// The node's short entry with its size, first cluster and write time now.
Status store_entry(FatNode& node) {
    Volume& volume = node.m_volume;
    uint8_t entry[kEntryBytes] = {};
    if (const Status status = volume.read_entry(node.m_entry_lba, node.m_entry_offset, entry);
        status != Status::kOk) {
        return status;
    }
    if (!live_entry(entry)) {
        return volume.corrupt("directory entry changed under a file", node.m_first_cluster,
                              Link::kEnd);
    }
    // The write and access times change; the creation time, the name and
    // the other attributes are kept as they are.
    uint16_t date = 0;
    uint16_t time = 0;
    uint8_t tenths = 0;
    volume.timestamp(date, time, tenths);
    store32(entry, kOffFileSize, node.m_directory ? 0 : node.m_file_size);
    set_entry_first_cluster(entry, node.m_first_cluster);
    store16(entry, kOffWriteTime, time);
    store16(entry, kOffWriteDate, date);
    store16(entry, kOffAccessDate, date);
    if (!node.m_directory) {
        entry[kOffAttributes] = static_cast<uint8_t>(entry[kOffAttributes] | kAttrArchive);
    }
    if (const Status status = volume.write_entry(node.m_entry_lba, node.m_entry_offset, entry);
        status != Status::kOk) {
        return status;
    }
    node.take_entry(entry);
    return Status::kOk;
}

}  // namespace

Status FatNode::write(uint64_t offset, lib::StringView data, size_t& count) {
    count = 0;
    if (m_directory) {
        return Status::kIsDirectory;
    }
    if (m_deleted) {
        return Status::kNotFound;
    }
    if (!m_volume.writable()) {
        return Status::kReadOnly;
    }
    if ((m_attributes & kAttrReadOnly) != 0) {
        return Status::kPermissionDenied;  // FAT's read-only attribute (fs/access.hpp)
    }
    if (offset > m_file_size) {
        return Status::kInvalidOffset;
    }
    if (data.empty()) {
        return Status::kOk;
    }
    const uint64_t end = offset + data.size();
    if (end > kMaxFileSize) {
        return Status::kFileTooLarge;
    }
    io::DeviceGuard guard;
    if (guard.acquire(m_volume.m_device) != io::Status::kOk) {
        return Status::kBusy;
    }
    if (const Status status = check_chain(); status != Status::kOk) {
        return status;
    }
    const uint32_t need = clusters_for(m_volume.m_boot, end);
    const uint32_t had = m_chain_length;
    const uint32_t old_first = m_first_cluster;
    const uint32_t old_last = m_last_cluster;
    const uint32_t old_size = m_file_size;
    // The clusters first, all of them: a full volume refuses the write
    // before any byte of it is stored.
    uint32_t added_first = kNoCluster;
    if (need > had) {
        uint32_t added_last = kNoCluster;
        if (const Status status = m_volume.allocate_chain(had == 0 ? kNoCluster : old_last,
                                                          need - had, false, added_first,
                                                          added_last);
            status != Status::kOk) {
            return status;
        }
        if (had == 0) {
            m_first_cluster = added_first;
            m_cursor_index = 0;
            m_cursor_cluster = added_first;
        }
        m_chain_length = need;
        m_last_cluster = added_last;
    }
    // Data, then the FAT, then the entry: the entry never names clusters
    // the FAT does not hold.
    Status status = write_range(*this, offset, data);
    if (status == Status::kOk) {
        status = m_volume.flush_fat();
    }
    if (status == Status::kOk) {
        if (end > m_file_size) {
            m_file_size = static_cast<uint32_t>(end);
        }
        status = store_entry(*this);
        if (status == Status::kOk) {
            // The entry is on the disk: from here on nothing is undone.
            status = m_volume.commit();
            if (status == Status::kOk) {
                count = data.size();
            }
            return status;
        }
    }
    // Undo the growth, so that the chain matches the size again. The new
    // clusters are given back only when nothing names them any more: the entry
    // on the disk is the old one, and the old last cluster ends the chain.
    // Otherwise they stay in the file's chain, where its next write uses them:
    // a chain too long, never two files in one cluster.
    m_file_size = old_size;
    if (need > had) {
        uint8_t entry[kEntryBytes] = {};
        bool cut = m_volume.read_entry(m_entry_lba, m_entry_offset, entry) == Status::kOk &&
                   entry_first_cluster(entry) == old_first &&
                   load32(entry, kOffFileSize) == old_size;
        if (cut && had != 0) {
            cut = m_volume.set_fat_entry(old_last, kEndOfChain) == Status::kOk;
        }
        if (cut) {
            m_first_cluster = old_first;
            m_chain_length = had;
            m_last_cluster = old_last;
            m_cursor_index = 0;
            m_cursor_cluster = old_first;
            static_cast<void>(m_volume.free_chain(added_first, need - had));
        }
        static_cast<void>(m_volume.commit());
    }
    return status;
}

Status FatNode::truncate(uint64_t length) {
    if (m_directory) {
        return Status::kIsDirectory;
    }
    if (m_deleted) {
        return Status::kNotFound;
    }
    if (length > m_file_size) {
        return Status::kInvalidOffset;
    }
    if (!m_volume.writable()) {
        return Status::kReadOnly;
    }
    if ((m_attributes & kAttrReadOnly) != 0) {
        return Status::kPermissionDenied;
    }
    io::DeviceGuard guard;
    if (guard.acquire(m_volume.m_device) != io::Status::kOk) {
        return Status::kBusy;
    }
    if (const Status status = check_chain(); status != Status::kOk) {
        return status;
    }
    const uint32_t old_first = m_first_cluster;
    const uint32_t old_size = m_file_size;
    const uint32_t old_length = m_chain_length;
    const uint32_t keep = clusters_for(m_volume.m_boot, length);
    const bool shrinks = keep < old_length;
    // Where the chain is cut, found while an error still changes nothing.
    uint32_t last = kNoCluster;       // the last cluster kept
    uint32_t dropped = old_first;     // the first one given back
    if (shrinks && keep != 0) {
        if (const Status status = cluster_at(keep - 1, last); status != Status::kOk) {
            return status;
        }
        Link link = Link::kEnd;
        if (const Status status = m_volume.next_link(last, dropped, link); status != Status::kOk) {
            return status;
        }
        if (link != Link::kNext) {
            return m_volume.corrupt("chain ended early while truncating", last, link);
        }
    }
    // The entry first (the smaller size), then the clusters it no longer
    // covers: a failure in between leaves the chain longer than the file
    // (lost clusters, reported as corrupt), never a size beyond the chain.
    m_file_size = static_cast<uint32_t>(length);
    if (keep == 0) {
        m_first_cluster = kNoCluster;
    }
    if (const Status status = store_entry(*this); status != Status::kOk) {
        // The node keeps describing the chain, which is still whole.
        m_file_size = old_size;
        m_first_cluster = old_first;
        return status;
    }
    if (shrinks) {
        if (keep != 0) {
            if (const Status status = m_volume.set_fat_entry(last, kEndOfChain);
                status != Status::kOk) {
                return status;
            }
        }
        // The chain ends here now, whatever becomes of the clusters behind it.
        m_chain_length = keep;
        m_last_cluster = last;
        m_cursor_index = 0;
        m_cursor_cluster = m_first_cluster;
        if (const Status status = m_volume.free_chain(dropped, old_length - keep);
            status != Status::kOk) {
            return status;
        }
    }
    return m_volume.commit();
}

// ---- Directories ----------------------------------------------------------------------------

Status FatNode::lookup(lib::StringView name, Node*& out) {
    if (!m_directory) {
        return Status::kNotDirectory;
    }
    if (m_deleted) {
        return Status::kNotFound;
    }
    // The nodes already made for this directory's entries first (ROADMAP
    // 9.5): a path walked again needs no directory scan. Every change of
    // the directory goes through its node and keeps the list current; a
    // name not among them (or a short alias) is looked up on the disk.
    for (FatNode* child = m_first_child; child != nullptr; child = child->m_next_sibling) {
        if (equal_ignore_case(name, child->name())) {
            out = child;
            return Status::kOk;
        }
    }
    Entry entry;
    if (const Status status = m_volume.find(m_first_cluster, name, entry); status != Status::kOk) {
        return status;
    }
    FatNode* node = nullptr;
    if (const Status status = m_volume.child_node(*this, entry, node); status != Status::kOk) {
        return status;
    }
    out = node;
    return Status::kOk;
}

Status FatNode::child_at(size_t index, Node*& out) {
    if (!m_directory) {
        return Status::kNotDirectory;
    }
    if (m_deleted) {
        return Status::kNotFound;
    }
    // Listing in order continues where the previous call stopped.
    if (!m_list_valid || index < m_list_index) {
        m_list_index = 0;
        m_list_position = ScanPosition{};
        m_list_valid = true;
    }
    Entry entry;
    for (;;) {
        const Status status = m_volume.scan(m_first_cluster, m_list_position, entry);
        if (status != Status::kOk) {
            if (status != Status::kNotFound) {
                m_list_valid = false;
            }
            return status;
        }
        if (m_list_index++ == index) {
            break;
        }
    }
    FatNode* node = nullptr;
    if (const Status status = m_volume.child_node(*this, entry, node); status != Status::kOk) {
        return status;
    }
    out = node;
    return Status::kOk;
}

Status FatNode::create(lib::StringView name, NodeType type, Node*& out) {
    if (!m_directory) {
        return Status::kNotDirectory;
    }
    if (m_deleted) {
        return Status::kNotFound;
    }
    if (name.size() > kMaxName) {
        return Status::kNameTooLong;
    }
    if (!is_valid_name(name) || !is_valid_long_name(name, kMaxName)) {
        return Status::kInvalidName;
    }
    if (!m_volume.writable()) {
        return Status::kReadOnly;
    }
    io::DeviceGuard guard;
    if (guard.acquire(m_volume.m_device) != io::Status::kOk) {
        return Status::kBusy;
    }
    if (const Status status = check_chain(); status != Status::kOk) {
        return status;
    }
    {
        Entry existing;
        const Status status = m_volume.find(m_first_cluster, name, existing);
        if (status == Status::kOk) {
            return Status::kExists;  // in any case, as a long or a short name
        }
        if (status != Status::kNotFound) {
            return status;
        }
    }

    uint8_t short_name[kShortNameBytes] = {};
    bool needs_long = false;
    if (const Status status =
            m_volume.choose_short_name(m_first_cluster, name, kNoSlot, short_name, needs_long);
        status != Status::kOk) {
        return status;
    }
    const uint32_t long_entries =
        needs_long ? static_cast<uint32_t>(long_name_entries(name.size())) : 0;
    uint16_t date = 0;
    uint16_t time = 0;
    uint8_t tenths = 0;
    m_volume.timestamp(date, time, tenths);

    // A directory's first cluster, zeroed, with "." and "..".
    const bool directory = type == NodeType::kDirectory;
    uint32_t cluster = kNoCluster;
    if (directory) {
        uint32_t last = kNoCluster;
        if (const Status status = m_volume.allocate_chain(kNoCluster, 1, true, cluster, last);
            status != Status::kOk) {
            return status;
        }
        uint8_t dot[kShortNameBytes] = {'.', ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' '};
        uint8_t dotdot[kShortNameBytes] = {'.', '.', ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' '};
        uint8_t entry[kEntryBytes] = {};
        lib::fill_bytes(m_volume.m_transfer, 0, m_volume.m_boot.m_bytes_per_sector);
        make_short_entry(entry, dot, kAttrDirectory, cluster, date, time, tenths);
        memcpy(m_volume.m_transfer, entry, kEntryBytes);
        // ".." of a directory in the root names cluster 0, as the format asks.
        make_short_entry(entry, dotdot, kAttrDirectory, m_parent == nullptr ? 0 : m_first_cluster,
                         date, time, tenths);
        memcpy(m_volume.m_transfer + kEntryBytes, entry, kEntryBytes);
        if (const Status status = m_volume.write_data(
                cluster_sector(m_volume.m_boot, cluster), 1,
                lib::Span<const uint8_t>{m_volume.m_transfer, m_volume.m_boot.m_bytes_per_sector});
            status != Status::kOk) {
            static_cast<void>(m_volume.free_chain(cluster, 1));
            static_cast<void>(m_volume.commit());
            return status;
        }
    }

    // The slots: long name entries (last part first), then the short entry.
    uint32_t first_slot = 0;
    uint8_t entry[kEntryBytes] = {};
    make_short_entry(entry, short_name, directory ? kAttrDirectory : kAttrArchive, cluster, date,
                     time, tenths);
    Status status = m_volume.free_slots(m_first_cluster, long_entries + 1, first_slot);
    // The FAT before the entry, as in write(): the entry never names a cluster,
    // or lies in one, that the FAT on the disk does not hold.
    Entry made;
    made.m_slot = first_slot + long_entries;
    made.m_first_slot = first_slot;
    if (status == Status::kOk) {
        status = m_volume.slot_position(m_first_cluster, made.m_slot, made.m_lba, made.m_offset);
    }
    if (status == Status::kOk) {
        status = m_volume.flush_fat();
    }
    if (status == Status::kOk) {
        status = m_volume.write_entries(m_first_cluster, first_slot, name, long_entries, entry);
    }
    if (status == Status::kOk) {
        status = m_volume.commit();
        // The entry goes again before its cluster does (ROADMAP 9.6).
        if (status != Status::kOk &&
            !m_volume.retract_slots(m_first_cluster, first_slot, first_slot + long_entries)) {
            m_volume.stop_writes("a new entry whose creation failed may still be there");
        }
    }
    directory_changed();
    if (status != Status::kOk) {
        if (cluster != kNoCluster) {
            static_cast<void>(m_volume.free_chain(cluster, 1));
        }
        static_cast<void>(m_volume.commit());
        return status;
    }

    // The node, made from what was written.
    memcpy(made.m_raw, entry, kEntryBytes);
    made.m_short_length = format_short_name(made.raw(), made.m_short);
    for (size_t i = 0; i < name.size(); ++i) {
        made.m_name[i] = name[i];
    }
    made.m_name_length = name.size();
    FatNode* node = nullptr;
    if (const Status made_status = m_volume.child_node(*this, made, node);
        made_status != Status::kOk) {
        return made_status;
    }
    out = node;
    return Status::kOk;
}

Status FatNode::remove(lib::StringView name) {
    if (!m_directory) {
        return Status::kNotDirectory;
    }
    if (m_deleted) {
        return Status::kNotFound;
    }
    if (!m_volume.writable()) {
        return Status::kReadOnly;
    }
    io::DeviceGuard guard;
    if (guard.acquire(m_volume.m_device) != io::Status::kOk) {
        return Status::kBusy;
    }
    Entry entry;
    if (const Status status = m_volume.find(m_first_cluster, name, entry); status != Status::kOk) {
        return status;
    }
    FatNode* node = nullptr;
    if (const Status status = m_volume.child_node(*this, entry, node); status != Status::kOk) {
        return status;
    }
    if ((node->m_attributes & kAttrReadOnly) != 0) {
        return Status::kPermissionDenied;  // FAT's read-only attribute
    }
    // A broken chain is not freed: it might run into other files' clusters.
    if (const Status status = node->check_chain(); status != Status::kOk) {
        return status;
    }
    if (node->m_directory) {
        bool empty = false;
        if (const Status status = m_volume.is_empty(node->m_first_cluster, empty);
            status != Status::kOk) {
            return status;
        }
        if (!empty) {
            return Status::kNotEmpty;
        }
    }
    // The entries first, then the clusters: a failure in between leaves lost
    // clusters, never an entry naming free ones.
    if (const Status status =
            m_volume.delete_slots(m_first_cluster, entry.m_first_slot, entry.m_slot);
        status != Status::kOk) {
        return status;
    }
    directory_changed();
    node->mark_deleted();
    if (node->m_chain_length != 0) {
        if (const Status status = m_volume.free_chain(node->m_first_cluster, node->m_chain_length);
            status != Status::kOk) {
            return status;
        }
    }
    return m_volume.commit();
}


// ---- Rename and move (ROADMAP 9.5) ----------------------------------------------------------

// The order of a move's writes (ROADMAP 9.6), so that a device error at any of
// them leaves the entry where it was or where it goes, never nowhere:
//
//   1. the FAT, if the target directory had to grow;
//   2. the new entry, under the new name;
//   3. a moved directory's "..";
//   4. the old short entry, with the long name entries in its sector: one
//      sector, the commit point. Before it an error undoes 3 and 2; after it
//      the move has happened;
//   5. what is left of the old long name, FSInfo and the device's cache.
//
// If the device fails the undoing too, both entries may be on the disk, naming
// the same clusters: the volume then stops writing (Volume::stop_writes()).
// Power lost between 2 and 4 leaves the same two entries: FAT has no journal.
Status FatNode::rename(lib::StringView name, Node& new_parent, lib::StringView new_name) {
    if (!m_directory) {
        return Status::kNotDirectory;
    }
    if (m_deleted) {
        return Status::kNotFound;
    }
    if (new_parent.file_system() != &m_volume) {
        return Status::kCrossDevice;
    }
    auto& target = static_cast<FatNode&>(new_parent);
    if (!target.m_directory) {
        return Status::kNotDirectory;
    }
    if (target.m_deleted) {
        return Status::kNotFound;
    }
    if (new_name.size() > kMaxName) {
        return Status::kNameTooLong;
    }
    if (!is_valid_name(new_name) || !is_valid_long_name(new_name, kMaxName)) {
        return Status::kInvalidName;
    }
    if (!m_volume.writable()) {
        return Status::kReadOnly;
    }
    io::DeviceGuard guard;
    if (guard.acquire(m_volume.m_device) != io::Status::kOk) {
        return Status::kBusy;
    }
    Entry entry;
    if (const Status status = m_volume.find(m_first_cluster, name, entry); status != Status::kOk) {
        return status;
    }
    FatNode* node = nullptr;
    if (const Status status = m_volume.child_node(*this, entry, node); status != Status::kOk) {
        return status;
    }
    // A directory never moves into itself or below itself: the target's
    // ancestors, up to the root, must not include it.
    for (const FatNode* above = &target; above != nullptr; above = above->m_parent) {
        if (above == node) {
            return Status::kInvalidMove;
        }
    }
    // Neither a broken chain nor a broken directory is moved.
    if (const Status status = node->check_chain(); status != Status::kOk) {
        return status;
    }
    const bool same_directory = &target == this;
    {
        Entry existing;
        const Status status = m_volume.find(target.m_first_cluster, new_name, existing);
        if (status == Status::kOk) {
            if (!same_directory || existing.m_slot != entry.m_slot) {
                return Status::kExists;  // no rename replaces another entry
            }
            if (existing.name() == new_name) {
                return Status::kOk;  // the name it has already
            }
            // Otherwise the same entry under another case: renamed below.
        } else if (status != Status::kNotFound) {
            return status;
        }
    }
    // A directory moved elsewhere gets a new "..": it must be there first.
    const bool moves_directory = node->m_directory && !same_directory;
    const uint64_t dotdot_lba = cluster_sector(m_volume.m_boot, node->m_first_cluster);
    uint8_t dotdot[kEntryBytes] = {};
    uint8_t old_dotdot[kEntryBytes] = {};
    if (moves_directory) {
        if (const Status status = m_volume.read_entry(dotdot_lba, kEntryBytes, dotdot);
            status != Status::kOk) {
            return status;
        }
        if (dotdot[0] != '.' || dotdot[1] != '.' ||
            !is_dot_entry(lib::Span<const uint8_t>{dotdot, kEntryBytes})) {
            return m_volume.corrupt("directory without \"..\"", node->m_first_cluster,
                                    Link::kEnd);
        }
        memcpy(old_dotdot, dotdot, kEntryBytes);
    }

    // The new entry: the old short entry's bytes under the new name, so
    // the attributes, the creation and write times, the first cluster and
    // the size are kept; long name entries as the new name needs them.
    uint8_t short_name[kShortNameBytes] = {};
    bool needs_long = false;
    if (const Status status = m_volume.choose_short_name(target.m_first_cluster, new_name,
                                                         same_directory ? entry.m_slot : kNoSlot,
                                                         short_name, needs_long);
        status != Status::kOk) {
        return status;
    }
    const uint32_t long_entries =
        needs_long ? static_cast<uint32_t>(long_name_entries(new_name.size())) : 0;
    uint8_t short_entry[kEntryBytes] = {};
    memcpy(short_entry, entry.m_raw, kEntryBytes);
    memcpy(short_entry, short_name, kShortNameBytes);
    short_entry[kOffCaseFlags] =
        static_cast<uint8_t>(short_entry[kOffCaseFlags] & ~(kCaseLowerBase | kCaseLowerExtension));
    uint32_t first_slot = 0;
    Status status = m_volume.free_slots(target.m_first_cluster, long_entries + 1, first_slot);
    // Where the node will find its entry: asked for while an error still
    // changes nothing.
    uint64_t new_lba = 0;
    uint32_t new_offset = 0;
    if (status == Status::kOk) {
        status = m_volume.slot_position(target.m_first_cluster, first_slot + long_entries, new_lba,
                                        new_offset);
    }
    if (status == Status::kOk) {
        status = m_volume.flush_fat();
    }
    if (status == Status::kOk) {
        // All or nothing: on a failure it has taken back what it wrote.
        status = m_volume.write_entries(target.m_first_cluster, first_slot, new_name, long_entries,
                                        short_entry);
    }
    if (status != Status::kOk) {
        static_cast<void>(m_volume.commit());  // a directory grown by free_slots() stays grown
        target.directory_changed();
        return status;
    }
    if (moves_directory) {
        set_entry_first_cluster(dotdot, target.m_parent == nullptr ? 0 : target.m_first_cluster);
        status = m_volume.write_entry(dotdot_lba, kEntryBytes, dotdot);
    }
    if (status == Status::kOk) {
        status = m_volume.delete_slots(m_first_cluster, entry.m_first_slot, entry.m_slot);
    }
    if (status != Status::kOk) {
        // Undone only with the old entry seen on the disk: otherwise the new
        // one may be the only one left.
        uint8_t old_entry[kEntryBytes] = {};
        bool undone = m_volume.read_entry(entry.m_lba, entry.m_offset, old_entry) == Status::kOk &&
                      live_entry(old_entry);
        if (undone) {
            const bool parent_restored =
                !moves_directory || m_volume.restore_entry(dotdot_lba, kEntryBytes, old_dotdot);
            undone = m_volume.retract_slots(target.m_first_cluster, first_slot,
                                            first_slot + long_entries) &&
                     parent_restored;
        }
        if (!undone) {
            m_volume.stop_writes("a failed move could not be undone, the entry may be there twice");
        }
        static_cast<void>(m_volume.commit());
        directory_changed();
        target.directory_changed();
        return status;
    }
    status = m_volume.commit();

    // The node follows its entry: open handles keep working.
    node->m_slot = first_slot + long_entries;
    node->m_first_slot = first_slot;
    node->m_entry_lba = new_lba;
    node->m_entry_offset = new_offset;
    node->m_name_length = new_name.size();
    for (size_t i = 0; i < new_name.size(); ++i) {
        node->m_name[i] = new_name[i];
    }
    node->take_entry(short_entry);
    node->move_to(target);
    directory_changed();
    target.directory_changed();
    return status;
}

}  // namespace valk::fs::fat32::detail
