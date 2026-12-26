#include "pluteus/c_api.h"

#include "pluteus/repository.hpp"

#include <new>
#include <utility>

struct pluteus_repo {
    pluteus::CatalogRepository repository;
};

static_assert(static_cast<int32_t>(pluteus::MediaType::Book) == PLUTEUS_MEDIA_BOOK);
static_assert(static_cast<int32_t>(pluteus::MediaType::CD) == PLUTEUS_MEDIA_CD);
static_assert(static_cast<int32_t>(pluteus::MediaType::DVD) == PLUTEUS_MEDIA_DVD);

extern "C" {

pluteus_status_t pluteus_repo_create(pluteus_repo_t** out_repo) {
    if (!out_repo) {
        return PLUTEUS_INVALID_ARGUMENT;
    }
    *out_repo = nullptr;
    try {
        *out_repo = new pluteus_repo;
        return PLUTEUS_OK;
    } catch (const std::bad_alloc&) {
        return PLUTEUS_OUT_OF_MEMORY;
    } catch (...) {
        return PLUTEUS_INTERNAL_ERROR;
    }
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
    try {
        pluteus::CatalogItem item{0, static_cast<pluteus::MediaType>(type), title, creator,
                                  release_year, external_id ? external_id : "", notes ? notes : ""};
        const auto id = repo->repository.add(std::move(item));
        if (out_id) {
            *out_id = id;
        }
        return PLUTEUS_OK;
    } catch (const std::bad_alloc&) {
        return PLUTEUS_OUT_OF_MEMORY;
    } catch (...) {
        return PLUTEUS_INTERNAL_ERROR;
    }
}

pluteus_status_t pluteus_repo_count(const pluteus_repo_t* repo, uint64_t* out_count) {
    if (!repo || !out_count) {
        return PLUTEUS_INVALID_ARGUMENT;
    }
    *out_count = repo->repository.list().size();
    return PLUTEUS_OK;
}

pluteus_status_t pluteus_repo_item_at(const pluteus_repo_t* repo, uint64_t index,
                                      pluteus_item_view_t* out_item) {
    if (!repo || !out_item) {
        return PLUTEUS_INVALID_ARGUMENT;
    }
    const auto& items = repo->repository.list();
    if (index >= items.size()) {
        return PLUTEUS_OUT_OF_RANGE;
    }
    const auto& item = items[index];
    *out_item = {item.id, static_cast<int32_t>(item.type), item.release_year,
                 item.title.c_str(), item.creator.c_str(), item.external_id.c_str(),
                 item.notes.c_str()};
    return PLUTEUS_OK;
}

} // extern "C"
