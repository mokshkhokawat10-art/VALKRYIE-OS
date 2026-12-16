#pragma once

// The FAT32 driver's own declarations (ROADMAP 9.4, fs/fat32.hpp), shared by
// filesystem/fat32/volume.cpp (the volume: I/O, the FAT, clusters, directory
// slots) and filesystem/fat32/node.cpp (files and directories as fs::Node).
// Not a public header: nothing outside filesystem/fat32/ includes it.

#include <stddef.h>
#include <stdint.h>

#include "drivers/block_device.hpp"
#include "fs/fat32.hpp"
#include "fs/fat32_format.hpp"
#include "fs/filesystem.hpp"
#include "fs/node.hpp"
#include "fs/path.hpp"
#include "fs/sector_cache.hpp"
#include "lib/fixed_string.hpp"
#include "lib/span.hpp"
#include "lib/string_view.hpp"
#include "storage/io.hpp"
#include "storage/registry.hpp"

namespace valk::fs::fat32::detail {

class Volume;

// Bytes moved per device call for file data and FAT scans.
inline constexpr size_t kTransferBytes = drivers::block::kMaxSectorSize;
inline constexpr uint32_t kNoCluster = 0;
inline constexpr uint64_t kNoSector = ~uint64_t{0};
// No slot: short_name_used() ignores none.
inline constexpr uint32_t kNoSlot = ~uint32_t{0};
// Volumes mounted at once (fs/vfs.hpp has kMaxMounts mount points).
inline constexpr size_t kMaxVolumes = 8;

// One live entry of a directory, as a scan found it.
struct Entry {
    uint32_t m_slot = 0;        // the short entry's index in its directory
    uint32_t m_first_slot = 0;  // its first long name entry's index (m_slot without one)
    uint64_t m_lba = 0;         // the short entry: volume sector
    uint32_t m_offset = 0;      //   and byte in it
    uint8_t m_raw[kEntryBytes] = {};
    char m_name[kMaxName + 1] = {};  // the long name, or else the short name
    size_t m_name_length = 0;
    char m_short[13] = {};      // the short name, "NAME.EXT"
    size_t m_short_length = 0;

    [[nodiscard]] lib::StringView name() const { return {m_name, m_name_length}; }
    [[nodiscard]] lib::StringView short_name() const { return {m_short, m_short_length}; }
    [[nodiscard]] lib::Span<const uint8_t> raw() const { return {m_raw, kEntryBytes}; }
    [[nodiscard]] bool is_directory() const {
        return (m_raw[kOffAttributes] & kAttrDirectory) != 0;
    }
};

// Whether a short entry read back is a live one: not deleted, not a long name
// entry, not the end mark.
[[nodiscard]] inline bool live_entry(const uint8_t (&entry)[kEntryBytes]) {
    return entry[0] != kEntryEnd && entry[0] != kEntryDeleted &&
           !is_long_name_entry(entry[kOffAttributes]);
}

// Where a directory scan stands: the next slot, and the cluster it lies in.
struct ScanPosition {
    uint32_t m_slot = 0;
    uint32_t m_cluster = kNoCluster;   // kNoCluster: the directory's first cluster
    uint32_t m_cluster_index = 0;      // m_cluster's index in the chain
};

// A file or directory of a mounted volume. Created when a lookup, a listing
// or create() first meets the entry, kept by the volume until unmount:
// one object per entry, found again through its parent's child list.
class FatNode final : public Node {
public:
    // The root directory.
    FatNode(Volume& volume, uint32_t root_cluster, uint64_t id);
    // An entry of directory `parent`.
    FatNode(Volume& volume, FatNode& parent, const Entry& entry, uint64_t id);
    ~FatNode() = default;

    [[nodiscard]] NodeType type() const override {
        return m_directory ? NodeType::kDirectory : NodeType::kFile;
    }
    [[nodiscard]] lib::StringView name() const override { return {m_name, m_name_length}; }
    [[nodiscard]] uint64_t size() const override;
    [[nodiscard]] uint64_t id() const override { return m_id; }

