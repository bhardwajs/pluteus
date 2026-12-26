#include "pluteus/c_api.h"

#include "pluteus/error.hpp"
#include "pluteus/paths.hpp"
#include "pluteus/repository.hpp"

#include <filesystem>
#include <map>
#include <new>
#include <optional>
#include <string>
#include <utility>

// Caches back the borrowed strings in returned views; see the lifetime rule in c_api.h.
struct pluteus_repo {
    explicit pluteus_repo(pluteus::CatalogRepository repo) : repository(std::move(repo)) {}

    void changed() {
        snapshot.reset();
        views.clear();
        summary_views.clear();
        repository.checkpoint_wal_if_needed();
    }

    mutable pluteus::CatalogRepository repository;
    mutable std::optional<pluteus::CatalogRepository::ReadSnapshot> snapshot;
    mutable std::map<uint64_t, pluteus::CatalogItem> views;
    mutable std::map<uint64_t, pluteus::CatalogItemSummary> summary_views;
};

static_assert(static_cast<int32_t>(pluteus::MediaType::Book) == PLUTEUS_MEDIA_BOOK);
static_assert(static_cast<int32_t>(pluteus::MediaType::CD) == PLUTEUS_MEDIA_CD);
static_assert(static_cast<int32_t>(pluteus::MediaType::DVD) == PLUTEUS_MEDIA_DVD);
namespace {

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
        return CatalogRepository::open(pluteus::path_from_utf8(library_dir),
                                       CatalogRepository::WalCheckpoint::AfterWrite);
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

} // extern "C"
