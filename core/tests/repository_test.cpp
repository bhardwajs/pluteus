#include "pluteus/error.hpp"
#include "pluteus/repository.hpp"

#include <sqlite3.h>

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <new>
#include <random>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <vector>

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
using pluteus::MediaType;

namespace {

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
    std::ofstream(other / "catalog.db") << "this is not a database, just some text padding it out";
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

} // namespace

int main() {
    for (const auto test : {test_open_out_of_memory, test_temp_dir_collision, test_items,
                            test_title_rejects_nul, test_persistence_and_versions,
                            test_items_schema_objects, test_read_snapshots,
                            test_deferred_wal_checkpoint, test_wal_required,
                            test_version_committed_during_open,
                            test_symlink_parent_resolution, test_concurrent_first_open}) {
        if (test() != EXIT_SUCCESS) {
            return EXIT_FAILURE;
        }
    }
    return EXIT_SUCCESS;
}