    [[nodiscard]] Status read(uint64_t offset, lib::Span<char> out, size_t& count) override;
    [[nodiscard]] Status write(uint64_t offset, lib::StringView data, size_t& count) override;
    [[nodiscard]] Status truncate(uint64_t length) override;
    [[nodiscard]] Status lookup(lib::StringView name, Node*& out) override;
    [[nodiscard]] Status child_at(size_t index, Node*& out) override;
    [[nodiscard]] Status create(lib::StringView name, NodeType type, Node*& out) override;
    [[nodiscard]] Status remove(lib::StringView name) override;
    [[nodiscard]] Status rename(lib::StringView name, Node& new_parent,
                                lib::StringView new_name) override;
    [[nodiscard]] FileSystem* file_system() const override;
    [[nodiscard]] uint32_t attributes() const override;
    [[nodiscard]] Status metadata(Metadata& out) const override;
    [[nodiscard]] Status set_attributes(uint32_t attributes) override;

    // Checks the cluster chain once (fs/fat32.hpp): kOk or kCorrupt.
    [[nodiscard]] Status check_chain();
    // The cluster with index `index` in the chain. Precondition: check_chain()
    // passed and index < m_chain_length.
    [[nodiscard]] Status cluster_at(uint32_t index, uint32_t& cluster);
    // The directory's cached listing and entry count are out of date.
    void directory_changed();
    // The entry in the parent is gone; nothing works on the node any more.
    void mark_deleted();
    // The fields kept from the short entry: attributes and times.
    void take_entry(const uint8_t (&raw)[kEntryBytes]);
    // Out of its parent's child list, into `parent`'s (a move).
    void move_to(FatNode& parent);
    // Out of its parent's child list.
    void unlink();

    Volume& m_volume;
    FatNode* m_parent = nullptr;       // nullptr: the root
    FatNode* m_first_child = nullptr;  // the nodes made for this directory's entries
    FatNode* m_next_sibling = nullptr;
    FatNode* m_next_all = nullptr;     // the volume's list of every node

    uint64_t m_id = 0;
    bool m_directory = false;
    bool m_deleted = false;
    char m_name[kMaxName + 1] = {};
    size_t m_name_length = 0;

    uint32_t m_first_cluster = kNoCluster;
    uint32_t m_file_size = 0;
    uint8_t m_attributes = 0;
    // The short entry's times (ROADMAP 9.5); all 0 for the root, which has none.
    uint8_t m_create_tenths = 0;
    uint16_t m_create_time = 0;
    uint16_t m_create_date = 0;
    uint16_t m_write_time = 0;
    uint16_t m_write_date = 0;
    uint16_t m_access_date = 0;
    // The entry in the parent directory (not for the root).
    uint32_t m_slot = 0;
    uint32_t m_first_slot = 0;
    uint64_t m_entry_lba = 0;
    uint32_t m_entry_offset = 0;

    // The chain: checked once, then its length and last cluster are kept.
    bool m_chain_checked = false;
    uint32_t m_chain_length = 0;
    uint32_t m_last_cluster = kNoCluster;
    // The last cluster cluster_at() reached, for sequential access.
    uint32_t m_cursor_index = 0;
    uint32_t m_cursor_cluster = kNoCluster;

    // Directories: where child_at() stopped, and the entry count.
    size_t m_list_index = 0;
    ScanPosition m_list_position;
    bool m_list_valid = false;
    mutable uint64_t m_entry_count = 0;
    mutable bool m_entry_count_valid = false;
};

// A mounted FAT32 volume.
class Volume final : public FileSystem, public SectorCache::Backend {
public:
    Volume(storage::DeviceId id, const BootSector& boot, bool read_only);
    ~Volume() = default;

    // fs::FileSystem.
    [[nodiscard]] lib::StringView type_name() const override { return kTypeName; }
    [[nodiscard]] lib::StringView source() const override { return m_device_name.view(); }
    [[nodiscard]] lib::StringView label() const override { return m_boot.label(); }
    [[nodiscard]] bool read_only() const override { return m_read_only; }
    [[nodiscard]] Node& root() override { return *m_root; }
    [[nodiscard]] Status usage(Usage& out) override;
    [[nodiscard]] Status sync() override;
    [[nodiscard]] Status invalidate_caches() override;
    [[nodiscard]] Status unmount() override;

