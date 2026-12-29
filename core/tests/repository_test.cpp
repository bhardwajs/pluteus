#include "pluteus/error.hpp"
#include "pluteus/repository.hpp"

#include <sqlite3.h>

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <new>
#include <random>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <vector>

#ifndef _WIN32
#include <sys/stat.h>
#endif
#ifdef PLUTEUS_TEST_WRAP_FDOPEN
#include <unistd.h>
#endif

#define CHECK(condition)                                                        \
    do {                                                                        \
        if (!(condition)) {                                                     \
            std::fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, \
                         #condition);                                           \
            return EXIT_FAILURE;                                                \
        }                                                                       \
    } while (false)

namespace fs = std::filesystem;
using pluteus::CatalogRepository;
using pluteus::ErrorCode;
using pluteus::ImageRole;
using pluteus::MediaProblem;
using pluteus::MediaType;

namespace {

constexpr std::string_view kPng = "\x89PNG\r\n\x1A\ncover";
constexpr std::string_view kPngSha = "401326cb307d7998aeec563482b28743a05152934359f5ceb397ff42cb9122b6";
constexpr std::string_view kJpg = "\xFF\xD8\xFFphoto";
constexpr std::string_view kJpgSha = "923baf0055bf842000531f4ea36e4b392605926b92b79c2fd1d9967f5b6283fc";

#ifdef PLUTEUS_TEST_WRAP_FDOPEN
const struct stat* fail_reads_for = nullptr;

struct ReadFailure {
    int fd;
    bool read_prefix = false;
};
#endif

struct TempDir {
    TempDir() : TempDir(fs::temp_directory_path(), [random = std::random_device{}]() mutable {
        return "pluteus-test-" + std::to_string(random());
    }) {}

    TempDir(const fs::path& parent, auto&& next_name) {
        for (int attempt = 0; attempt < 100; ++attempt) {
            auto candidate = parent / next_name();
            std::error_code error;
            if (fs::create_directory(candidate, error)) {
                path.swap(candidate);
                return;
            }
            if (error && error != std::errc::file_exists) {
                throw fs::filesystem_error("create test directory", candidate, error);
            }
        }
        throw fs::filesystem_error("could not claim test directory", parent,
                                   std::make_error_code(std::errc::file_exists));
    }
    ~TempDir() {
        std::error_code ignored;
        fs::remove_all(path, ignored);
    }
    fs::path path;
};

int test_temp_dir_collision() {
    TempDir parent;
    const auto occupied = parent.path / "occupied";
    CHECK(fs::create_directory(occupied));
    const auto file = parent.path / "existing-file";
    std::ofstream(file) << "keep";
    CHECK(fs::is_regular_file(file));
    const auto fresh = parent.path / "fresh";
    {
        const char* names[] = {"occupied", "existing-file", "fresh"};
        unsigned index = 0;
        TempDir dir(parent.path, [&] { return names[index++ % 3]; });
        CHECK(dir.path == fresh && fs::is_directory(fresh));
    }
    CHECK(fs::is_directory(occupied) && fs::is_regular_file(file) && !fs::exists(fresh));
    return EXIT_SUCCESS;
}

void write_file(const fs::path& path, std::string_view bytes) {
    std::ofstream(path, std::ios::binary).write(bytes.data(), std::ssize(bytes));
}

ErrorCode error_of(auto&& operation) {
    try {
        operation();
    } catch (const pluteus::Error& error) {
        return error.code();
    }
    return ErrorCode::Internal;
}

bool create_database(const fs::path& path, const char* sql) {
    const auto path_utf8 = path.u8string();
    sqlite3* db = nullptr;
    if (sqlite3_open(reinterpret_cast<const char*>(path_utf8.c_str()), &db) != SQLITE_OK) {
        if (db) {
            sqlite3_close(db);
        }
        return false;
    }
    const int rc = sqlite3_exec(db, sql, nullptr, nullptr, nullptr);
    sqlite3_close(db);
    return rc == SQLITE_OK;
}

std::string journal_mode(const fs::path& path) {
    const auto path_utf8 = path.u8string();
    sqlite3* db = nullptr;
    if (sqlite3_open(reinterpret_cast<const char*>(path_utf8.c_str()), &db) != SQLITE_OK) {
        if (db) {
            sqlite3_close(db);
        }
        return {};
    }
    sqlite3_stmt* stmt = nullptr;
    std::string mode;
    if (sqlite3_prepare_v2(db, "PRAGMA journal_mode", -1, &stmt, nullptr) == SQLITE_OK &&
        sqlite3_step(stmt) == SQLITE_ROW) {
        const auto* text = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 0));
        if (text) {
            mode = text;
        }
    }
    sqlite3_finalize(stmt);
    sqlite3_close(db);
    return mode;
}

std::int64_t schema_version(const fs::path& path) {
    const auto path_utf8 = path.u8string();
    sqlite3* db = nullptr;
    if (sqlite3_open_v2(reinterpret_cast<const char*>(path_utf8.c_str()), &db,
                        SQLITE_OPEN_READONLY, nullptr) != SQLITE_OK) {
        if (db) {
            sqlite3_close(db);
        }
        return -1;
    }
    sqlite3_stmt* stmt = nullptr;
    std::int64_t version = -1;
    if (sqlite3_prepare_v2(db, "PRAGMA user_version", -1, &stmt, nullptr) == SQLITE_OK &&
        sqlite3_step(stmt) == SQLITE_ROW) {
        version = sqlite3_column_int64(stmt, 0);
    }
    sqlite3_finalize(stmt);
    sqlite3_close(db);
    return version;
}

