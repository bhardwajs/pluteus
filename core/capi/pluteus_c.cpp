#include "pluteus_c.h"

#include "pluteus/repository.hpp"

#include <new>
#include <utility>

struct pluteus_repo {
    pluteus::CatalogRepository repository;
};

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

pluteus_status_t pluteus_repo_add(pluteus_repo_t* repo, uint64_t id, int32_t type,
                                  const char* title, const char* creator, int32_t release_year,
                                  const char* external_id, const char* notes) {
    if (!repo || !title || !creator || type < PLUTEUS_MEDIA_BOOK || type > PLUTEUS_MEDIA_DVD) {
        return PLUTEUS_INVALID_ARGUMENT;
    }
    try {
        pluteus::CatalogItem item{id, static_cast<pluteus::MediaType>(type), title, creator,
                                  release_year, external_id ? external_id : "", notes ? notes : ""};
        return repo->repository.add(std::move(item)) ? PLUTEUS_OK : PLUTEUS_DUPLICATE_ID;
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

} // extern "C"
