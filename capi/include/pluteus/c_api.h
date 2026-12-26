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
/* 2 was PLUTEUS_DUPLICATE_ID; IDs are now assigned by the catalog. */
#define PLUTEUS_OUT_OF_MEMORY 3
#define PLUTEUS_INTERNAL_ERROR 4
#define PLUTEUS_OUT_OF_RANGE 5
#define PLUTEUS_NOT_FOUND 6
#define PLUTEUS_IO_ERROR 7
#define PLUTEUS_CORRUPT 8
#define PLUTEUS_UNSUPPORTED_VERSION 9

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

typedef struct pluteus_item_summary {
    uint64_t id;
    int32_t type;
    int32_t release_year;
    const char* title;
    const char* creator;
} pluteus_item_summary_t;

/* All strings and paths are UTF-8. A handle must not be used concurrently.
 *
 * Strings in returned views are borrowed. They stay valid until the next successful call
 * that changes the catalog (add, update or remove) or destruction of the handle. Do not
 * free them. On failure, output parameters are unchanged.
 *
 * The first read starts a snapshot shared by all read calls. Changes by other
 * handles or processes are visible only in a new snapshot, started by reading after
 * a successful change through this handle or after reopening. A file-backed snapshot
 * holds a read transaction; close idle handles to avoid holding back WAL checkpoints. */

/* Opens a library folder, creating it and its catalog if needed. */
PLUTEUS_API pluteus_status_t pluteus_repo_open(const char* library_dir, pluteus_repo_t** out_repo);
/* An empty in-memory catalog. */
PLUTEUS_API pluteus_status_t pluteus_repo_create(pluteus_repo_t** out_repo);
PLUTEUS_API void pluteus_repo_destroy(pluteus_repo_t* repo);

/* title and creator must be non-null; external_id, notes and out_id may be null. */
PLUTEUS_API pluteus_status_t pluteus_repo_add(pluteus_repo_t* repo, int32_t type,
                                             const char* title, const char* creator,
                                             int32_t release_year, const char* external_id,
                                             const char* notes, uint64_t* out_id);
/* Replaces every field. Returns PLUTEUS_NOT_FOUND for an unknown ID. */
PLUTEUS_API pluteus_status_t pluteus_repo_update(pluteus_repo_t* repo, uint64_t id, int32_t type,
                                                const char* title, const char* creator,
                                                int32_t release_year, const char* external_id,
                                                const char* notes);
PLUTEUS_API pluteus_status_t pluteus_repo_remove(pluteus_repo_t* repo, uint64_t id);
PLUTEUS_API pluteus_status_t pluteus_repo_get(const pluteus_repo_t* repo, uint64_t id,
                                             pluteus_item_view_t* out_item);
PLUTEUS_API pluteus_status_t pluteus_repo_count(const pluteus_repo_t* repo, uint64_t* out_count);
/* Zero-based. In-memory catalogs use insertion (ID) order; file-backed catalogs use
 * title (ASCII case-insensitive), then ID. Omitted external_id and notes are returned
 * as empty strings (""). */
PLUTEUS_API pluteus_status_t pluteus_repo_item_at(const pluteus_repo_t* repo, uint64_t index,
                                                 pluteus_item_view_t* out_item);
/* Same order and view lifetime as item_at, without loading external IDs or notes. */
PLUTEUS_API pluteus_status_t pluteus_repo_summary_at(const pluteus_repo_t* repo, uint64_t index,
                                                    pluteus_item_summary_t* out_item);

#ifdef __cplusplus
}
#endif

#endif
