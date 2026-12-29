#include "pluteus/c_api.h"

#include "pluteus/error.hpp"
#include "pluteus/paths.hpp"
#include "pluteus/repository.hpp"

#include <filesystem>
#include <map>
#include <new>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace {

struct ImageEntry {
    pluteus::ImageRecord record;
    std::string path;
};

struct ProblemEntry {
    pluteus::MediaProblem problem;
    std::string path;
};

} // namespace

// Caches back the borrowed strings in returned views; see the lifetime rule in c_api.h.
struct pluteus_repo {
    explicit pluteus_repo(pluteus::CatalogRepository repo) : repository(std::move(repo)) {}

    void changed() {
        snapshot.reset();
        views.clear();
        summary_views.clear();
        images.clear();
        problems.clear();
        repository.checkpoint_wal_if_needed();
    }

    mutable pluteus::CatalogRepository repository;
    mutable std::optional<pluteus::CatalogRepository::ReadSnapshot> snapshot;
    mutable std::map<uint64_t, pluteus::CatalogItem> views;
    mutable std::map<uint64_t, pluteus::CatalogItemSummary> summary_views;
    mutable std::map<uint64_t, std::vector<ImageEntry>> images;
    std::vector<ProblemEntry> problems;
};

static_assert(static_cast<int32_t>(pluteus::MediaType::Book) == PLUTEUS_MEDIA_BOOK);
static_assert(static_cast<int32_t>(pluteus::MediaType::CD) == PLUTEUS_MEDIA_CD);
static_assert(static_cast<int32_t>(pluteus::MediaType::DVD) == PLUTEUS_MEDIA_DVD);
static_assert(static_cast<int32_t>(pluteus::ImageRole::Cover) == PLUTEUS_IMAGE_COVER);
static_assert(static_cast<int32_t>(pluteus::ImageRole::Photo) == PLUTEUS_IMAGE_PHOTO);
static_assert(static_cast<int32_t>(pluteus::ImageFileState::Present) ==
              PLUTEUS_IMAGE_FILE_PRESENT);
static_assert(static_cast<int32_t>(pluteus::ImageFileState::Missing) ==
              PLUTEUS_IMAGE_FILE_MISSING);
static_assert(static_cast<int32_t>(pluteus::ImageFileState::Unavailable) ==
              PLUTEUS_IMAGE_FILE_UNAVAILABLE);
static_assert(static_cast<int32_t>(pluteus::MediaProblem::Kind::Missing) ==
              PLUTEUS_PROBLEM_MISSING);
static_assert(static_cast<int32_t>(pluteus::MediaProblem::Kind::Mismatch) ==
              PLUTEUS_PROBLEM_MISMATCH);
static_assert(static_cast<int32_t>(pluteus::MediaProblem::Kind::Unreadable) ==
              PLUTEUS_PROBLEM_UNREADABLE);

