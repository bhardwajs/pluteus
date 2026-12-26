#include "pluteus/c_api.h"

#include <cstdlib>
#include <iostream>
#include <memory>

namespace {

bool check(pluteus_status_t status, const char* operation) {
    if (status == PLUTEUS_OK) {
        return true;
    }
    std::cerr << operation << " failed (status " << status << ")\n";
    return false;
}

} // namespace

int main() {
    pluteus_repo_t* raw_repo = nullptr;
    if (!check(pluteus_repo_create(&raw_repo), "Create catalog")) {
        return EXIT_FAILURE;
    }
    const std::unique_ptr<pluteus_repo_t, decltype(&pluteus_repo_destroy)> repo(
        raw_repo, pluteus_repo_destroy);
    if (!check(pluteus_repo_add(repo.get(), PLUTEUS_MEDIA_BOOK, "A Book", "An Author", 2020,
                                nullptr, nullptr, nullptr), "Add book") ||
        !check(pluteus_repo_add(repo.get(), PLUTEUS_MEDIA_CD, "An Album", "An Artist", 2021,
                                nullptr, nullptr, nullptr), "Add album") ||
        !check(pluteus_repo_add(repo.get(), PLUTEUS_MEDIA_DVD, "A Film", "A Director", 2022,
                                nullptr, nullptr, nullptr), "Add film")) {
        return EXIT_FAILURE;
    }
    uint64_t count = 0;
    if (!check(pluteus_repo_count(repo.get(), &count), "Count catalog items")) {
        return EXIT_FAILURE;
    }
    for (uint64_t index = 0; index < count; ++index) {
        pluteus_item_view_t item{};
        if (!check(pluteus_repo_item_at(repo.get(), index, &item), "Read catalog item")) {
            return EXIT_FAILURE;
        }
        const char* type = item.type == PLUTEUS_MEDIA_BOOK ? "Book" :
                           item.type == PLUTEUS_MEDIA_CD ? "CD" : "DVD";
        std::cout << type << ": " << item.title << " — " << item.creator
                  << " (" << item.release_year << ")\n";
    }
}
