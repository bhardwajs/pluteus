#pragma once

#include <cstdint>
#include <string>

namespace pluteus {

enum class MediaType { Book, CD, DVD };

struct CatalogItem {
    std::uint64_t id;
    MediaType type;
    std::string title;
    std::string creator;
    int release_year;
    std::string external_id;
    std::string notes;
};

} // namespace pluteus