int test_items() {
    auto repo = CatalogRepository::in_memory();
    CHECK(repo.count() == 0 && repo.list().empty());
    CHECK(!repo.find_by_id(42));
    const auto zebra = repo.add({0, MediaType::CD, "zebra", "Artist", 2025, "", ""});
    const auto apple = repo.add({99, MediaType::Book, "Apple", "Author", 2024, "isbn", "notes"});
    CHECK(zebra != 0 && apple != 0 && zebra != apple);
    CHECK(repo.count() == 2);
    const auto items = repo.list();
    CHECK(items.size() == 2 && items[0].id == apple && items[1].id == zebra);

    auto item = repo.find_by_id(apple);
    CHECK(item && item->title == "Apple" && item->external_id == "isbn");
    item->notes = "signed";
    item->type = MediaType::DVD;
    CHECK(repo.update(*item));
    CHECK(repo.find_by_id(apple)->notes == "signed" &&
          repo.find_by_id(apple)->type == MediaType::DVD);
    CHECK(!repo.update({12345, MediaType::Book, "x", "y", 0, "", ""}));
    CHECK(error_of([&] { repo.add({0, static_cast<MediaType>(7), "x", "y", 0, "", ""}); }) ==
          ErrorCode::InvalidArgument);

    // Delete the highest ID; a plain INTEGER PRIMARY KEY would reuse it.
    CHECK(apple > zebra);
    CHECK(repo.remove(apple) && !repo.remove(apple) && repo.count() == 1);
    const auto after_delete = repo.add({0, MediaType::Book, "New", "Author", 2025, "", ""});
    CHECK(after_delete > apple);
    CHECK(error_of([&] { repo.add_image(zebra, ImageRole::Cover, "x.png"); }) ==
          ErrorCode::InvalidArgument);
    return EXIT_SUCCESS;
}

int test_title_rejects_nul() {
    auto repo = CatalogRepository::in_memory();
    pluteus::CatalogItem item{0, MediaType::Book, "Title", "Author", 2020, "",
                              std::string("a\0b", 3)};
    item.id = repo.add(item);
    item.title = std::string("a\0z", 3);
    CHECK(error_of([&] { repo.add(item); }) == ErrorCode::InvalidArgument);
    CHECK(error_of([&] { repo.update(item); }) == ErrorCode::InvalidArgument);
    const auto stored = repo.find_by_id(item.id);
    CHECK(repo.count() == 1 && stored && stored->title == "Title" && stored->notes == item.notes);
    return EXIT_SUCCESS;
}

int test_persistence_and_versions() {
    TempDir dir;
    const auto library = dir.path / "library";
    std::uint64_t id = 0;
    {
        auto repo = CatalogRepository::open(library);
        CHECK(repo.library_dir().is_absolute());
        id = repo.add({0, MediaType::Book, "Kept", "Author", 2020, "", ""});
    }
    {
        auto repo = CatalogRepository::open(library);
        CHECK(repo.count() == 1 && repo.find_by_id(id)->title == "Kept");
    }

    const auto path_utf8 = (library / "catalog.db").u8string();
    sqlite3* connection = nullptr;
    const auto rc = sqlite3_open(reinterpret_cast<const char*>(path_utf8.c_str()), &connection);
    const std::unique_ptr<sqlite3, decltype(&sqlite3_close)> writer(connection, sqlite3_close);
    CHECK(rc == SQLITE_OK);
    CHECK(sqlite3_exec(writer.get(), "PRAGMA user_version = 999; BEGIN IMMEDIATE",
                       nullptr, nullptr, nullptr) == SQLITE_OK);
    CHECK(error_of([&] { CatalogRepository::open(library); }) == ErrorCode::UnsupportedVersion);

    const auto other = dir.path / "other";
    fs::create_directories(other);
    write_file(other / "catalog.db", "this is not a database, just some text padding it out");
    CHECK(error_of([&] { CatalogRepository::open(other); }) == ErrorCode::Corrupt);

    const auto negative = dir.path / "negative";
    fs::create_directories(negative);
    CHECK(create_database(negative / "catalog.db",
                          "PRAGMA application_id = 0x504C5453; PRAGMA user_version = -1;"));
    CHECK(error_of([&] { CatalogRepository::open(negative); }) == ErrorCode::Corrupt);

    const auto unmarked_version = dir.path / "unmarked-version";
    fs::create_directories(unmarked_version);
    CHECK(create_database(unmarked_version / "catalog.db", "PRAGMA user_version = 1;"));
    CHECK(error_of([&] { CatalogRepository::open(unmarked_version); }) == ErrorCode::Corrupt);
    CHECK(journal_mode(unmarked_version / "catalog.db") == "delete");

    const auto unrelated_schema = dir.path / "unrelated-schema";
    fs::create_directories(unrelated_schema);
    CHECK(create_database(unrelated_schema / "catalog.db",
                          "CREATE TABLE unrelated (id INTEGER);"));
    CHECK(error_of([&] { CatalogRepository::open(unrelated_schema); }) == ErrorCode::Corrupt);

    const auto marked_but_missing = dir.path / "marked-but-missing";
    fs::create_directories(marked_but_missing);
    CHECK(create_database(marked_but_missing / "catalog.db",
                          "PRAGMA application_id = 0x504C5453; PRAGMA user_version = 1;"));
    CHECK(error_of([&] { CatalogRepository::open(marked_but_missing); }) == ErrorCode::Corrupt);

    const auto marked_but_incomplete = dir.path / "marked-but-incomplete";
    fs::create_directories(marked_but_incomplete);
    const auto incomplete_db = marked_but_incomplete / "catalog.db";
    CHECK(create_database(incomplete_db,
                          "CREATE TABLE items (id INTEGER PRIMARY KEY, title TEXT NOT NULL);"
                          "PRAGMA application_id = 0x504C5453; PRAGMA user_version = 1;"));
    CHECK(error_of([&] { CatalogRepository::open(marked_but_incomplete); }) == ErrorCode::Corrupt);
    CHECK(journal_mode(incomplete_db) == "delete");

    const auto invalid_key = dir.path / "invalid-key";
    const auto invalid_key_db = invalid_key / "catalog.db";
    // Keep the other columns and constraints identical to the shipped declaration.
    for (const std::string_view key : {"INTEGER PRIMARY KEY", "INTEGER", "INT PRIMARY KEY",
                                      "INTEGER PRIMARY KEY DESC",
                                      "INTEGER PRIMARY KEY /* AUTOINCREMENT */",
                                      "INTEGER PRIMARY KEY, WITHOUT ROWID"}) {
        const bool without_rowid = key.ends_with(", WITHOUT ROWID");
        const auto id_type = without_rowid ? std::string_view("INTEGER PRIMARY KEY") : key;
        auto sql = std::string("DROP TABLE items; CREATE TABLE items (\n    id ") +
                   std::string(id_type) + R"sql(,
    type INTEGER NOT NULL CHECK (type BETWEEN 0 AND 2),
    title TEXT NOT NULL,
    creator TEXT NOT NULL,
    release_year INTEGER NOT NULL,
    external_id TEXT NOT NULL DEFAULT '',
    notes TEXT NOT NULL DEFAULT '',
    created_at INTEGER NOT NULL DEFAULT (unixepoch()),
    updated_at INTEGER NOT NULL DEFAULT (unixepoch())
) STRICT)sql";
        if (without_rowid) {
            sql += ", WITHOUT ROWID";
        }
        sql += "; CREATE INDEX items_by_title ON items (title COLLATE NOCASE, id);";
        // Dropping items leaves SQLite's sqlite_sequence table in the catalog.
        CatalogRepository::open(invalid_key);
        CHECK(create_database(invalid_key_db, "PRAGMA journal_mode = DELETE"));
        CHECK(journal_mode(invalid_key_db) == "delete");
        CHECK(create_database(invalid_key_db, sql.c_str()));
        CHECK(error_of([&] { CatalogRepository::open(invalid_key); }) == ErrorCode::Corrupt);
        CHECK(journal_mode(invalid_key_db) == "delete");
        CHECK(fs::remove(invalid_key_db));
    }
    return EXIT_SUCCESS;
}

