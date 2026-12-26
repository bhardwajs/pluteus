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
    const auto first = repo.add({42, pluteus::MediaType::Book, "Title", "Author", 2024, "isbn",
                                 "notes"});
    const auto second = repo.add({42, pluteus::MediaType::CD, "Album", "Artist", 2025, "", ""});
    CHECK(first == 1 && second == 2);
    CHECK(repo.list().size() == 2);
    const auto item = repo.find_by_id(first);
    CHECK(item.has_value());
    CHECK(item->title == "Title");
}