    // SectorCache::Backend: one volume sector; a sector of the active FAT
    // is stored to every FAT copy when mirroring is on.
    [[nodiscard]] Status load_sector(uint64_t lba, lib::Span<uint8_t> out) override;
    [[nodiscard]] Status store_sector(uint64_t lba, lib::Span<const uint8_t> data) override;

    // Mount steps (fat32::mount()).
    [[nodiscard]] Status start(lib::StringView device_name);

    // ---- I/O: volume sectors, checked against the volume's size ----
    [[nodiscard]] Status read_sectors(uint64_t lba, uint32_t count, lib::Span<uint8_t> out);
    // File data and cluster zeroing: drops the cached sectors it covers first.
    [[nodiscard]] Status write_data(uint64_t lba, uint32_t count, lib::Span<const uint8_t> data);
    [[nodiscard]] Status zero_cluster(uint32_t cluster);

    // ---- The FAT ----
    [[nodiscard]] Status fat_entry(uint32_t cluster, uint32_t& value);
    [[nodiscard]] Status set_fat_entry(uint32_t cluster, uint32_t value);
    // The link after `cluster`, classified (fat32_format.hpp).
    [[nodiscard]] Status next_link(uint32_t cluster, uint32_t& next, Link& link);
    // Walks a chain from `first`: `expected` clusters then an end mark (a
    // file), or up to `limit` clusters until an end mark (expected = 0 and
    // limit != 0: a directory). kCorrupt with out.m_fault on a broken chain.
    [[nodiscard]] Status walk_chain(uint32_t first, uint32_t expected, uint32_t limit,
                                    ChainInfo& out);
    // `count` new clusters, linked, the last one ending the chain, linked
    // after `previous` unless it is kNoCluster; zeroed if `zero`. All or
    // nothing: kNoSpace leaves the FAT as it was.
    [[nodiscard]] Status allocate_chain(uint32_t previous, uint32_t count, bool zero,
                                        uint32_t& first, uint32_t& last);
    // Frees `count` clusters of the chain from `first` (checked before).
    [[nodiscard]] Status free_chain(uint32_t first, uint32_t count);
    // Stores the dirty cached sectors (FAT sectors: to every FAT copy).
    [[nodiscard]] Status flush_fat();
    // flush_fat(), FSInfo's free count and next free cluster, then FLUSH CACHE.
    [[nodiscard]] Status commit();
    // Frees the nodes and gives the device back, without writing anything:
    // the end of unmount(), or of a mount that failed.
    void abandon();
    // The largest number of clusters a directory may have.
    [[nodiscard]] uint32_t max_directory_clusters() const;

    // ---- Directories (by their first cluster) ----
    // The next live entry from `position`; kNotFound at the end.
    [[nodiscard]] Status scan(uint32_t directory, ScanPosition& position, Entry& out);
    // The entry called `name` (its long or its short name, any case).
    [[nodiscard]] Status find(uint32_t directory, lib::StringView name, Entry& out);
    // Whether a short entry other than the one in slot `ignore` has these 11 bytes.
    [[nodiscard]] Status short_name_used(uint32_t directory, const uint8_t (&name)[kShortNameBytes],
                                         uint32_t ignore, bool& used);
    // A free short name for `name` in `directory` (fs/fat32_format.hpp's rules),
    // the entry in slot `ignore` not counted; `needs_long`: long entries too.
    [[nodiscard]] Status choose_short_name(uint32_t directory, lib::StringView name,
                                           uint32_t ignore, uint8_t (&out)[kShortNameBytes],
                                           bool& needs_long);
    // Writes `name`'s `long_entries` long entries and then `short_entry` into
    // consecutive free slots from `first_slot`. On a failure the entry is
    // taken back (retract_slots()), or else the volume stops writing.
    [[nodiscard]] Status write_entries(uint32_t directory, uint32_t first_slot,
                                       lib::StringView name, uint32_t long_entries,
                                       const uint8_t (&short_entry)[kEntryBytes]);
    // `count` consecutive free slots, the directory grown if needed.
    [[nodiscard]] Status free_slots(uint32_t directory, uint32_t count, uint32_t& first_slot);
    // Where slot `slot` lies.
    [[nodiscard]] Status slot_position(uint32_t directory, uint32_t slot, uint64_t& lba,
                                       uint32_t& offset);
    // Writes the 32 bytes of slot `slot`.
    [[nodiscard]] Status write_slot(uint32_t directory, uint32_t slot,
                                    lib::Span<const uint8_t> entry);
    // Marks slots first..last, an entry's long name entries and its short
    // entry, deleted (0xE5). The sector with the short entry is stored first,
    // in one write: on an error the entry is still there, and kOk means it is
    // gone (long name entries a later write could not mark are logged; without
    // their short entry they mean nothing).
    [[nodiscard]] Status delete_slots(uint32_t directory, uint32_t first, uint32_t last);
    // delete_slots() for an entry that must not stay: true if the short entry
    // is not live on the disk afterwards, whatever the writes reported.
    [[nodiscard]] bool retract_slots(uint32_t directory, uint32_t first, uint32_t last);
    // Makes the entry at (lba, offset) hold `bytes` again if it does not: true
    // if the disk then does.
    [[nodiscard]] bool restore_entry(uint64_t lba, uint32_t offset,
                                     const uint8_t (&bytes)[kEntryBytes]);
    // The short entry at (lba, offset), read into `out`.
    [[nodiscard]] Status read_entry(uint64_t lba, uint32_t offset, uint8_t (&out)[kEntryBytes]);
    // Writes it through to the disk. A write the device reports as failed is
    // read back: kOk if the disk holds `entry` all the same.
    [[nodiscard]] Status write_entry(uint64_t lba, uint32_t offset,
                                     const uint8_t (&entry)[kEntryBytes]);
    // Whether the directory has no entry but "." and "..".
    [[nodiscard]] Status is_empty(uint32_t directory, bool& empty);