int test_migrate_v1_images() {
    TempDir dir;
    const auto older = dir.path / "older";
    fs::create_directories(older);
    const auto older_db = older / "catalog.db";
    CHECK(create_database(
        older_db,
        "CREATE TABLE items (\n"
        "    id INTEGER PRIMARY KEY AUTOINCREMENT,\n"
        "    type INTEGER NOT NULL CHECK (type BETWEEN 0 AND 2),\n"
        "    title TEXT NOT NULL,\n"
        "    creator TEXT NOT NULL,\n"
        "    release_year INTEGER NOT NULL,\n"
        "    external_id TEXT NOT NULL DEFAULT '',\n"
        "    notes TEXT NOT NULL DEFAULT '',\n"
        "    created_at INTEGER NOT NULL DEFAULT (unixepoch()),\n"
        "    updated_at INTEGER NOT NULL DEFAULT (unixepoch())\n"
        ") STRICT;"
        "CREATE INDEX items_by_title ON items (title COLLATE NOCASE, id);"
        "PRAGMA application_id = 0x504C5453; PRAGMA user_version = 1;"
        "INSERT INTO items (id, type, title, creator, release_year)"
        " VALUES (7, 0, 'Existing', 'Author', 2025);"));
    CHECK(error_of([&] { CatalogRepository::open_read_only(older); }) ==
          ErrorCode::UnsupportedVersion);
    CHECK(schema_version(older_db) == 1 && journal_mode(older_db) == "delete");
    const auto malformed = dir.path / "malformed";
    fs::create_directory(malformed);
    const auto malformed_db = malformed / "catalog.db";
    CHECK(fs::copy_file(older_db, malformed_db));
    CHECK(create_database(malformed_db, "CREATE TABLE images (unexpected INTEGER)"));
    CHECK(error_of([&] { CatalogRepository::open_read_only(malformed); }) == ErrorCode::Corrupt);
    CHECK(error_of([&] { CatalogRepository::open(malformed); }) == ErrorCode::Corrupt);
    CHECK(schema_version(malformed_db) == 1 && journal_mode(malformed_db) == "delete");
    CHECK(create_database(malformed_db, "PRAGMA user_version = 0"));
    CHECK(error_of([&] { CatalogRepository::open_read_only(malformed); }) == ErrorCode::Corrupt);
    const auto source = dir.path / "cover.png";
    write_file(source, kPng);
    std::uint64_t image = 0;
    {
        auto migrated = CatalogRepository::open(older);
        CHECK(schema_version(older_db) == 2 && migrated.count() == 1);
        const auto existing = migrated.find_by_id(7);
        CHECK(existing && existing->title == "Existing");
        CHECK(migrated.add({0, MediaType::CD, "Migrated", "Artist", 2025, "", ""}) == 8);
        image = migrated.add_image(7, ImageRole::Cover, source);
    }
    const auto images = CatalogRepository::open(older).images(7);
    CHECK(images.size() == 1 && images[0].id == image && fs::is_regular_file(images[0].path));
    return EXIT_SUCCESS;
}

int test_read_only_open() {
    TempDir dir;
    const auto missing = dir.path / "missing-library";
    CHECK(error_of([&] { CatalogRepository::open_read_only(missing); }) == ErrorCode::Io);
    CHECK(!fs::exists(missing));

    const auto current = dir.path / "current";
    const auto source = dir.path / "cover.png";
    write_file(source, kPng);
    {
        auto writable = CatalogRepository::open(current);
        writable.add({0, MediaType::Book, "Read only", "Author", 2025, "", ""});
    }
    {
        auto readonly = CatalogRepository::open_read_only(current);
        CHECK(readonly.count() == 1 && readonly.check(false).empty());
        CHECK(error_of([&] {
                  readonly.add({0, MediaType::Book, "No write", "Author", 2025, "", ""});
              }) == ErrorCode::Io);
        CHECK(error_of([&] { readonly.add_image(1, ImageRole::Cover, source); }) == ErrorCode::Io);
        CHECK(readonly.images(1).empty());
    }
    CHECK(schema_version(current / "catalog.db") == 2 && !fs::exists(current / "media"));
    return EXIT_SUCCESS;
}