namespace {

// Library paths cross the C ABI as UTF-8 on every platform.
std::filesystem::path path_from_utf8(std::string_view utf8) {
    return std::filesystem::path(std::u8string(utf8.begin(), utf8.end()));
}

pluteus_status_t status_of(pluteus::ErrorCode code) {
    switch (code) {
    case pluteus::ErrorCode::InvalidArgument:
        return PLUTEUS_INVALID_ARGUMENT;
    case pluteus::ErrorCode::NotFound:
        return PLUTEUS_NOT_FOUND;
    case pluteus::ErrorCode::Io:
        return PLUTEUS_IO_ERROR;
    case pluteus::ErrorCode::Corrupt:
        return PLUTEUS_CORRUPT;
    case pluteus::ErrorCode::UnsupportedVersion:
        return PLUTEUS_UNSUPPORTED_VERSION;
    case pluteus::ErrorCode::UnsupportedFormat:
        return PLUTEUS_UNSUPPORTED_FORMAT;
    case pluteus::ErrorCode::JournalUnavailable:
        return PLUTEUS_JOURNAL_UNAVAILABLE;
    case pluteus::ErrorCode::Internal:
        break;
    }
    return PLUTEUS_INTERNAL_ERROR;
}

template <typename F>
pluteus_status_t guarded(F&& body) noexcept {
    try {
        return body();
    } catch (const pluteus::Error& error) {
        return status_of(error.code());
    } catch (const std::filesystem::filesystem_error&) {
        return PLUTEUS_IO_ERROR;
    } catch (const std::bad_alloc&) {
        return PLUTEUS_OUT_OF_MEMORY;
    } catch (...) {
        return PLUTEUS_INTERNAL_ERROR;
    }
}

bool valid_type(int32_t type) {
    return type >= PLUTEUS_MEDIA_BOOK && type <= PLUTEUS_MEDIA_DVD;
}

pluteus::CatalogItem make_item(uint64_t id, int32_t type, const char* title, const char* creator,
                               int32_t release_year, const char* external_id,
                               const char* notes) {
    return {id, static_cast<pluteus::MediaType>(type), title, creator, release_year,
            external_id ? external_id : "", notes ? notes : ""};
}

pluteus_item_view_t view_of(const pluteus::CatalogItem& item) {
    return {item.id, static_cast<int32_t>(item.type), item.release_year, item.title.c_str(),
            item.creator.c_str(), item.external_id.c_str(), item.notes.c_str()};
}

pluteus_item_summary_t view_of(const pluteus::CatalogItemSummary& item) {
    return {item.id, static_cast<int32_t>(item.type), item.release_year, item.title.c_str(),
            item.creator.c_str()};
}

pluteus::CatalogRepository::ReadSnapshot& file_snapshot(const pluteus_repo_t* repo) {
    if (!repo->snapshot) {
        repo->snapshot.emplace(repo->repository.read_snapshot());
    }
    return *repo->snapshot;
}

pluteus_item_view_t cache_view(const pluteus_repo_t* repo, pluteus::CatalogItem item) {
    return view_of(repo->views.try_emplace(item.id, std::move(item)).first->second);
}

pluteus_status_t open_with(pluteus_repo_t** out_repo, auto&& make) {
    if (!out_repo) {
        return PLUTEUS_INVALID_ARGUMENT;
    }
    return guarded([&] {
        *out_repo = new pluteus_repo(make());
        return PLUTEUS_OK;
    });
}

} // namespace

