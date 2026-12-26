#include "pluteus/c_api.h"

#include "pluteus/repository.hpp"

#include <algorithm>
#include <new>
#include <optional>
#include <utility>
#include <vector>

struct pluteus_repo {
    pluteus::CatalogRepository repository = pluteus::CatalogRepository::in_memory();
    mutable std::optional<std::vector<pluteus::CatalogItem>> items;
};

static_assert(static_cast<int32_t>(pluteus::MediaType::Book) == PLUTEUS_MEDIA_BOOK);
static_assert(static_cast<int32_t>(pluteus::MediaType::CD) == PLUTEUS_MEDIA_CD);
static_assert(static_cast<int32_t>(pluteus::MediaType::DVD) == PLUTEUS_MEDIA_DVD);

namespace {

template <typename F>
pluteus_status_t guarded(F&& body) noexcept {
    try {
        return body();
    } catch (const std::bad_alloc&) {
        return PLUTEUS_OUT_OF_MEMORY;
    } catch (...) {
        return PLUTEUS_INTERNAL_ERROR;
    }
}

} // namespace

extern "C" {

pluteus_status_t pluteus_repo_create(pluteus_repo_t** out_repo) {
    if (!out_repo) {
        return PLUTEUS_INVALID_ARGUMENT;
    }
    *out_repo = nullptr;
    return guarded([&] {
        *out_repo = new pluteus_repo;
        return PLUTEUS_OK;
    });
}

void pluteus_repo_destroy(pluteus_repo_t* repo) {
    delete repo;
}

pluteus_status_t pluteus_repo_add(pluteus_repo_t* repo, int32_t type, const char* title,
                                  const char* creator, int32_t release_year,
                                  const char* external_id, const char* notes, uint64_t* out_id) {
    if (!repo || !title || !creator || type < PLUTEUS_MEDIA_BOOK || type > PLUTEUS_MEDIA_DVD) {
        return PLUTEUS_INVALID_ARGUMENT;
    }
    return guarded([&] {
        pluteus::CatalogItem item{0, static_cast<pluteus::MediaType>(type), title, creator,
                                  release_year, external_id ? external_id : "", notes ? notes : ""};
        const auto id = repo->repository.add(item);
        repo->items.reset();
        if (out_id) {
            *out_id = id;
        }
        return PLUTEUS_OK;
    });
}

pluteus_status_t pluteus_repo_count(const pluteus_repo_t* repo, uint64_t* out_count) {
    if (!repo || !out_count) {
        return PLUTEUS_INVALID_ARGUMENT;
    }
    return guarded([&] {
        *out_count = repo->repository.count();
        return PLUTEUS_OK;
    });
}

pluteus_status_t pluteus_repo_item_at(const pluteus_repo_t* repo, uint64_t index,
                                      pluteus_item_view_t* out_item) {
    if (!repo || !out_item) {
        return PLUTEUS_INVALID_ARGUMENT;
    }
    return guarded([&] {
        if (!repo->items) {
            auto items = repo->repository.list();
            // Keep the C ABI's insertion order even though core lists by title.
            std::ranges::sort(items, {}, &pluteus::CatalogItem::id);
            repo->items.emplace(std::move(items));
        }
        if (index >= repo->items->size()) {
            return PLUTEUS_OUT_OF_RANGE;
        }
        const auto& item = (*repo->items)[index];
        *out_item = {item.id, static_cast<int32_t>(item.type), item.release_year,
                     item.title.c_str(), item.creator.c_str(), item.external_id.c_str(),
                     item.notes.c_str()};
        return PLUTEUS_OK;
    });
}

} // extern "C"
