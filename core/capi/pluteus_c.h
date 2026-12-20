#ifndef PLUTEUS_C_H
#define PLUTEUS_C_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct pluteus_repo pluteus_repo_t;
typedef int32_t pluteus_status_t;

#define PLUTEUS_OK 0
#define PLUTEUS_INVALID_ARGUMENT 1
#define PLUTEUS_DUPLICATE_ID 2
#define PLUTEUS_OUT_OF_MEMORY 3
#define PLUTEUS_INTERNAL_ERROR 4

#define PLUTEUS_MEDIA_BOOK 0
#define PLUTEUS_MEDIA_CD 1
#define PLUTEUS_MEDIA_DVD 2

/* All strings are UTF-8. title and creator must be non-null; the others may be null.
 * The repository copies the strings. A handle must not be used concurrently. */
pluteus_status_t pluteus_repo_create(pluteus_repo_t** out_repo);
void pluteus_repo_destroy(pluteus_repo_t* repo);
pluteus_status_t pluteus_repo_add(pluteus_repo_t* repo, uint64_t id, int32_t type,
                                  const char* title, const char* creator, int32_t release_year,
                                  const char* external_id, const char* notes);
pluteus_status_t pluteus_repo_count(const pluteus_repo_t* repo, uint64_t* out_count);

#ifdef __cplusplus
}
#endif

#endif
