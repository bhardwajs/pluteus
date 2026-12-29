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
#define PLUTEUS_UNSUPPORTED_FORMAT 10
/* SQLite could not create or initialize the catalog's rollback journal or WAL sidecar
 * files, typically because the library directory is read-only. */
#define PLUTEUS_JOURNAL_UNAVAILABLE 11

#define PLUTEUS_MEDIA_BOOK 0
#define PLUTEUS_MEDIA_CD 1
#define PLUTEUS_MEDIA_DVD 2

#define PLUTEUS_IMAGE_COVER 0
#define PLUTEUS_IMAGE_PHOTO 1

#define PLUTEUS_IMAGE_FILE_PRESENT 0
/* The media folder, shard or image file does not exist. */
#define PLUTEUS_IMAGE_FILE_MISSING 1
/* The managed path cannot be read: the media folder or shard is not a real directory,
 * the image is not a readable regular file, or any of these is a symlink or reparse point. */
#define PLUTEUS_IMAGE_FILE_UNAVAILABLE 2

#define PLUTEUS_CHECK_REHASH 1

#define PLUTEUS_PROBLEM_MISSING 0
#define PLUTEUS_PROBLEM_MISMATCH 1
#define PLUTEUS_PROBLEM_UNREADABLE 2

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

typedef struct pluteus_image_view {
    uint64_t id;
    uint64_t item_id;
    uint64_t bytes;
    int32_t role;
    /* A PLUTEUS_IMAGE_FILE_* value, checked at the time of the call. */
    int32_t file_state;
    const char* sha256;
    /* Absolute path of the library's copy. Pass it to native image loaders only when
     * file_state is PLUTEUS_IMAGE_FILE_PRESENT. */
    const char* path;
} pluteus_image_view_t;

typedef struct pluteus_problem_view {
    uint64_t image_id;
    uint64_t item_id;
    int32_t kind;
    const char* path;
} pluteus_problem_view_t;

/* All strings and paths are UTF-8. A handle must not be used concurrently.
 *
 * Strings in returned views are borrowed. They stay valid until the next successful add,
 * update, remove, image add or image remove through the handle, or destruction of the
 * handle. Every successful image add counts, including one that returns an existing image
 * and leaves the catalog unchanged. Problem views also expire on the next successful
 * pluteus_repo_check. Do not free them. On failure, output parameters are unchanged.
 *
 * The first item or image read after opening, or after a successful change through the
 * handle, starts a read snapshot. Later item and image reads share it, so changes made
 * through another handle or process appear only in the next snapshot. File-backed items
 * are fetched on demand within the snapshot. An open snapshot keeps a read transaction
 * that may delay WAL checkpoints; close idle handles. Snapshots cover catalog records
 * only: pluteus_image_at checks the library copy on every call, so a deleted or
 * restored media file is reflected in file_state immediately. */

/* Opens a library folder, creating it and its catalog if needed. */
PLUTEUS_API pluteus_status_t pluteus_repo_open(const char* library_dir, pluteus_repo_t** out_repo);
/* Opens an existing current-version catalog without creating or migrating it.
 * Returns PLUTEUS_IO_ERROR if catalog.db is missing. Both valid older catalogs that
 * need migration and newer catalogs that need a newer Pluteus return
 * PLUTEUS_UNSUPPORTED_VERSION. The returned handle does not allow catalog writes. */
PLUTEUS_API pluteus_status_t pluteus_repo_open_read_only(const char* library_dir,
                                                        pluteus_repo_t** out_repo);
/* An empty in-memory catalog. Image additions return PLUTEUS_INVALID_ARGUMENT. */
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
/* Also removes the item's image records. Media files are kept. */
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

/* Copies a JPEG, PNG, GIF, WebP or BMP file into the library. Adding a cover turns the
 * previous cover into a photo. Content the item already has returns the existing image ID
 * (promoted to cover if requested) and restores a missing or damaged library copy.
 * out_image_id may be null. */
PLUTEUS_API pluteus_status_t pluteus_image_add_file(pluteus_repo_t* repo, uint64_t item_id,
                                                   int32_t role, const char* source_path,
                                                   uint64_t* out_image_id);
/* Cover first, then photos in the order they became photos: a new photo, or a cover
 * demoted by a newer cover, goes last. */
PLUTEUS_API pluteus_status_t pluteus_image_count(const pluteus_repo_t* repo, uint64_t item_id,
                                                uint64_t* out_count);
/* Reports problems with the library copy through file_state, not the status, so the
 * image's metadata is always available. PLUTEUS_IO_ERROR means the catalog itself could
 * not be read. */
PLUTEUS_API pluteus_status_t pluteus_image_at(const pluteus_repo_t* repo, uint64_t item_id,
                                             uint64_t index, pluteus_image_view_t* out_image);
/* Removes the record only; the media file is kept. */
PLUTEUS_API pluteus_status_t pluteus_image_remove(pluteus_repo_t* repo, uint64_t image_id);

/* Verifies that every image record has its media file. Without flags, each file is only
 * opened and its first byte read, so read errors later in the file are not detected. With
 * PLUTEUS_CHECK_REHASH, each file is read completely and its contents hashed. Nothing is
 * modified. */
PLUTEUS_API pluteus_status_t pluteus_repo_check(pluteus_repo_t* repo, uint32_t flags,
                                               uint64_t* out_problem_count);
/* Reads cached results from the last successful check. Any successful change through the
 * same handle (including a successful image add that reuses an existing image) discards
 * the results. Run pluteus_repo_check again before resuming enumeration. */
PLUTEUS_API pluteus_status_t pluteus_repo_problem_at(const pluteus_repo_t* repo, uint64_t index,
                                                    pluteus_problem_view_t* out_problem);

#ifdef __cplusplus
}
#endif

#endif
