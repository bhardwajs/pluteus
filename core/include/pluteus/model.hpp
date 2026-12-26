#pragma once

#include <cstdint>
#include <string>

namespace pluteus {

enum class MediaType { Book, CD, DVD };

struct CatalogItemSummary {
    std::uint64_t id;
    MediaType type;
    std::string title;
    std::string creator;
    int release_year;
};

struct CatalogItem {
    std::uint64_t id = 0;
    MediaType type = MediaType::Book;
    std::string title;
    std::string creator;
    int release_year = 0;
    std::string external_id;
    std::string notes;
};

} // namespace pluteus