int test_items_schema_objects() {
    TempDir dir;
    std::size_t index = 0;
    for (const auto* sql : {
             "DROP INDEX items_by_title",
             "DROP INDEX items_by_title; CREATE INDEX items_by_title ON items(title, id)",
             "CREATE UNIQUE INDEX unexpected_title ON items(title)",
             "CREATE TRIGGER discard_items AFTER INSERT ON items "
             "BEGIN DELETE FROM items WHERE id = NEW.id; END",
             "CREATE TRIGGER discard_items AFTER INSERT ON ITEMS "
             "BEGIN DELETE FROM items WHERE id = NEW.id; END",
             "CREATE TABLE loans (item_id INTEGER REFERENCES items(id) ON DELETE RESTRICT)",
         }) {
        const auto library = dir.path / std::to_string(index++);
        const auto db = library / "catalog.db";
        CatalogRepository::open(library);
        CHECK(create_database(db, "PRAGMA journal_mode = DELETE"));
        CHECK(journal_mode(db) == "delete");
        CHECK(create_database(db, sql));
        CHECK(error_of([&] { CatalogRepository::open(library); }) == ErrorCode::Corrupt);
        CHECK(journal_mode(db) == "delete");
    }
    return EXIT_SUCCESS;
}

int test_read_snapshots() {
    TempDir dir;
    auto reader = CatalogRepository::open(dir.path);
    auto writer = CatalogRepository::open(dir.path);
    auto empty = reader.read_snapshot();
    const auto banana = writer.add({0, MediaType::Book, "Banana", "Author", 2020, "", ""});
    const auto apple = writer.add({0, MediaType::CD, "apple", "Artist", 2021, "ref", "notes"});
    const auto upper = writer.add({0, MediaType::DVD, "APPLE", "Director", 2022, "", ""});
    CHECK(empty.count() == 0 && !empty.find_by_id(apple));
    CHECK(!empty.item_at(0) && !empty.summary_at(0));

    auto old = reader.read_snapshot();
    CHECK(writer.update({apple, MediaType::CD, "zebra", "Artist", 2021, "ref", "new notes"}));
    CHECK(writer.remove(banana));
    const auto apricot = writer.add({0, MediaType::Book, "Apricot", "Author", 2023, "", ""});

    CHECK(old.count() == 3 && !old.find_by_id(apricot));
    const auto found = old.find_by_id(apple);
    CHECK(found && found->title == "apple" && found->notes == "notes");
    const std::uint64_t order[] = {apple, upper, banana};
    for (const auto index : {0u, 1u, 2u, 1u, 0u}) {
        const auto item = old.item_at(index);
        const auto summary = old.summary_at(index);
        CHECK(item && summary && item->id == order[index] && summary->id == order[index]);
        CHECK(summary->title == item->title && summary->creator == item->creator &&
              summary->type == item->type && summary->release_year == item->release_year);
    }
    CHECK(!old.item_at(3) && !old.summary_at(3));

    auto fresh = reader.read_snapshot();
    CHECK(fresh.count() == 3 && !fresh.find_by_id(banana) && fresh.find_by_id(apricot));
    const auto updated = fresh.item_at(2);
    CHECK(updated && updated->id == apple && updated->title == "zebra" &&
          updated->notes == "new notes");
    const auto summaries = reader.list_summaries();
    CHECK(summaries.size() == 3 && summaries[0].id == upper && summaries[1].id == apricot &&
          summaries[2].id == apple);
    CHECK(error_of([] { CatalogRepository::in_memory().read_snapshot(); }) ==
          ErrorCode::InvalidArgument);
    return EXIT_SUCCESS;
}

int test_deferred_wal_checkpoint() {
    TempDir dir;
    auto writer = CatalogRepository::open(dir.path, CatalogRepository::WalCheckpoint::AfterWrite);
    pluteus::CatalogItem item{0, MediaType::Book, "Title", "Author", 2020, "", "a"};
    item.id = writer.add(item);
    const auto wal = dir.path / "catalog.db-wal";
    const auto update = [&] {
        item.notes[0] = item.notes[0] == 'a' ? 'b' : 'a';
        return writer.update(item);
    };
    constexpr int writes = 1100; // Each committed update adds at least one WAL frame.
    for (int i = 0; i < writes; ++i) {
        CHECK(update());
    }
    const auto initial_size = fs::file_size(wal);
    CHECK(update());
    CHECK(fs::file_size(wal) > initial_size);
    writer.checkpoint_wal_if_needed();
    const auto reusable_size = fs::file_size(wal);
    CHECK(update());
    CHECK(fs::file_size(wal) <= reusable_size);

    std::uintmax_t pinned_size = 0;
    {
        auto snapshot = writer.read_snapshot();
        for (int i = 0; i < 2 * writes; ++i) {
            CHECK(update());
            writer.checkpoint_wal_if_needed();
        }
        pinned_size = fs::file_size(wal);
        CHECK(pinned_size > reusable_size);
    }
    writer.checkpoint_wal_if_needed();
    for (int i = 0; i < 2 * writes; ++i) {
        CHECK(update());
        writer.checkpoint_wal_if_needed();
    }
    CHECK(fs::file_size(wal) <= pinned_size);
    return EXIT_SUCCESS;
}

int test_wal_required() {
    TempDir dir;
    auto* native = sqlite3_vfs_find(nullptr);
    CHECK(native);
    auto no_wal = *native;
    no_wal.zName = "pluteus-test-no-wal";
    no_wal.xOpen = [](sqlite3_vfs* vfs, sqlite3_filename name, sqlite3_file* file, int flags,
                      int* out_flags) {
        auto* native = vfs->pNext;
        const auto rc = native->xOpen(native, name, file, flags, out_flags);
        if (rc == SQLITE_OK && (flags & SQLITE_OPEN_MAIN_DB)) {
            static sqlite3_io_methods methods;
            methods = *file->pMethods;
            methods.iVersion = 1;
            file->pMethods = &methods;
        }
        return rc;
    };

    CHECK(sqlite3_vfs_register(&no_wal, 1) == SQLITE_OK);
    const auto result = error_of([&] { CatalogRepository::open(dir.path); });
    CHECK(sqlite3_vfs_unregister(&no_wal) == SQLITE_OK);
    CHECK(result == ErrorCode::Io);
    CHECK(journal_mode(dir.path / "catalog.db") == "delete");
    return EXIT_SUCCESS;
}

