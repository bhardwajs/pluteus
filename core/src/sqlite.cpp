#include "sqlite.hpp"

#include "pluteus/error.hpp"

#include <sqlite3.h>

#include <memory>
#include <new>
#include <thread>

namespace pluteus::sql {
namespace {

ErrorCode classify(int rc) {
    if (rc == SQLITE_READONLY_DIRECTORY || rc == SQLITE_READONLY_CANTINIT) {
        return ErrorCode::JournalUnavailable;
    }
    switch (rc & 0xff) {
    case SQLITE_CORRUPT:
    case SQLITE_NOTADB:
        return ErrorCode::Corrupt;
    case SQLITE_IOERR:
    case SQLITE_CANTOPEN:
    case SQLITE_FULL:
    case SQLITE_READONLY:
    case SQLITE_PERM:
    case SQLITE_BUSY:
    case SQLITE_LOCKED:
        return ErrorCode::Io;
    case SQLITE_CONSTRAINT:
    case SQLITE_MISMATCH:
    case SQLITE_TOOBIG:
    case SQLITE_RANGE:
        return ErrorCode::InvalidArgument;
    default:
        return ErrorCode::Internal;
    }
}

} // namespace

Db::Db(const char* path, Access access) {
    const auto flags = access == Access::ReadOnly ? SQLITE_OPEN_READONLY
                                                 : SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE;
    const int rc = sqlite3_open_v2(path, &db_, flags | SQLITE_OPEN_EXRESCODE, nullptr);
    if (rc != SQLITE_OK) {
        const std::unique_ptr<sqlite3, decltype(&sqlite3_close)> failed(db_, sqlite3_close);
        if ((rc & 0xff) == SQLITE_NOMEM) {
            throw std::bad_alloc();
        }
        throw Error(classify(rc), std::string("open catalog database: ") +
                                      (failed ? sqlite3_errmsg(failed.get()) : sqlite3_errstr(rc)));
    }
}

Db::~Db() {
    sqlite3_close(db_);
}

void Db::exec(const char* sql) {
    const int rc = sqlite3_exec(db_, sql, nullptr, nullptr, nullptr);
    if (rc != SQLITE_OK) {
        fail(rc);
    }
}

void Db::enable_wal(std::chrono::milliseconds timeout) {
    // Changing the journal mode can return SQLITE_BUSY without calling the busy handler.
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (true) {
        bool wal = false;
        const auto read_mode = [](void* result, int columns, char** values, char**) {
            *static_cast<bool*>(result) = columns == 1 && values[0] &&
                                         sqlite3_stricmp(values[0], "wal") == 0;
            return 0;
        };
        const int rc = sqlite3_exec(db_, "PRAGMA journal_mode = WAL", read_mode, &wal, nullptr);
        if (rc == SQLITE_OK) {
            if (!wal) {
                throw Error(ErrorCode::Io, "catalog database does not support WAL journal mode");
            }
            return;
        }
        if ((rc & 0xff) != SQLITE_BUSY || std::chrono::steady_clock::now() >= deadline) {
            fail(rc);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
}

void Db::defer_wal_checkpoint() noexcept {
    // Replace SQLite's automatic checkpoint on this writer with post-commit bookkeeping.
    sqlite3_wal_hook(db_, [](void* context, sqlite3*, const char*, int frames) {
        static_cast<Db*>(context)->wal_frames_ = frames;
        return SQLITE_OK;
    }, this);
}

void Db::checkpoint_wal_if_needed() noexcept {
    constexpr int kCheckpointFrames = 1000; // SQLite's default auto-checkpoint threshold.
    if (wal_frames_ < kCheckpointFrames) {
        return;
    }
    const int rc = sqlite3_wal_checkpoint_v2(db_, "main", SQLITE_CHECKPOINT_PASSIVE,
                                             nullptr, nullptr);
    if (rc != SQLITE_OK && (rc & 0xff) != SQLITE_BUSY) {
        sqlite3_log(rc, "Pluteus: post-commit WAL checkpoint failed: %s", sqlite3_errmsg(db_));
    }
}

const char* Db::filename() const noexcept {
    return sqlite3_db_filename(db_, "main");
}

std::int64_t Db::last_insert_rowid() const {
    return sqlite3_last_insert_rowid(db_);
}

int Db::changes() const {
    return sqlite3_changes(db_);
}

void Db::fail(int rc) const {
    if ((rc & 0xff) == SQLITE_NOMEM) {
        throw std::bad_alloc();
    }
    throw Error(classify(rc), sqlite3_errmsg(db_));
}

Stmt::Stmt(Db& db, std::string_view sql) : db_(db) {
    const int rc = sqlite3_prepare_v2(db.get(), sql.data(), static_cast<int>(sql.size()), &stmt_,
                                      nullptr);
    if (rc != SQLITE_OK) {
        db.fail(rc);
    }
}

Stmt::~Stmt() {
    sqlite3_finalize(stmt_);
}

Stmt& Stmt::bind(int index, std::int64_t value) {
    if (const int rc = sqlite3_bind_int64(stmt_, index, value); rc != SQLITE_OK) {
        db_.fail(rc);
    }
    return *this;
}

Stmt& Stmt::bind(int index, std::string_view value) {
    if (const int rc = sqlite3_bind_text64(stmt_, index, value.data(), value.size(),
                                           SQLITE_TRANSIENT, SQLITE_UTF8);
        rc != SQLITE_OK) {
        db_.fail(rc);
    }
    return *this;
}

bool Stmt::step() {
    const int rc = sqlite3_step(stmt_);
    if (rc == SQLITE_ROW) {
        return true;
    }
    if (rc == SQLITE_DONE) {
        return false;
    }
    db_.fail(rc);
}

std::int64_t Stmt::int64(int column) const {
    return sqlite3_column_int64(stmt_, column);
}

std::string Stmt::text(int column) const {
    const auto* data = reinterpret_cast<const char*>(sqlite3_column_text(stmt_, column));
    if (!data) {
        if (sqlite3_errcode(db_.get()) == SQLITE_NOMEM) {
            throw std::bad_alloc();
        }
        return {};
    }
    return std::string(data, static_cast<std::size_t>(sqlite3_column_bytes(stmt_, column)));
}

Transaction::Transaction(Db& db) : db_(db) {
    db_.exec("BEGIN IMMEDIATE");
}

Transaction::~Transaction() {
    if (active_) {
        sqlite3_exec(db_.get(), "ROLLBACK", nullptr, nullptr, nullptr);
    }
}

void Transaction::commit() {
    db_.exec("COMMIT");
    active_ = false;
}

} // namespace pluteus::sql
