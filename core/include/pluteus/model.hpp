#pragma once

#include <cstdint>
#include <filesystem>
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

enum class ImageRole { Cover, Photo };

enum class ImageFileState { Present, Missing, Unavailable };

struct ImageRecord {
    std::uint64_t id = 0;
    std::uint64_t item_id = 0;
    ImageRole role = ImageRole::Photo;
    std::string sha256;
    std::string extension;
    std::uint64_t bytes = 0;
    std::filesystem::path path;
};

struct MediaProblem {
    enum class Kind { Missing, Mismatch, Unreadable };

    Kind kind;
    std::uint64_t image_id;
    std::uint64_t item_id;
    std::filesystem::path path;
};

} // namespace pluteus