int test_readonly_error_codes() {
    TempDir dir;
    CatalogRepository::open(dir.path);
    int injected_rc = SQLITE_OK;
    auto* native = sqlite3_vfs_find(nullptr);
    CHECK(native);
    auto fault_vfs = *native;
    fault_vfs.zName = "pluteus-test-readonly-errors";
    fault_vfs.pAppData = &injected_rc;
    fault_vfs.xOpen = [](sqlite3_vfs* vfs, sqlite3_filename name, sqlite3_file* file, int flags,
                         int* out_flags) {
        const int rc = *static_cast<int*>(vfs->pAppData);
        if ((flags & SQLITE_OPEN_WAL) && rc == SQLITE_READONLY_DIRECTORY) {
            return rc;
        }
        if ((flags & (SQLITE_OPEN_MAIN_DB | SQLITE_OPEN_READONLY)) ==
                (SQLITE_OPEN_MAIN_DB | SQLITE_OPEN_READONLY) &&
            rc == SQLITE_READONLY) {
            return rc;
        }
        auto* parent = vfs->pNext;
        const int open_rc = parent->xOpen(parent, name, file, flags, out_flags);
        if (open_rc == SQLITE_OK &&
            (flags & (SQLITE_OPEN_MAIN_DB | SQLITE_OPEN_READONLY)) ==
                (SQLITE_OPEN_MAIN_DB | SQLITE_OPEN_READONLY) &&
            rc == SQLITE_READONLY_CANTINIT) {
            static sqlite3_io_methods methods;
            methods = *file->pMethods;
            // SQLite can recover from xShmMap returning CANTINIT by using a heap WAL index.
            methods.xShmLock = [](sqlite3_file*, int, int, int) {
                return SQLITE_READONLY_CANTINIT;
            };
            file->pMethods = &methods;
        }
        return open_rc;
    };

    for (const auto [rc, expected] : {
             std::pair{SQLITE_READONLY_DIRECTORY, ErrorCode::JournalUnavailable},
             std::pair{SQLITE_READONLY_CANTINIT, ErrorCode::JournalUnavailable},
             std::pair{SQLITE_READONLY, ErrorCode::Io},
         }) {
        injected_rc = rc;
        CHECK(sqlite3_vfs_register(&fault_vfs, 1) == SQLITE_OK);
        const auto result = error_of([&] { CatalogRepository::open_read_only(dir.path); });
        CHECK(sqlite3_vfs_unregister(&fault_vfs) == SQLITE_OK);
        if (result != expected) {
            std::fprintf(stderr, "SQLite fault %d: expected error %d, got %d\n", rc,
                         static_cast<int>(expected), static_cast<int>(result));
            return EXIT_FAILURE;
        }
    }
    return EXIT_SUCCESS;
}

int test_version_committed_during_open() {
    TempDir dir;
    CatalogRepository::open(dir.path);
    const auto path = (dir.path / "catalog.db").u8string();
    sqlite3* connection = nullptr;
    const auto rc = sqlite3_open(reinterpret_cast<const char*>(path.c_str()), &connection);
    const std::unique_ptr<sqlite3, decltype(&sqlite3_close)> writer(connection, sqlite3_close);
    CHECK(rc == SQLITE_OK);
    CHECK(sqlite3_exec(writer.get(), "BEGIN IMMEDIATE; PRAGMA user_version = 999",
                       nullptr, nullptr, nullptr) == SQLITE_OK);

    // Commit only when the opener has tried to acquire the migration lock.
    static sqlite3* active_writer = nullptr;
    static bool committed = false;
    active_writer = writer.get();
    committed = false;
    const auto install_trace = +[](sqlite3* db, char**, const sqlite3_api_routines*) {
        return sqlite3_trace_v2(db, SQLITE_TRACE_STMT,
            +[](unsigned, void* connection, void* stmt, void*) {
                if (std::string_view(sqlite3_sql(static_cast<sqlite3_stmt*>(stmt))) ==
                    "BEGIN IMMEDIATE") {
                    sqlite3_busy_handler(static_cast<sqlite3*>(connection), +[](void*, int attempt) {
                        if (attempt != 0) {
                            return 0;
                        }
                        committed = sqlite3_exec(active_writer, "COMMIT", nullptr, nullptr,
                                                 nullptr) == SQLITE_OK;
                        return committed ? 1 : 0;
                    }, nullptr);
                }
                return 0;
            }, db);
    };
    const auto extension = reinterpret_cast<void (*)()>(install_trace);
    CHECK(sqlite3_auto_extension(extension) == SQLITE_OK);
    const auto result = error_of([&] { CatalogRepository::open(dir.path); });
    CHECK(sqlite3_cancel_auto_extension(extension) == 1);
    active_writer = nullptr;
    CHECK(committed && result == ErrorCode::UnsupportedVersion);
    return EXIT_SUCCESS;
}

int test_open_out_of_memory() {
    TempDir dir;
    static sqlite3_mem_methods original;
    CHECK(sqlite3_shutdown() == SQLITE_OK);
    CHECK(sqlite3_config(SQLITE_CONFIG_GETMALLOC, &original) == SQLITE_OK);
    auto failing = original;
    static bool fail_allocations = false;
    failing.xMalloc = [](int size) -> void* {
        return fail_allocations ? nullptr : original.xMalloc(size);
    };
    CHECK(sqlite3_config(SQLITE_CONFIG_MALLOC, &failing) == SQLITE_OK);
    CHECK(sqlite3_initialize() == SQLITE_OK);

    fail_allocations = true;
    bool out_of_memory = false;
    try {
        CatalogRepository::open(dir.path);
    } catch (const std::bad_alloc&) {
        out_of_memory = true;
    }
    fail_allocations = false;

    CHECK(sqlite3_shutdown() == SQLITE_OK);
    CHECK(sqlite3_config(SQLITE_CONFIG_MALLOC, &original) == SQLITE_OK);
    CHECK(out_of_memory);
    return EXIT_SUCCESS;
}