extern "C" {

pluteus_status_t pluteus_repo_open(const char* library_dir, pluteus_repo_t** out_repo) {
    if (!library_dir || !*library_dir) {
        return PLUTEUS_INVALID_ARGUMENT;
    }
    return open_with(out_repo, [&] {
        using pluteus::CatalogRepository;
        return CatalogRepository::open(path_from_utf8(library_dir),
                                       CatalogRepository::WalCheckpoint::AfterWrite);
    });
}

pluteus_status_t pluteus_repo_open_read_only(const char* library_dir,
                                             pluteus_repo_t** out_repo) {
    if (!library_dir || !*library_dir) {
        return PLUTEUS_INVALID_ARGUMENT;
    }
    return open_with(out_repo, [&] {
        return pluteus::CatalogRepository::open_read_only(path_from_utf8(library_dir));
    });
}

pluteus_status_t pluteus_repo_create(pluteus_repo_t** out_repo) {
    return open_with(out_repo, [] { return pluteus::CatalogRepository::in_memory(); });
}

void pluteus_repo_destroy(pluteus_repo_t* repo) {
    delete repo;
}

pluteus_status_t pluteus_repo_add(pluteus_repo_t* repo, int32_t type, const char* title,
                                  const char* creator, int32_t release_year,
                                  const char* external_id, const char* notes, uint64_t* out_id) {
    if (!repo || !title || !creator || !valid_type(type)) {
        return PLUTEUS_INVALID_ARGUMENT;
    }
    return guarded([&] {
        const auto id = repo->repository.add(
            make_item(0, type, title, creator, release_year, external_id, notes));
        repo->changed();
        if (out_id) {
            *out_id = id;
        }
        return PLUTEUS_OK;
    });
}

pluteus_status_t pluteus_repo_update(pluteus_repo_t* repo, uint64_t id, int32_t type,
                                     const char* title, const char* creator,
                                     int32_t release_year, const char* external_id,
                                     const char* notes) {
    if (!repo || !title || !creator || !valid_type(type)) {
        return PLUTEUS_INVALID_ARGUMENT;
    }
    return guarded([&] {
        if (!repo->repository.update(
                make_item(id, type, title, creator, release_year, external_id, notes))) {
            return PLUTEUS_NOT_FOUND;
        }
        repo->changed();
        return PLUTEUS_OK;
    });
}

pluteus_status_t pluteus_repo_remove(pluteus_repo_t* repo, uint64_t id) {
    if (!repo) {
        return PLUTEUS_INVALID_ARGUMENT;
    }
    return guarded([&] {
        if (!repo->repository.remove(id)) {
            return PLUTEUS_NOT_FOUND;
        }
        repo->changed();
        return PLUTEUS_OK;
    });
}

pluteus_status_t pluteus_repo_get(const pluteus_repo_t* repo, uint64_t id,
                                  pluteus_item_view_t* out_item) {
    if (!repo || !out_item) {
        return PLUTEUS_INVALID_ARGUMENT;
    }
    return guarded([&] {
        if (const auto cached = repo->views.find(id); cached != repo->views.end()) {
            *out_item = view_of(cached->second);
            return PLUTEUS_OK;
        }
        auto item = repo->repository.library_dir().empty() ? repo->repository.find_by_id(id)
                                                          : file_snapshot(repo).find_by_id(id);
        if (!item) {
            return PLUTEUS_NOT_FOUND;
        }
        *out_item = cache_view(repo, std::move(*item));
        return PLUTEUS_OK;
    });
}

pluteus_status_t pluteus_repo_count(const pluteus_repo_t* repo, uint64_t* out_count) {
    if (!repo || !out_count) {
        return PLUTEUS_INVALID_ARGUMENT;
    }
    return guarded([&] {
        *out_count = repo->repository.library_dir().empty() ? repo->repository.count()
                                                            : file_snapshot(repo).count();
        return PLUTEUS_OK;
    });
}

pluteus_status_t pluteus_repo_item_at(const pluteus_repo_t* repo, uint64_t index,
                                      pluteus_item_view_t* out_item) {
    if (!repo || !out_item) {
        return PLUTEUS_INVALID_ARGUMENT;
    }
    return guarded([&] {
        auto item = repo->repository.library_dir().empty()
                        ? repo->repository.item_at(index, pluteus::CatalogRepository::ItemOrder::Id)
                        : file_snapshot(repo).item_at(index);
        if (!item) {
            return PLUTEUS_OUT_OF_RANGE;
        }
        *out_item = cache_view(repo, std::move(*item));
        return PLUTEUS_OK;
    });
}

pluteus_status_t pluteus_repo_summary_at(const pluteus_repo_t* repo, uint64_t index,
                                         pluteus_item_summary_t* out_item) {
    if (!repo || !out_item) {
        return PLUTEUS_INVALID_ARGUMENT;
    }
    return guarded([&] {
        auto item = repo->repository.library_dir().empty()
                        ? repo->repository.summary_at(index, pluteus::CatalogRepository::ItemOrder::Id)
                        : file_snapshot(repo).summary_at(index);
        if (!item) {
            return PLUTEUS_OUT_OF_RANGE;
        }
        const auto stored = repo->summary_views.try_emplace(item->id, std::move(*item)).first;
        *out_item = view_of(stored->second);
        return PLUTEUS_OK;
    });
}

pluteus_status_t pluteus_image_add_file(pluteus_repo_t* repo, uint64_t item_id, int32_t role,
                                        const char* source_path, uint64_t* out_image_id) {
    if (!repo || !source_path || !*source_path ||
        (role != PLUTEUS_IMAGE_COVER && role != PLUTEUS_IMAGE_PHOTO)) {
        return PLUTEUS_INVALID_ARGUMENT;
    }
    return guarded([&] {
        const auto id = repo->repository.add_image(item_id, static_cast<pluteus::ImageRole>(role),
                                                   path_from_utf8(source_path));
        repo->changed();
        if (out_image_id) {
            *out_image_id = id;
        }
        return PLUTEUS_OK;
    });
}

namespace {

const std::vector<ImageEntry>& images_of(const pluteus_repo_t* repo, uint64_t item_id) {
    auto it = repo->images.find(item_id);
    if (it == repo->images.end()) {
        std::vector<ImageEntry> entries;
        auto records = repo->repository.library_dir().empty()
                           ? repo->repository.images(item_id)
                           : file_snapshot(repo).images(item_id);
        for (auto& record : records) {
            auto path = pluteus::path_to_utf8(record.path);
            entries.push_back({std::move(record), std::move(path)});
        }
        it = repo->images.emplace(item_id, std::move(entries)).first;
    }
    return it->second;
}

} // namespace

pluteus_status_t pluteus_image_count(const pluteus_repo_t* repo, uint64_t item_id,
                                     uint64_t* out_count) {
    if (!repo || !out_count) {
        return PLUTEUS_INVALID_ARGUMENT;
    }
    return guarded([&] {
        *out_count = images_of(repo, item_id).size();
        return PLUTEUS_OK;
    });
}

pluteus_status_t pluteus_image_at(const pluteus_repo_t* repo, uint64_t item_id, uint64_t index,
                                  pluteus_image_view_t* out_image) {
    if (!repo || !out_image) {
        return PLUTEUS_INVALID_ARGUMENT;
    }
    return guarded([&] {
        const auto& entries = images_of(repo, item_id);
        if (index >= entries.size()) {
            return PLUTEUS_OUT_OF_RANGE;
        }
        const auto& [record, path] = entries[index];
        const auto state = pluteus::CatalogRepository::image_file_state(record);
        *out_image = {record.id,
                      record.item_id,
                      record.bytes,
                      static_cast<int32_t>(record.role),
                      static_cast<int32_t>(state),
                      record.sha256.c_str(),
                      path.c_str()};
        return PLUTEUS_OK;
    });
}

pluteus_status_t pluteus_image_remove(pluteus_repo_t* repo, uint64_t image_id) {
    if (!repo) {
        return PLUTEUS_INVALID_ARGUMENT;
    }
    return guarded([&] {
        if (!repo->repository.remove_image(image_id)) {
            return PLUTEUS_NOT_FOUND;
        }
        repo->changed();
        return PLUTEUS_OK;
    });
}

pluteus_status_t pluteus_repo_check(pluteus_repo_t* repo, uint32_t flags,
                                    uint64_t* out_problem_count) {
    if (!repo || !out_problem_count || (flags & ~uint32_t{PLUTEUS_CHECK_REHASH}) != 0) {
        return PLUTEUS_INVALID_ARGUMENT;
    }
    return guarded([&] {
        std::vector<ProblemEntry> problems;
        for (auto& problem : repo->repository.check((flags & PLUTEUS_CHECK_REHASH) != 0)) {
            auto path = pluteus::path_to_utf8(problem.path);
            problems.push_back({std::move(problem), std::move(path)});
        }
        repo->problems = std::move(problems);
        *out_problem_count = repo->problems.size();
        return PLUTEUS_OK;
    });
}

pluteus_status_t pluteus_repo_problem_at(const pluteus_repo_t* repo, uint64_t index,
                                         pluteus_problem_view_t* out_problem) {
    if (!repo || !out_problem) {
        return PLUTEUS_INVALID_ARGUMENT;
    }
    if (index >= repo->problems.size()) {
        return PLUTEUS_OUT_OF_RANGE;
    }
    const auto& [problem, path] = repo->problems[index];
    *out_problem = {problem.image_id, problem.item_id, static_cast<int32_t>(problem.kind),
                    path.c_str()};
    return PLUTEUS_OK;
}

} // extern "C"
