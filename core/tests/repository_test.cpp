#include "pluteus/repository.hpp"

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
}