int test_symlink_parent_resolution() {
#ifndef _WIN32
    TempDir dir;
    const auto target = dir.path / "real" / "subdir";
    fs::create_directories(target);
    fs::create_directory_symlink(target, dir.path / "link");
    {
        auto repo = CatalogRepository::open(dir.path / "link" / "..");
        CHECK(repo.add({0, MediaType::Book, "Target", "Author", 2020, "", ""}) > 0);
    }
    CHECK(fs::is_regular_file(dir.path / "real" / "catalog.db"));
    CHECK(!fs::exists(dir.path / "catalog.db"));
#endif
    return EXIT_SUCCESS;
}

int test_concurrent_first_open() {
    TempDir dir;
    std::vector<int> opened(8, 0);
    std::vector<std::thread> threads;
    for (auto& result : opened) {
        threads.emplace_back([&dir, &result] {
            try {
                CatalogRepository::open(dir.path / "library");
                result = 1;
            } catch (...) {
            }
        });
    }
    for (auto& thread : threads) {
        thread.join();
    }
    for (const auto result : opened) {
        CHECK(result == 1);
    }
    return EXIT_SUCCESS;
}

int test_images() {
    TempDir dir;
    write_file(dir.path / "cover.png", kPng);
    write_file(dir.path / "photo.jpeg", kJpg);
    write_file(dir.path / "notes.txt", "plain text");
    auto repo = CatalogRepository::open(dir.path / "library");
    const auto item = repo.add({0, MediaType::Book, "Book", "Author", 2020, "", ""});
    const auto other = repo.add({0, MediaType::CD, "Album", "Artist", 2021, "", ""});

    CHECK(error_of([&] { repo.add_image(9999, ImageRole::Cover, dir.path / "cover.png"); }) ==
          ErrorCode::NotFound);
    CHECK(error_of([&] { repo.add_image(item, ImageRole::Photo, dir.path / "missing.png"); }) ==
          ErrorCode::Io);
    CHECK(error_of([&] { repo.add_image(item, ImageRole::Photo, dir.path / "notes.txt"); }) ==
          ErrorCode::UnsupportedFormat);
    CHECK(!fs::exists(repo.library_dir() / "media"));

    const auto photo = repo.add_image(item, ImageRole::Photo, dir.path / "photo.jpeg");
    const auto cover = repo.add_image(item, ImageRole::Cover, dir.path / "cover.png");
    auto images = repo.images(item);
    CHECK(images.size() == 2);
    CHECK(images[0].id == cover && images[0].role == ImageRole::Cover);
    CHECK(images[0].sha256 == kPngSha && images[0].extension == "png");
    CHECK(images[0].path == repo.library_dir() / "media" / kPngSha.substr(0, 2) /
                                (std::string(kPngSha) + ".png"));
    CHECK(images[1].id == photo && images[1].sha256 == kJpgSha && images[1].extension == "jpg");
    CHECK(fs::is_regular_file(images[0].path) && fs::file_size(images[0].path) == kPng.size());

    // Re-adding content the item has reuses its record; a cover request promotes it and
    // demotes the previous cover to the end of the photos.
    CHECK(repo.add_image(item, ImageRole::Photo, dir.path / "photo.jpeg") == photo);
    CHECK(repo.add_image(item, ImageRole::Photo, dir.path / "cover.png") == cover);
    CHECK(repo.images(item)[0].id == cover);
    CHECK(repo.add_image(item, ImageRole::Cover, dir.path / "photo.jpeg") == photo);
    images = repo.images(item);
    CHECK(images.size() == 2 && images[0].id == photo && images[0].role == ImageRole::Cover &&
          images[1].id == cover && images[1].role == ImageRole::Photo);

    // Identical content shares one file, and the original source no longer matters.
    const auto shared = repo.add_image(other, ImageRole::Cover, dir.path / "cover.png");
    fs::remove(dir.path / "cover.png");
    CHECK(repo.images(other)[0].path == repo.images(item)[1].path);
    fs::remove_all(repo.library_dir() / "media");
    write_file(dir.path / "restored.png", kPng);
    CHECK(repo.add_image(item, ImageRole::Photo, dir.path / "restored.png") == cover);
    CHECK(repo.add_image(item, ImageRole::Photo, dir.path / "photo.jpeg") == photo);
    CHECK(fs::is_regular_file(images[0].path) && fs::is_regular_file(images[1].path));
    CHECK(repo.check(true).empty());

    // Removing a row keeps the file; removing an item cascades to its rows.
    CHECK(repo.remove_image(shared) && !repo.remove_image(shared));
    CHECK(fs::exists(images[1].path));
    const auto after_delete = repo.add_image(other, ImageRole::Cover, dir.path / "photo.jpeg");
    CHECK(after_delete > shared);
    CHECK(repo.remove(other) && repo.images(other).empty());
    CHECK(fs::is_regular_file(images[0].path));

    const auto replacement_source = dir.path / "replacement.gif";
    write_file(replacement_source, "GIF89a");
    const auto replacement = repo.add_image(item, ImageRole::Cover, replacement_source);
    images = repo.images(item);
    CHECK(images.size() == 3);
    CHECK(images[0].id == replacement && images[0].role == ImageRole::Cover);
    CHECK(images[1].id == cover && images[1].role == ImageRole::Photo);
    CHECK(images[2].id == photo && images[2].role == ImageRole::Photo);
    return EXIT_SUCCESS;
}

