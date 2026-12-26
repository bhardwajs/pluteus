#ifndef PLUTEUS_C_API_H
#define PLUTEUS_C_API_H

#include <stdint.h>

#if defined(_WIN32) && defined(PLUTEUS_CAPI_BUILD)
#define PLUTEUS_API __declspec(dllexport)
#elif defined(__GNUC__) && !defined(_WIN32)
#define PLUTEUS_API __attribute__((visibility("default")))
#else
#define PLUTEUS_API
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef struct pluteus_repo pluteus_repo_t;
typedef int32_t pluteus_status_t;

#define PLUTEUS_OK 0
#define PLUTEUS_INVALID_ARGUMENT 1
/* 2 was PLUTEUS_DUPLICATE_ID; IDs are now assigned by the repository. */
#define PLUTEUS_OUT_OF_MEMORY 3
#define PLUTEUS_INTERNAL_ERROR 4
#define PLUTEUS_OUT_OF_RANGE 5

#define PLUTEUS_MEDIA_BOOK 0
#define PLUTEUS_MEDIA_CD 1
#define PLUTEUS_MEDIA_DVD 2

typedef struct pluteus_item_view {
    uint64_t id;
    int32_t type;
    int32_t release_year;
    const char* title;
    const char* creator;
    const char* external_id;
    const char* notes;
} pluteus_item_view_t;

/* All strings are UTF-8. When adding an item, title and creator must be non-null;
 * external_id and notes may be null. The repository copies the input strings.
 * A handle must not be used concurrently. */
PLUTEUS_API pluteus_status_t pluteus_repo_create(pluteus_repo_t** out_repo);
PLUTEUS_API void pluteus_repo_destroy(pluteus_repo_t* repo);
/* If out_id is non-null, writes the assigned item ID on success. */
PLUTEUS_API pluteus_status_t pluteus_repo_add(pluteus_repo_t* repo, int32_t type, const char* title,
                                             const char* creator, int32_t release_year,
                                             const char* external_id, const char* notes,
                                             uint64_t* out_id);
PLUTEUS_API pluteus_status_t pluteus_repo_count(const pluteus_repo_t* repo, uint64_t* out_count);

/* Zero-based insertion order. On success, all view strings are non-null. Omitted
 * external_id and notes are returned as empty strings (""). The strings are
 * borrowed until the next successful add or destruction of the handle.
 * On failure, out_item is unchanged. */
PLUTEUS_API pluteus_status_t pluteus_repo_item_at(const pluteus_repo_t* repo, uint64_t index,
                                                 pluteus_item_view_t* out_item);

#ifdef __cplusplus
}
#endif

#endif
