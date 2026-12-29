#include "pluteus/repository.hpp"

#include "media.hpp"
#include "pluteus/error.hpp"
#include "pluteus/paths.hpp"
#include "schema.hpp"
#include "sqlite.hpp"

#include <chrono>
#include <limits>
#include <map>
#include <string>
#include <utility>

namespace pluteus {
namespace fs = std::filesystem;

namespace {

constexpr auto kMaxId = static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max());
constexpr std::chrono::milliseconds kLockTimeout{5000};

constexpr const char* kItemColumns =
    "SELECT id, type, title, creator, release_year, external_id, notes FROM items ";
constexpr const char* kSummaryColumns = "SELECT id, type, title, creator, release_year FROM items ";
constexpr const char* kItemOrder = "ORDER BY title COLLATE NOCASE, id";

constexpr char kListImagesSql[] =
    "SELECT id, role, sha256, extension, bytes FROM images "
    "WHERE item_id = ?1 ORDER BY role, position, id";
constexpr char kFindImageSql[] =
    "SELECT id, role FROM images WHERE item_id = ?1 AND sha256 = ?2 "
    "ORDER BY role, position, id LIMIT 1";
constexpr int kImageItemIdParam = 1;
constexpr int kImageSha256Param = 2;

bool valid_id(std::uint64_t id) {
    return id != 0 && id <= kMaxId;
}

CatalogItemSummary read_summary(const sql::Stmt& stmt) {
    return {static_cast<std::uint64_t>(stmt.int64(0)), static_cast<MediaType>(stmt.int64(1)),
            stmt.text(2), stmt.text(3), static_cast<int>(stmt.int64(4))};
}

CatalogItem read_item(const sql::Stmt& stmt) {
    auto summary = read_summary(stmt);
    return {summary.id, summary.type, std::move(summary.title), std::move(summary.creator),
            summary.release_year, stmt.text(5), stmt.text(6)};
}

template <typename Item>
std::vector<Item> read_list(sql::Db& db, const char* columns, Item (*read)(const sql::Stmt&)) {
    sql::Stmt stmt(db, std::string(columns) + kItemOrder);
    std::vector<Item> items;
    while (stmt.step()) {
        items.push_back(read(stmt));
    }
    return items;
}

struct OrderedCursor {
    template <typename Item>
    std::optional<Item> at(sql::Db& db, std::uint64_t index, const char* columns,
                           Item (*read)(const sql::Stmt&),
                           CatalogRepository::ItemOrder order = CatalogRepository::ItemOrder::Title) {
        if (index >= kMaxId) {
            return std::nullopt;
        }
        // Sequential reads reuse the cursor. Discard it if stepping or decoding fails.
        auto cursor = std::move(stmt);
        if (!cursor || next_index != index || active_order != order) {
            const auto* ordering =
                order == CatalogRepository::ItemOrder::Id ? "ORDER BY id" : kItemOrder;
            cursor = std::make_unique<sql::Stmt>(
                db, std::string(columns) + ordering + " LIMIT -1 OFFSET ?");
            cursor->bind(1, static_cast<std::int64_t>(index));
        }
        if (!cursor->step()) {
            return std::nullopt;
        }
        auto item = read(*cursor);
        next_index = index + 1;
        active_order = order;
        stmt = std::move(cursor);
        return item;
    }

    std::unique_ptr<sql::Stmt> stmt;
    std::uint64_t next_index = 0;
    CatalogRepository::ItemOrder active_order = CatalogRepository::ItemOrder::Title;
};

std::optional<CatalogItem> find_item(sql::Db& db, std::uint64_t id) {
    if (!valid_id(id)) {
        return std::nullopt;
    }
    sql::Stmt stmt(db, std::string(kItemColumns) + "WHERE id = ?");
    if (!stmt.bind(1, static_cast<std::int64_t>(id)).step()) {
        return std::nullopt;
    }
    return read_item(stmt);
}

std::uint64_t count_items(sql::Db& db) {
    sql::Stmt stmt(db, "SELECT count(*) FROM items");
    stmt.step();
    return static_cast<std::uint64_t>(stmt.int64(0));
}

std::vector<ImageRecord> read_images(sql::Db& db, const fs::path& media_root,
                                    std::uint64_t item_id) {
    std::vector<ImageRecord> images;
    if (!valid_id(item_id)) {
        return images;
    }
    sql::Stmt stmt(db, kListImagesSql);
    stmt.bind(kImageItemIdParam, static_cast<std::int64_t>(item_id));
    while (stmt.step()) {
        ImageRecord image{static_cast<std::uint64_t>(stmt.int64(0)), item_id,
                          static_cast<ImageRole>(stmt.int64(1)), stmt.text(2), stmt.text(3),
                          static_cast<std::uint64_t>(stmt.int64(4)), {}};
        if (!media_root.empty()) {
            image.path = media_root / media::relative_path(image.sha256, image.extension);
        }
        images.push_back(std::move(image));
    }
    return images;
}

void set_lock_timeout(sql::Db& db) {
    db.exec(("PRAGMA busy_timeout = " + std::to_string(kLockTimeout.count())).c_str());
}

void bind_fields(sql::Stmt& stmt, const CatalogItem& item) {
    stmt.bind(1, static_cast<std::int64_t>(item.type))
        .bind(2, item.title)
        .bind(3, item.creator)
        .bind(4, std::int64_t{item.release_year})
        .bind(5, item.external_id)
        .bind(6, item.notes);
}

void validate(const CatalogItem& item) {
    if (item.type != MediaType::Book && item.type != MediaType::CD &&
        item.type != MediaType::DVD) {
        throw Error(ErrorCode::InvalidArgument, "unknown media type");
    }
    // SQLite's NOCASE collation stops comparing at a NUL byte.
    if (item.title.find('\0') != std::string::npos) {
        throw Error(ErrorCode::InvalidArgument, "title contains a NUL byte");
    }
}

} // namespace