int test_missing_and_damaged_media() {
    TempDir dir;
    write_file(dir.path / "cover.png", kPng);
    write_file(dir.path / "photo.jpg", kJpg);
    auto repo = CatalogRepository::open(dir.path / "library");
    const auto item = repo.add({0, MediaType::Book, "Book", "Author", 2020, "", ""});
    const auto cover = repo.add_image(item, ImageRole::Cover, dir.path / "cover.png");
    const auto photo = repo.add_image(item, ImageRole::Photo, dir.path / "photo.jpg");
    const auto images = repo.images(item);

    fs::remove(images[0].path);
    write_file(images[1].path, "\xFF\xD8\xFF" "damaged");
    auto problems = repo.check(false);
    CHECK(problems.size() == 1 && problems[0].kind == MediaProblem::Kind::Missing &&
          problems[0].image_id == cover && problems[0].item_id == item);
    CHECK(fs::create_directory(images[0].path));
    problems = repo.check(false);
    CHECK(problems.size() == 1 && problems[0].kind == MediaProblem::Kind::Unreadable &&
          problems[0].image_id == cover);
    CHECK(error_of([&] { repo.add_image(item, ImageRole::Cover, dir.path / "cover.png"); }) ==
          ErrorCode::Io);
    CHECK(fs::is_directory(images[0].path));
    fs::remove(images[0].path);
    problems = repo.check(true);
    CHECK(problems.size() == 2 && problems[1].kind == MediaProblem::Kind::Mismatch &&
          problems[1].image_id == photo);
    CHECK(repo.images(item).size() == 2);

    // Importing the same content again restores the missing file and repairs the damaged one.
    CHECK(repo.add_image(item, ImageRole::Photo, dir.path / "cover.png") == cover);
    CHECK(repo.add_image(item, ImageRole::Photo, dir.path / "photo.jpg") == photo);
    CHECK(repo.check(true).empty() && repo.images(item).size() == 2);
    CHECK(fs::file_size(images[1].path) == kJpg.size());
#ifndef _WIN32
    fs::permissions(images[0].path, fs::perms::none);
    if (!std::ifstream(images[0].path)) {
        problems = repo.check(false);
        CHECK(problems.size() == 1 && problems[0].kind == MediaProblem::Kind::Unreadable &&
              problems[0].image_id == cover);
    }
#endif
    return EXIT_SUCCESS;
}

int test_large_image() {
    TempDir dir;
    std::string bytes = "\x89PNG\r\n\x1A\n";
    for (int i = 0; i < 140000; ++i) {
        bytes.push_back(static_cast<char>(i % 251));
    }
    const auto source = dir.path / "large.png";
    write_file(source, bytes);
    auto repo = CatalogRepository::open(dir.path / "library");
    const auto item = repo.add({0, MediaType::Book, "Book", "Author", 2020, "", ""});
    const auto id = repo.add_image(item, ImageRole::Cover, source);
    const auto images = repo.images(item);
    CHECK(images.size() == 1 && images[0].id == id);
    CHECK(images[0].sha256 == "b0df15073330ee512a91420ab25f78ab7726434b465ae68437757f4006136505");
    std::ifstream copy(images[0].path, std::ios::binary);
    CHECK(copy);
    const std::string stored((std::istreambuf_iterator<char>(copy)), {});
    CHECK(stored == bytes && repo.check(true).empty());
    return EXIT_SUCCESS;
}

#ifdef PLUTEUS_TEST_WRAP_FDOPEN
int test_media_read_error_after_probe() {
    TempDir dir;
    const auto source = dir.path / "cover.png";
    write_file(source, kPng);
    auto repo = CatalogRepository::open(dir.path / "library");
    const auto item = repo.add({0, MediaType::Book, "Book", "Author", 2020, "", ""});
    const auto image = repo.add_image(item, ImageRole::Cover, source);
    const auto path = repo.images(item).at(0).path;
    struct stat identity {};
    CHECK(::stat(path.c_str(), &identity) == 0);

    struct ScopedReadFailure {
        explicit ScopedReadFailure(const struct stat& identity) { fail_reads_for = &identity; }
        ~ScopedReadFailure() { fail_reads_for = nullptr; }
    } failure(identity);
    CHECK(repo.check(false).empty());
    const auto problems = repo.check(true);
    CHECK(problems.size() == 1 && problems[0].kind == MediaProblem::Kind::Unreadable &&
          problems[0].item_id == item && problems[0].image_id == image && problems[0].path == path);
    return EXIT_SUCCESS;
}
#endif

#ifndef _WIN32
int test_special_image_paths() {
    TempDir dir;
    const auto source = dir.path / "cover.png";
    const auto fifo = dir.path / "pipe";
    write_file(source, kPng);
    CHECK(::mkfifo(fifo.c_str(), 0600) == 0);
    auto repo = CatalogRepository::open(dir.path / "library");
    const auto item = repo.add({0, MediaType::Book, "Book", "Author", 2020, "", ""});
    CHECK(error_of([&] { repo.add_image(item, ImageRole::Cover, fifo); }) == ErrorCode::Io);
    CHECK(!fs::exists(repo.library_dir() / "media"));

    const auto source_link = dir.path / "source-link";
    fs::create_symlink(source, source_link);
    const auto id = repo.add_image(item, ImageRole::Cover, source_link);
    const auto path = repo.images(item).at(0).path;
    CHECK(fs::remove(path));
    CHECK(::mkfifo(path.c_str(), 0600) == 0);
    CHECK(repo.add_image(item, ImageRole::Cover, source) == id);
    CHECK(fs::is_regular_file(fs::symlink_status(path)));

    CHECK(fs::remove(path));
    fs::create_symlink(source, path);
    for (const bool rehash : {false, true}) {
        const auto problems = repo.check(rehash);
        CHECK(problems.size() == 1 && problems[0].kind == MediaProblem::Kind::Unreadable);
    }
    CHECK(repo.add_image(item, ImageRole::Cover, source) == id);
    CHECK(fs::is_regular_file(fs::symlink_status(path)));
    CHECK(fs::remove(source));
    CHECK(fs::is_regular_file(path));
    CHECK(repo.check(true).empty());
    return EXIT_SUCCESS;
}
#endif