    // ---- Nodes ----
    // The node of `entry` in `parent`, made on first use.
    [[nodiscard]] Status child_node(FatNode& parent, const Entry& entry, FatNode*& out);
    [[nodiscard]] uint64_t next_id() { return m_next_id++; }

    // The time of day as FAT stamps (1980-01-01 00:00 without a clock),
    // with the creation time's tenths.
    void timestamp(uint16_t& date, uint16_t& time, uint8_t& tenths) const;

    [[nodiscard]] bool writable() const { return !m_read_only; }
    // The volume becomes read-only until it is mounted again, because the
    // device failed a change and its undoing too (ROADMAP 9.6): two entries
    // may name the same clusters, which a later removal would free under the
    // other one. `what` is for the log.
    void stop_writes(lib::StringView what);
    // A broken structure: counted and logged once per call.
    [[nodiscard]] Status corrupt(lib::StringView what, uint32_t cluster, Link link);
    [[nodiscard]] Status io_failed(const storage::io::Result& result, lib::StringView what);

    VolumeInfo info() const;
    // The sector cache's counters in the kernel log.
    void log_cache(lib::StringView when) const;

    storage::DeviceId m_device = storage::kNoDevice;
    storage::DeviceName m_device_name;
    BootSector m_boot;
    bool m_read_only = false;
    bool m_holding_device = false;  // storage::open() done
    FsInfo m_fsinfo;                // as found at mount
    bool m_fsinfo_dirty = false;
    uint32_t m_free_clusters = 0;
    uint32_t m_free_at_mount = 0;
    uint32_t m_bad_clusters = 0;
    uint32_t m_next_free = kFirstDataCluster;
    uint32_t m_fat0 = 0;
    uint32_t m_fat1 = 0;
    Stats m_stats;

    FatNode* m_root = nullptr;
    FatNode* m_all_nodes = nullptr;
    uint64_t m_next_id = 1;

    // FAT and directory sectors (ROADMAP 9.5): FAT sectors dirty until
    // commit() or replacement, directory sectors written through.
    SectorCache m_cache;
    alignas(64) uint8_t m_transfer[kTransferBytes] = {};

private:
    // The volume sector holding FAT sector `sector` of the active FAT.
    [[nodiscard]] uint64_t fat_lba(uint32_t sector) const;
    [[nodiscard]] Status raw_write(uint64_t lba, uint32_t count, lib::Span<const uint8_t> data);
    [[nodiscard]] Status scan_fat();
    void destroy_nodes();
};

// Every node's volume knows whether it is still mounted.
[[nodiscard]] bool is_mounted_volume(const FileSystem* fs);

}  // namespace valk::fs::fat32::detail
