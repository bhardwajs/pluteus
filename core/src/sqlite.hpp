#pragma once

#include <chrono>
#include <cstdint>
#include <string>
#include <string_view>

struct sqlite3;
struct sqlite3_stmt;

namespace pluteus::sql {

class Db {
public:
    enum class Access { ReadWrite, ReadOnly };
    // Opens a UTF-8 path, or ":memory:". ReadWrite allows creating the database.
    explicit Db(const char* path, Access access = Access::ReadWrite);
    Db(const Db&) = delete;
    Db& operator=(const Db&) = delete;
    ~Db();

    void exec(const char* sql);
    // Waits up to timeout for other connections that are opening the same database.
    void enable_wal(std::chrono::milliseconds timeout);
    void defer_wal_checkpoint() noexcept;
    void checkpoint_wal_if_needed() noexcept;
    const char* filename() const noexcept;
    std::int64_t last_insert_rowid() const;
    int changes() const;
    sqlite3* get() const noexcept { return db_; }
    [[noreturn]] void fail(int rc) const;

private:
    sqlite3* db_ = nullptr;
    int wal_frames_ = 0;
};

class Stmt {
public:
    Stmt(Db& db, std::string_view sql);
    Stmt(const Stmt&) = delete;
    Stmt& operator=(const Stmt&) = delete;
    ~Stmt();

    Stmt& bind(int index, std::int64_t value);
    Stmt& bind(int index, std::string_view value);
    // Returns true while a row is available.
    bool step();
    std::int64_t int64(int column) const;
    std::string text(int column) const;

private:
    Db& db_;
    sqlite3_stmt* stmt_ = nullptr;
};

// BEGIN IMMEDIATE; rolls back unless committed.
class Transaction {
public:
    explicit Transaction(Db& db);
    Transaction(const Transaction&) = delete;
    Transaction& operator=(const Transaction&) = delete;
    ~Transaction();

    void commit();

private:
    Db& db_;
    bool active_ = true;
};

} // namespace pluteus::sql
