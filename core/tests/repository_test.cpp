#include "pluteus/repository.hpp"
#include "pluteus_c.h"

#include <cstdio>
#include <cstdlib>

#define CHECK(condition)                                                        \
    do {                                                                        \
        if (!(condition)) {                                                     \
            std::fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, \
                         #condition);                                           \
            return EXIT_FAILURE;                                                \
        }                                                                       \
    } while (false)

int main() {
    pluteus::CatalogRepository repo;
    CHECK(repo.list().empty());
    CHECK(!repo.find_by_id(42));
    CHECK(repo.add({42, pluteus::MediaType::Book, "Title", "Author", 2024, "isbn", "notes"}));
    CHECK(!repo.add({42, pluteus::MediaType::CD, "Duplicate", "Artist", 2025, "", ""}));
    CHECK(repo.list().size() == 1);
    const auto item = repo.find_by_id(42);
    CHECK(item.has_value());
    CHECK(item->title == "Title");

    pluteus_repo_t* c_repo = nullptr;
    uint64_t count = 99;
    CHECK(pluteus_repo_create(nullptr) == PLUTEUS_INVALID_ARGUMENT);
    CHECK(pluteus_repo_create(&c_repo) == PLUTEUS_OK);
    CHECK(pluteus_repo_count(c_repo, &count) == PLUTEUS_OK && count == 0);
    CHECK(pluteus_repo_add(c_repo, 1, PLUTEUS_MEDIA_CD, "Album", "Artist", 2000, nullptr, nullptr)
          == PLUTEUS_OK);
    CHECK(pluteus_repo_add(c_repo, 1, PLUTEUS_MEDIA_CD, "Album", "Artist", 2000, nullptr, nullptr)
          == PLUTEUS_DUPLICATE_ID);
    CHECK(pluteus_repo_add(c_repo, 2, 99, "Title", "Creator", 2000, nullptr, nullptr)
          == PLUTEUS_INVALID_ARGUMENT);
    CHECK(pluteus_repo_add(c_repo, 2, PLUTEUS_MEDIA_BOOK, nullptr, "Creator", 2000, nullptr, nullptr)
          == PLUTEUS_INVALID_ARGUMENT);
    CHECK(pluteus_repo_count(c_repo, &count) == PLUTEUS_OK && count == 1);
    CHECK(pluteus_repo_count(nullptr, &count) == PLUTEUS_INVALID_ARGUMENT);
    CHECK(pluteus_repo_count(c_repo, nullptr) == PLUTEUS_INVALID_ARGUMENT);
    pluteus_repo_destroy(c_repo);
    pluteus_repo_destroy(nullptr);
}