int test_image_file_state_for_ancestors() {
    using pluteus::ImageFileState;
    TempDir dir;
    const auto media = dir.path / "media";
    const auto shard = media / "40";
    pluteus::ImageRecord image;
    image.path = shard / (std::string(kPngSha) + ".png");

    for (const auto& ancestor : {media, shard}) {
        CHECK(CatalogRepository::image_file_state(image) == ImageFileState::Missing);
        write_file(ancestor, "not a directory");
        CHECK(CatalogRepository::image_file_state(image) == ImageFileState::Unavailable);
        CHECK(fs::remove(ancestor));
        CHECK(fs::create_directory(ancestor));
    }
    return EXIT_SUCCESS;
}

int test_remove_image_with_active_cursor() {
    TempDir dir;
    const auto source = dir.path / "cover.png";
    write_file(source, kPng);
    auto reader = CatalogRepository::open(dir.path / "library");
    auto writer = CatalogRepository::open(reader.library_dir());
    const auto item = writer.add({0, MediaType::Book, "Book", "Author", 2020, "", ""});

    for (const bool summary : {false, true}) {
        if (summary) {
            CHECK(reader.summary_at(0).has_value());
        } else {
            CHECK(reader.item_at(0).has_value());
        }
        const auto image = writer.add_image(item, ImageRole::Cover, source);
        CHECK(reader.remove_image(image));
        CHECK(writer.images(item).empty());
    }
    return EXIT_SUCCESS;
}

int test_check_with_active_cursor() {
    TempDir dir;
    const auto source = dir.path / "cover.png";
    write_file(source, kPng);
    auto reader = CatalogRepository::open(dir.path / "library");
    auto writer = CatalogRepository::open(reader.library_dir());
    writer.add({0, MediaType::Book, "First", "Author", 2020, "", ""});

    std::size_t expected = 0;
    for (const bool summary : {false, true}) {
        if (summary) {
            CHECK(reader.summary_at(0).has_value());
        } else {
            CHECK(reader.item_at(0).has_value());
        }
        const auto item = writer.add({0, MediaType::Book, "Book", "Author", 2020, "", ""});
        writer.add_image(item, ImageRole::Cover, source);
        CHECK(fs::remove(writer.images(item).at(0).path));
        const auto problems = reader.check(false);
        CHECK(problems.size() == ++expected);
        CHECK(problems.back().item_id == item);
    }
    return EXIT_SUCCESS;
}

int test_invalid_image_path_metadata() {
    TempDir dir;
    write_file(dir.path / "cover.png", kPng);
    const auto library = dir.path / "library";
    {
        auto repo = CatalogRepository::open(library);
        const auto item = repo.add({0, MediaType::Book, "Book", "Author", 2020, "", ""});
        repo.add_image(item, ImageRole::Cover, dir.path / "cover.png");
    }

    const auto db_path = (library / "catalog.db").u8string();
    sqlite3* db = nullptr;
    CHECK(sqlite3_open(reinterpret_cast<const char*>(db_path.c_str()), &db) == SQLITE_OK);
    const int update = sqlite3_exec(
        db, "PRAGMA ignore_check_constraints = ON; UPDATE images SET sha256 = '../..'",
        nullptr, nullptr, nullptr);
    sqlite3_close(db);
    CHECK(update == SQLITE_OK);

    auto repo = CatalogRepository::open(library);
    CHECK(error_of([&] { repo.images(1); }) == ErrorCode::Corrupt);
    CHECK(error_of([&] { repo.check(false); }) == ErrorCode::Corrupt);
    return EXIT_SUCCESS;
}

} // namespace

#ifdef PLUTEUS_TEST_WRAP_FDOPEN
extern "C" std::FILE* __real_fdopen(int fd, const char* mode);

extern "C" std::FILE* __wrap_fdopen(int fd, const char* mode) {
    struct stat identity {};
    if (!fail_reads_for || ::fstat(fd, &identity) != 0 ||
        identity.st_dev != fail_reads_for->st_dev || identity.st_ino != fail_reads_for->st_ino) {
        return __real_fdopen(fd, mode);
    }

    auto failure = std::unique_ptr<ReadFailure>(new (std::nothrow) ReadFailure{fd});
    if (!failure) {
        errno = ENOMEM;
        return nullptr;
    }
    cookie_io_functions_t callbacks{};
    callbacks.read = [](void* cookie, char* buffer, std::size_t) -> ssize_t {
        auto& failure = *static_cast<ReadFailure*>(cookie);
        // Even if stdio prefetches, only one byte is returned before the injected error.
        if (!failure.read_prefix) {
            failure.read_prefix = true;
            return ::read(failure.fd, buffer, 1);
        }
        errno = EIO;
        return -1;
    };
    callbacks.close = [](void* cookie) {
        const std::unique_ptr<ReadFailure> failure(static_cast<ReadFailure*>(cookie));
        return ::close(failure->fd);
    };
    auto* stream = ::fopencookie(failure.get(), mode, callbacks);
    if (stream) {
        failure.release();
    }
    return stream;
}
#endif

int main() {
    for (const auto test : {test_open_out_of_memory, test_temp_dir_collision, test_items,
                            test_title_rejects_nul, test_persistence_and_versions,
                            test_migrate_v1_images, test_read_only_open,
                            test_items_schema_objects, test_read_snapshots,
                            test_deferred_wal_checkpoint, test_wal_required,
                            test_readonly_error_codes,
                            test_version_committed_during_open,
                            test_symlink_parent_resolution, test_concurrent_first_open,
                            test_images, test_image_file_state_for_ancestors,
                            test_missing_and_damaged_media,
#ifdef PLUTEUS_TEST_WRAP_FDOPEN
                            test_media_read_error_after_probe,
#endif
#ifndef _WIN32
                            test_special_image_paths,
#endif
                            test_large_image, test_remove_image_with_active_cursor,
                            test_check_with_active_cursor,
                            test_invalid_image_path_metadata}) {
        if (test() != EXIT_SUCCESS) {
            return EXIT_FAILURE;
        }
    }
    return EXIT_SUCCESS;
}
