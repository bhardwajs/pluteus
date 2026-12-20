#include "pluteus/repository.hpp"

#include <iostream>

int main() {
    pluteus::CatalogRepository repo;
    repo.add({1, pluteus::MediaType::Book, "A Book", "An Author", 2020, "", ""});
    repo.add({2, pluteus::MediaType::CD, "An Album", "An Artist", 2021, "", ""});
    repo.add({3, pluteus::MediaType::DVD, "A Film", "A Director", 2022, "", ""});

    for (const auto& item : repo.list()) {
        const char* type = item.type == pluteus::MediaType::Book ? "Book" :
                           item.type == pluteus::MediaType::CD ? "CD" : "DVD";
        std::cout << type << ": " << item.title << " — " << item.creator
                  << " (" << item.release_year << ")\n";
    }
}