struct CatalogRepository::Impl {
    explicit Impl(const char* db_path, sql::Db::Access access = sql::Db::Access::ReadWrite)
        : access(access), db(db_path, access) {}

    void reset_cursors() {
        // Finish both queries before writing so an active read snapshot does not
        // block promotion to a write transaction.
        items.stmt.reset();
        summaries.stmt.reset();
    }

    fs::path library_dir;
    fs::path media_root;
    const sql::Db::Access access;
    sql::Db db;
    OrderedCursor items;
    OrderedCursor summaries;

    bool item_exists(std::uint64_t id) {
        sql::Stmt stmt(db, "SELECT 1 FROM items WHERE id = ?");
        return stmt.bind(1, static_cast<std::int64_t>(id)).step();
    }
};

struct CatalogRepository::ReadSnapshot::Impl {
    Impl(const char* db_path, const fs::path& media_root)
        : media_root(media_root), db(db_path, sql::Db::Access::ReadOnly) {
        set_lock_timeout(db);
        db.exec("BEGIN");
        // BEGIN is deferred; the first table access pins the database snapshot.
        sql::Stmt pin(db, "SELECT 1 FROM items LIMIT 1");
        pin.step();
    }

    fs::path media_root;
    sql::Db db;
    OrderedCursor items;
    OrderedCursor summaries;
};

CatalogRepository::ReadSnapshot::ReadSnapshot(const char* db_path, const fs::path& media_root)
    : impl_(std::make_unique<Impl>(db_path, media_root)) {}
CatalogRepository::ReadSnapshot::ReadSnapshot(ReadSnapshot&&) noexcept = default;
CatalogRepository::ReadSnapshot& CatalogRepository::ReadSnapshot::operator=(ReadSnapshot&&) noexcept =
    default;
CatalogRepository::ReadSnapshot::~ReadSnapshot() = default;

std::optional<CatalogItem> CatalogRepository::ReadSnapshot::find_by_id(std::uint64_t id) const {
    return find_item(impl_->db, id);
}

std::uint64_t CatalogRepository::ReadSnapshot::count() const {
    return count_items(impl_->db);
}

std::optional<CatalogItem> CatalogRepository::ReadSnapshot::item_at(std::uint64_t index) {
    return impl_->items.at(impl_->db, index, kItemColumns, read_item);
}

std::optional<CatalogItemSummary> CatalogRepository::ReadSnapshot::summary_at(std::uint64_t index) {
    return impl_->summaries.at(impl_->db, index, kSummaryColumns, read_summary);
}

std::vector<ImageRecord> CatalogRepository::ReadSnapshot::images(std::uint64_t item_id) const {
    return read_images(impl_->db, impl_->media_root, item_id);
}

CatalogRepository CatalogRepository::open(const fs::path& library_dir, WalCheckpoint checkpoint) {
    if (library_dir.empty()) {
        throw Error(ErrorCode::InvalidArgument, "library directory is empty");
    }
    const fs::path root = fs::absolute(library_dir);
    fs::create_directories(root);
    auto impl = std::make_unique<Impl>(path_to_utf8(root / "catalog.db").c_str());
    impl->library_dir = root;
    impl->media_root = root / "media";
    set_lock_timeout(impl->db);
    impl->db.exec("PRAGMA foreign_keys = ON");
    sql::migrate(impl->db);
    impl->db.enable_wal(kLockTimeout);
    if (checkpoint == WalCheckpoint::AfterWrite) {
        impl->db.defer_wal_checkpoint();
    }
    return CatalogRepository(std::move(impl));
}

