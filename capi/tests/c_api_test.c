#include "pluteus/c_api.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(condition)                                                        \
    do {                                                                        \
        if (!(condition)) {                                                     \
            fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #condition); \
            return EXIT_FAILURE;                                                \
        }                                                                       \
    } while (0)

int main(void) {
    pluteus_repo_t* repo = NULL;
    uint64_t count = 99;
    pluteus_item_view_t item = {0};
    CHECK(pluteus_repo_create(NULL) == PLUTEUS_INVALID_ARGUMENT);
    CHECK(pluteus_repo_create(&repo) == PLUTEUS_OK);
    CHECK(pluteus_repo_count(repo, &count) == PLUTEUS_OK && count == 0);
    CHECK(pluteus_repo_item_at(repo, 0, &item) == PLUTEUS_OUT_OF_RANGE);
    CHECK(pluteus_repo_add(repo, 42, PLUTEUS_MEDIA_CD, "Album", "Artist", 2000, NULL, NULL)
          == PLUTEUS_OK);
    CHECK(pluteus_repo_add(repo, 42, PLUTEUS_MEDIA_CD, "Album", "Artist", 2000, NULL, NULL)
          == PLUTEUS_DUPLICATE_ID);
    CHECK(pluteus_repo_add(repo, 2, 99, "Title", "Creator", 2000, NULL, NULL)
          == PLUTEUS_INVALID_ARGUMENT);
    CHECK(pluteus_repo_add(repo, 2, PLUTEUS_MEDIA_BOOK, NULL, "Creator", 2000, NULL, NULL)
          == PLUTEUS_INVALID_ARGUMENT);
    CHECK(pluteus_repo_add(repo, 7, PLUTEUS_MEDIA_BOOK, "Book", "Author", 2024, "isbn", "notes")
          == PLUTEUS_OK);
    CHECK(pluteus_repo_count(repo, &count) == PLUTEUS_OK && count == 2);
    CHECK(pluteus_repo_count(NULL, &count) == PLUTEUS_INVALID_ARGUMENT);
    CHECK(pluteus_repo_count(repo, NULL) == PLUTEUS_INVALID_ARGUMENT);
    CHECK(pluteus_repo_item_at(repo, 0, &item) == PLUTEUS_OK);
    CHECK(item.id == 42 && item.type == PLUTEUS_MEDIA_CD && item.release_year == 2000);
    CHECK(strcmp(item.title, "Album") == 0 && strcmp(item.creator, "Artist") == 0);
    CHECK(strcmp(item.external_id, "") == 0 && strcmp(item.notes, "") == 0);
    CHECK(pluteus_repo_item_at(repo, 1, &item) == PLUTEUS_OK);
    CHECK(item.id == 7 && strcmp(item.external_id, "isbn") == 0 && strcmp(item.notes, "notes") == 0);
    CHECK(pluteus_repo_item_at(repo, UINT64_MAX, &item) == PLUTEUS_OUT_OF_RANGE && item.id == 7);
    CHECK(pluteus_repo_item_at(NULL, 0, &item) == PLUTEUS_INVALID_ARGUMENT);
    CHECK(pluteus_repo_item_at(repo, 0, NULL) == PLUTEUS_INVALID_ARGUMENT);
    pluteus_repo_destroy(repo);
    pluteus_repo_destroy(NULL);
}
