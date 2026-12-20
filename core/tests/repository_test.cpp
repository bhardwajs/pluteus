#include "pluteus/repository.hpp"
#include "pluteus_c.h"

#include <cassert>

int main() {
    pluteus::CatalogRepository repo;
    assert(repo.list().empty());
    assert(!repo.find_by_id(42));
    assert(repo.add({42, pluteus::MediaType::Book, "Title", "Author", 2024, "isbn", "notes"}));
    assert(!repo.add({42, pluteus::MediaType::CD, "Duplicate", "Artist", 2025, "", ""}));
    assert(repo.list().size() == 1);
    assert(repo.find_by_id(42)->title == "Title");

    pluteus_repo_t* c_repo = nullptr;
    uint64_t count = 99;
    assert(pluteus_repo_create(nullptr) == PLUTEUS_INVALID_ARGUMENT);
    assert(pluteus_repo_create(&c_repo) == PLUTEUS_OK);
    assert(pluteus_repo_count(c_repo, &count) == PLUTEUS_OK && count == 0);
    assert(pluteus_repo_add(c_repo, 1, PLUTEUS_MEDIA_CD, "Album", "Artist", 2000, nullptr, nullptr) == PLUTEUS_OK);
    assert(pluteus_repo_add(c_repo, 1, PLUTEUS_MEDIA_CD, "Album", "Artist", 2000, nullptr, nullptr) == PLUTEUS_DUPLICATE_ID);
    assert(pluteus_repo_add(c_repo, 2, 99, "Title", "Creator", 2000, nullptr, nullptr) == PLUTEUS_INVALID_ARGUMENT);
    assert(pluteus_repo_add(c_repo, 2, PLUTEUS_MEDIA_BOOK, nullptr, "Creator", 2000, nullptr, nullptr) == PLUTEUS_INVALID_ARGUMENT);
    assert(pluteus_repo_count(c_repo, &count) == PLUTEUS_OK && count == 1);
    assert(pluteus_repo_count(nullptr, &count) == PLUTEUS_INVALID_ARGUMENT);
    assert(pluteus_repo_count(c_repo, nullptr) == PLUTEUS_INVALID_ARGUMENT);
    pluteus_repo_destroy(c_repo);
    pluteus_repo_destroy(nullptr);
}
