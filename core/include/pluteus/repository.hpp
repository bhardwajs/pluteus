#pragma once

#include "pluteus/model.hpp"

#include <filesystem>
#include <memory>
#include <optional>
#include <vector>

namespace pluteus {

// A catalog library is a folder holding catalog.db and a content-addressed media/ tree.
// Methods throw pluteus::Error, std::filesystem::filesystem_error or std::bad_alloc.
class CatalogRepository {
public:
    class ReadSnapshot {
    public:
        ReadSnapshot(ReadSnapshot&&) noexcept;
        ReadSnapshot& operator=(ReadSnapshot&&) noexcept;
        ~ReadSnapshot();

        std::optional<CatalogItem> find_by_id(std::uint64_t id) const;
        std::uint64_t count() const;
        // Ordered by title (ASCII case-insensitive), then ID.
        std::optional<CatalogItem> item_at(std::uint64_t index);
        std::optional<CatalogItemSummary> summary_at(std::uint64_t index);
        std::vector<ImageRecord> images(std::uint64_t item_id) const;

    private:
        friend class CatalogRepository;
        struct Impl;
        ReadSnapshot(const char* db_path, const std::filesystem::path& media_root);
        std::unique_ptr<Impl> impl_;
    };

    enum class WalCheckpoint { Automatic, AfterWrite };
    static CatalogRepository open(const std::filesystem::path& library_dir,
                                  WalCheckpoint checkpoint = WalCheckpoint::Automatic);
    // Opens and validates a current catalog without creating or migrating it.
    // Importing images on this handle fails without touching the media tree.
    static CatalogRepository open_read_only(const std::filesystem::path& library_dir);
    static CatalogRepository in_memory();

    CatalogRepository(CatalogRepository&&) noexcept;
    CatalogRepository& operator=(CatalogRepository&&) noexcept;
    ~CatalogRepository();

    // Add and update reject titles containing NUL bytes with InvalidArgument.
    // Add ignores item.id and returns the assigned ID.
    std::uint64_t add(const CatalogItem& item);
    bool update(const CatalogItem& item);
    // Deletes the item's image rows; media files are kept.
    bool remove(std::uint64_t id);
    // For AfterWrite, call after each successful mutation and after dropping its read snapshot.
    void checkpoint_wal_if_needed() noexcept;
    std::optional<CatalogItem> find_by_id(std::uint64_t id) const;
    std::uint64_t count() const;
    enum class ItemOrder { Title, Id };
    // Title order is ASCII case-insensitive, then ID. For a stable file-backed view,
    // use read_snapshot() instead.
    std::optional<CatalogItem> item_at(std::uint64_t index, ItemOrder order = ItemOrder::Title);
    std::optional<CatalogItemSummary> summary_at(std::uint64_t index,
                                                 ItemOrder order = ItemOrder::Title);
    // Ordered by title (ASCII case-insensitive), then ID.
    std::vector<CatalogItem> list() const;
    std::vector<CatalogItemSummary> list_summaries() const;

    // File-backed only. Pins a read transaction until the snapshot is destroyed.
    ReadSnapshot read_snapshot() const;

    // Copies source into the library. A new cover demotes the previous cover to a photo.
    // Content the item already has returns that image (promoted if a cover is requested) and
    // restores its file if it is missing or damaged.
    std::uint64_t add_image(std::uint64_t item_id, ImageRole role,
                            const std::filesystem::path& source);
    // Cover first, then photos in the order they became photos: a new photo, or a cover
    // demoted by a newer cover, goes last.
    std::vector<ImageRecord> images(std::uint64_t item_id) const;
    bool remove_image(std::uint64_t image_id);
    // Inspects the library copy without following symlinks or reparse points in the media
    // root, shard or file. Missing means a component is absent; unavailable means a
    // component was rejected or the file could not be read.
    static ImageFileState image_file_state(const ImageRecord& image);
    // Without rehash, each file is opened and only its first byte is read. With rehash,
    // each file is read completely and hashed.
    std::vector<MediaProblem> check(bool rehash) const;

    // Absolute; empty for an in-memory repository.
    const std::filesystem::path& library_dir() const noexcept;

private:
    struct Impl;
    explicit CatalogRepository(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

} // namespace pluteus
