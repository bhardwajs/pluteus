#include "schema.hpp"

#include "pluteus/error.hpp"
#include "sqlite.hpp"

#include <array>
#include <cstdint>
#include <initializer_list>
#include <string>

namespace pluteus::sql {
namespace {

// "PLTS": identifies the file as a Pluteus catalog.
constexpr std::int64_t kApplicationId = 0x504C5453;

constexpr char kItemsSchemaV1[] = R"sql(CREATE TABLE items (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    type INTEGER NOT NULL CHECK (type BETWEEN 0 AND 2),
    title TEXT NOT NULL,
    creator TEXT NOT NULL,
    release_year INTEGER NOT NULL,
    external_id TEXT NOT NULL DEFAULT '',
    notes TEXT NOT NULL DEFAULT '',
    created_at INTEGER NOT NULL DEFAULT (unixepoch()),
    updated_at INTEGER NOT NULL DEFAULT (unixepoch())
) STRICT)sql";

constexpr char kItemsIndexV1[] = "CREATE INDEX items_by_title ON items (title COLLATE NOCASE, id)";

constexpr char kImagesSchemaV2[] = R"sql(CREATE TABLE images (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    item_id INTEGER NOT NULL REFERENCES items (id) ON DELETE CASCADE,
    role INTEGER NOT NULL CHECK (role IN (0, 1)),
    sha256 TEXT NOT NULL CHECK (length(sha256) = 64 AND sha256 NOT GLOB '*[^0-9a-f]*'),
    extension TEXT NOT NULL CHECK (extension IN ('jpg', 'png', 'gif', 'webp', 'bmp')),
    bytes INTEGER NOT NULL,
    position INTEGER NOT NULL,
    created_at INTEGER NOT NULL DEFAULT (unixepoch())
) STRICT)sql";

constexpr char kImagesByItemV2[] =
    "CREATE INDEX images_by_item ON images (item_id, role, position, id)";
constexpr char kImagesOneCoverV2[] =
    "CREATE UNIQUE INDEX images_one_cover ON images (item_id) WHERE role = 0";

// Append-only: entry N upgrades user_version N to N + 1. Never edit a released entry.
constexpr std::array<std::initializer_list<const char*>, 2> kMigrations{{
    {kItemsSchemaV1, kItemsIndexV1},
    {kImagesSchemaV2, kImagesByItemV2, kImagesOneCoverV2},
}};

std::int64_t pragma(Db& db, const char* name) {
    Stmt stmt(db, std::string("PRAGMA ") + name);
    return stmt.step() ? stmt.int64(0) : 0;
}

void validate_schema(Db& db, std::int64_t version) {
    struct Object {
        const char* name;
        const char* type;
        const char* table;
        const char* declaration;
    };
    // SQLite stores declarations without the trailing semicolon. Its metadata
    // pragmas cannot distinguish an ordinary rowid alias from AUTOINCREMENT.
    constexpr std::array<Object, 0> version_zero{};
    constexpr Object version_one[] = {
        {"items", "table", "items", kItemsSchemaV1},
        {"items_by_title", "index", "items", kItemsIndexV1},
        {"sqlite_sequence", "table", "sqlite_sequence", "CREATE TABLE sqlite_sequence(name,seq)"},
    };
    constexpr Object version_two[] = {
        {"images", "table", "images", kImagesSchemaV2},
        {"images_by_item", "index", "images", kImagesByItemV2},
        {"images_one_cover", "index", "images", kImagesOneCoverV2},
        {"items", "table", "items", kItemsSchemaV1},
        {"items_by_title", "index", "items", kItemsIndexV1},
        {"sqlite_sequence", "table", "sqlite_sequence", "CREATE TABLE sqlite_sequence(name,seq)"},
    };
    Stmt objects(db, "SELECT name, type, tbl_name, sql FROM main.sqlite_schema ORDER BY name");
    const auto validate_objects = [&](const auto& expected) {
        for (const auto& object : expected) {
            if (!objects.step() || objects.text(0) != object.name ||
                objects.text(1) != object.type || objects.text(2) != object.table ||
                objects.text(3) != object.declaration) {
                throw Error(ErrorCode::Corrupt,
                            "catalog database does not match the supported schema");
            }
        }
    };
    if (version == 0) {
        validate_objects(version_zero);
    } else if (version == 1) {
        validate_objects(version_one);
    } else if (version == 2) {
        validate_objects(version_two);
    } else {
        throw Error(ErrorCode::UnsupportedVersion, "unsupported catalog schema version");
    }
    if (objects.step()) {
        throw Error(ErrorCode::Corrupt, "catalog database contains unexpected schema objects");
    }
}

void reject_newer_version(std::int64_t version, std::int64_t target) {
    if (version > target) {
        throw Error(ErrorCode::UnsupportedVersion,
                    "catalog schema version " + std::to_string(version) +
                        " is newer than supported version " + std::to_string(target));
    }
}

} // namespace

void migrate(Db& db) {
    const auto target = static_cast<std::int64_t>(kMigrations.size());
    const auto current_application_id = pragma(db, "application_id");
    const auto current_version = pragma(db, "user_version");
    if (current_version < 0) {
        throw Error(ErrorCode::Corrupt, "negative catalog schema version");
    }
    if (current_application_id == kApplicationId) {
        reject_newer_version(current_version, target);
    }
    // Re-read under the write lock so concurrent openers cannot apply a step twice.
    Transaction tx(db);
    const auto application_id = pragma(db, "application_id");
    const auto version = pragma(db, "user_version");
    if (version < 0) {
        throw Error(ErrorCode::Corrupt, "negative catalog schema version");
    }
    if (application_id == kApplicationId) {
        reject_newer_version(version, target);
        if (version > 0) {
            validate_schema(db, version);
        }
        if (version == target) {
            tx.commit();
            return;
        }
    }
    Stmt objects(db, "SELECT count(*) FROM sqlite_schema");
    objects.step();
    const auto object_count = objects.int64(0);
    if (application_id != kApplicationId) {
        if (application_id != 0 || version != 0 || object_count != 0) {
            throw Error(ErrorCode::Corrupt, "not a Pluteus catalog database");
        }
    } else if (version == 0 && object_count != 0) {
        throw Error(ErrorCode::Corrupt, "unversioned catalog database contains schema objects");
    }
    for (auto current = version; current < target; ++current) {
        for (const auto* statement : kMigrations[static_cast<std::size_t>(current)]) {
            db.exec(statement);
        }
    }
    validate_schema(db, target);
    db.exec(("PRAGMA application_id = " + std::to_string(kApplicationId)).c_str());
    db.exec(("PRAGMA user_version = " + std::to_string(target)).c_str());
    tx.commit();
}

void validate_existing(Db& db) {
    if (pragma(db, "application_id") != kApplicationId) {
        throw Error(ErrorCode::Corrupt, "not a Pluteus catalog database");
    }
    const auto target = static_cast<std::int64_t>(kMigrations.size());
    const auto version = pragma(db, "user_version");
    if (version < 0) {
        throw Error(ErrorCode::Corrupt, "negative catalog schema version");
    }
    reject_newer_version(version, target);
    validate_schema(db, version);
    if (version != target) {
        throw Error(ErrorCode::UnsupportedVersion, "catalog requires a schema migration");
    }
}

} // namespace pluteus::sql
