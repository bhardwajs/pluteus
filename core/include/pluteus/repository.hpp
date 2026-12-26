#pragma once

#include "pluteus/model.hpp"

#include <filesystem>
#include <memory>
#include <optional>
#include <vector>

namespace pluteus {

// A catalog library is a folder holding catalog.db.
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

    private:
        friend class CatalogRepository;
        struct Impl;
        explicit ReadSnapshot(const char* db_path);
        std::unique_ptr<Impl> impl_;
    };

    enum class WalCheckpoint { Automatic, AfterWrite };
    static CatalogRepository open(const std::filesystem::path& library_dir,
                                  WalCheckpoint checkpoint = WalCheckpoint::Automatic);
    static CatalogRepository in_memory();

    CatalogRepository(CatalogRepository&&) noexcept;
    CatalogRepository& operator=(CatalogRepository&&) noexcept;
    ~CatalogRepository();

    // Add and update reject titles containing NUL bytes with InvalidArgument.
    // Add ignores item.id and returns the assigned ID.
    std::uint64_t add(const CatalogItem& item);
    bool update(const CatalogItem& item);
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

    // Absolute; empty for an in-memory repository.
    const std::filesystem::path& library_dir() const noexcept;

private:
    struct Impl;
    explicit CatalogRepository(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

} // namespace pluteus