CatalogRepository CatalogRepository::open_read_only(const fs::path& library_dir) {
    if (library_dir.empty()) {
        throw Error(ErrorCode::InvalidArgument, "library directory is empty");
    }
    const fs::path root = fs::absolute(library_dir);
    auto impl = std::make_unique<Impl>(path_to_utf8(root / "catalog.db").c_str(),
                                       sql::Db::Access::ReadOnly);
    impl->library_dir = root;
    impl->media_root = root / "media";
    set_lock_timeout(impl->db);
    impl->db.exec("PRAGMA foreign_keys = ON");
    // Read the version and schema in the same snapshot if another opener migrates it.
    impl->db.exec("BEGIN");
    sql::validate_existing(impl->db);
    impl->db.exec("COMMIT");
    return CatalogRepository(std::move(impl));
}

CatalogRepository CatalogRepository::in_memory() {
    auto impl = std::make_unique<Impl>(":memory:");
    sql::migrate(impl->db);
    return CatalogRepository(std::move(impl));
}

CatalogRepository::CatalogRepository(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
CatalogRepository::CatalogRepository(CatalogRepository&&) noexcept = default;
CatalogRepository& CatalogRepository::operator=(CatalogRepository&&) noexcept = default;
CatalogRepository::~CatalogRepository() = default;

std::uint64_t CatalogRepository::add(const CatalogItem& item) {
    validate(item);
    impl_->reset_cursors();
    sql::Stmt stmt(impl_->db, "INSERT INTO items (type, title, creator, release_year, "
                              "external_id, notes) VALUES (?, ?, ?, ?, ?, ?)");
    bind_fields(stmt, item);
    stmt.step();
    return static_cast<std::uint64_t>(impl_->db.last_insert_rowid());
}

bool CatalogRepository::update(const CatalogItem& item) {
    validate(item);
    if (!valid_id(item.id)) {
        return false;
    }
    impl_->reset_cursors();
    sql::Stmt stmt(impl_->db, "UPDATE items SET type = ?, title = ?, creator = ?, "
                              "release_year = ?, external_id = ?, notes = ?, "
                              "updated_at = unixepoch() WHERE id = ?");
    bind_fields(stmt, item);
    stmt.bind(7, static_cast<std::int64_t>(item.id)).step();
    return impl_->db.changes() > 0;
}

bool CatalogRepository::remove(std::uint64_t id) {
    if (!valid_id(id)) {
        return false;
    }
    impl_->reset_cursors();
    sql::Stmt stmt(impl_->db, "DELETE FROM items WHERE id = ?");
    stmt.bind(1, static_cast<std::int64_t>(id)).step();
    return impl_->db.changes() > 0;
}

void CatalogRepository::checkpoint_wal_if_needed() noexcept {
    impl_->db.checkpoint_wal_if_needed();
}

std::optional<CatalogItem> CatalogRepository::find_by_id(std::uint64_t id) const {
    return find_item(impl_->db, id);
}

std::uint64_t CatalogRepository::count() const {
    return count_items(impl_->db);
}

std::optional<CatalogItem> CatalogRepository::item_at(std::uint64_t index, ItemOrder order) {
    return impl_->items.at(impl_->db, index, kItemColumns, read_item, order);
}

std::optional<CatalogItemSummary> CatalogRepository::summary_at(std::uint64_t index, ItemOrder order) {
    return impl_->summaries.at(impl_->db, index, kSummaryColumns, read_summary, order);
}

std::vector<CatalogItem> CatalogRepository::list() const {
    return read_list(impl_->db, kItemColumns, read_item);
}

std::vector<CatalogItemSummary> CatalogRepository::list_summaries() const {
    return read_list(impl_->db, kSummaryColumns, read_summary);
}

CatalogRepository::ReadSnapshot CatalogRepository::read_snapshot() const {
    if (library_dir().empty()) {
        throw Error(ErrorCode::InvalidArgument, "read snapshots require a file-backed catalog");
    }
    return ReadSnapshot(impl_->db.filename(), impl_->media_root);
}

std::uint64_t CatalogRepository::add_image(std::uint64_t item_id, ImageRole role,
                                           const fs::path& source) {
    if (impl_->media_root.empty()) {
        throw Error(ErrorCode::InvalidArgument, "an in-memory catalog cannot store images");
    }
    if (impl_->access == sql::Db::Access::ReadOnly) {
        throw Error(ErrorCode::Io, "cannot import an image into a read-only catalog");
    }
    if (role != ImageRole::Cover && role != ImageRole::Photo) {
        throw Error(ErrorCode::InvalidArgument, "unknown image role");
    }
    impl_->reset_cursors();
    sql::Transaction tx(impl_->db);
    if (!valid_id(item_id) || !impl_->item_exists(item_id)) {
        throw Error(ErrorCode::NotFound, "no catalog item " + std::to_string(item_id));
    }
    // Flush and publish the file before committing the row that references it.
    const auto stored = media::store(impl_->media_root, source);

    sql::Stmt existing(impl_->db, kFindImageSql);
    existing.bind(kImageItemIdParam, static_cast<std::int64_t>(item_id))
        .bind(kImageSha256Param, stored.sha256);
    std::optional<std::int64_t> reused;
    if (existing.step()) {
        reused = existing.int64(0);
        if (role == ImageRole::Photo || existing.int64(1) == static_cast<int>(ImageRole::Cover)) {
            tx.commit();
            return static_cast<std::uint64_t>(*reused);
        }
    }
    std::int64_t position = 0;
    if (role == ImageRole::Cover) {
        sql::Stmt demote(impl_->db, "UPDATE images SET role = 1, position = "
                                    "(SELECT coalesce(max(position), -1) + 1 FROM images "
                                    "WHERE item_id = ?1 AND role = 1) "
                                    "WHERE item_id = ?1 AND role = 0");
        demote.bind(1, static_cast<std::int64_t>(item_id)).step();
    } else {
        sql::Stmt next(impl_->db, "SELECT coalesce(max(position), -1) + 1 FROM images "
                                  "WHERE item_id = ? AND role = 1");
        next.bind(1, static_cast<std::int64_t>(item_id)).step();
        position = next.int64(0);
    }
    if (reused) {
        sql::Stmt promote(impl_->db, "UPDATE images SET role = 0, position = 0 WHERE id = ?");
        promote.bind(1, *reused).step();
        tx.commit();
        return static_cast<std::uint64_t>(*reused);
    }
    sql::Stmt insert(impl_->db, "INSERT INTO images (item_id, role, sha256, extension, bytes, "
                                "position) VALUES (?, ?, ?, ?, ?, ?)");
    insert.bind(1, static_cast<std::int64_t>(item_id))
        .bind(2, static_cast<std::int64_t>(role))
        .bind(3, stored.sha256)
        .bind(4, stored.extension)
        .bind(5, static_cast<std::int64_t>(stored.bytes))
        .bind(6, position)
        .step();
    const auto id = static_cast<std::uint64_t>(impl_->db.last_insert_rowid());
    tx.commit();
    return id;
}

std::vector<ImageRecord> CatalogRepository::images(std::uint64_t item_id) const {
    return read_images(impl_->db, impl_->media_root, item_id);
}

bool CatalogRepository::remove_image(std::uint64_t image_id) {
    if (!valid_id(image_id)) {
        return false;
    }
    impl_->reset_cursors();
    sql::Stmt stmt(impl_->db, "DELETE FROM images WHERE id = ?");
    stmt.bind(1, static_cast<std::int64_t>(image_id)).step();
    return impl_->db.changes() > 0;
}

ImageFileState CatalogRepository::image_file_state(const ImageRecord& image) {
    return image.path.empty() ? ImageFileState::Missing : media::probe_file_state(image.path);
}

std::vector<MediaProblem> CatalogRepository::check(bool rehash) const {
    std::vector<MediaProblem> problems;
    if (impl_->media_root.empty()) {
        return problems;
    }
    // An unfinished enumeration would pin an older read snapshot.
    impl_->reset_cursors();
    // A plain check only opens each file and reads its first byte; rehash reads it all.
    // Rows that share content are checked once.
    std::map<fs::path, std::optional<MediaProblem::Kind>> verdicts;
    sql::Stmt stmt(impl_->db, "SELECT id, item_id, sha256, extension FROM images "
                              "ORDER BY item_id, role, position, id");
    while (stmt.step()) {
        const auto sha256 = stmt.text(2);
        const fs::path path = impl_->media_root / media::relative_path(sha256, stmt.text(3));
        auto [it, inserted] = verdicts.try_emplace(path);
        if (inserted) {
            const auto state = media::probe_file_state(path);
            if (state == ImageFileState::Missing) {
                it->second = MediaProblem::Kind::Missing;
            } else if (state == ImageFileState::Unavailable) {
                it->second = MediaProblem::Kind::Unreadable;
            } else if (rehash) {
                const auto actual = media::hash_file(path);
                if (!actual) {
                    it->second = MediaProblem::Kind::Unreadable;
                } else if (*actual != sha256) {
                    it->second = MediaProblem::Kind::Mismatch;
                }
            }
        }
        if (it->second) {
            problems.push_back({*it->second, static_cast<std::uint64_t>(stmt.int64(0)),
                                static_cast<std::uint64_t>(stmt.int64(1)), path});
        }
    }
    return problems;
}

const fs::path& CatalogRepository::library_dir() const noexcept {
    return impl_->library_dir;
}

} // namespace pluteus
