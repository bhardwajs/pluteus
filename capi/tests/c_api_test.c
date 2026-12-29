#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#endif

#include "pluteus/c_api.h"

#ifdef PLUTEUS_CAPI_STATIC_TEST
#include <sqlite3.h>
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
#include <direct.h>
#include <process.h>
#include <windows.h>
#define getpid _getpid
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

#define CHECK(condition)                                                        \
    do {                                                                        \
        if (!(condition)) {                                                     \
            fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #condition); \
            return EXIT_FAILURE;                                                \
        }                                                                       \
    } while (0)

enum {
    kLibraryPathCapacity = 2048,
    kCatalogPathCapacity = kLibraryPathCapacity + sizeof "/catalog.db-wal" - 1,
    kMediaPathCapacity = kLibraryPathCapacity + sizeof "/media/00/.png" - 1 + 64,
};

static const char kPng[] = "\x89PNG\r\n\x1A\ncover";

#ifdef PLUTEUS_CAPI_STATIC_TEST
static int injected_readonly_error;

static int fault_vfs_open(sqlite3_vfs* vfs, const char* name, sqlite3_file* file, int flags,
                          int* out_flags) {
    if ((flags & SQLITE_OPEN_WAL) && injected_readonly_error == SQLITE_READONLY_DIRECTORY) {
        return injected_readonly_error;
    }
    sqlite3_vfs* parent = vfs->pNext;
    return parent->xOpen(parent, name, file, flags, out_flags);
}

static int test_journal_unavailable(const char* library) {
    sqlite3_vfs* native = sqlite3_vfs_find(NULL);
    CHECK(native != NULL);
    sqlite3_vfs fault_vfs = *native;
    fault_vfs.zName = "pluteus-capi-test-readonly-error";
    fault_vfs.xOpen = fault_vfs_open;
    injected_readonly_error = SQLITE_READONLY_DIRECTORY;
    CHECK(sqlite3_vfs_register(&fault_vfs, 1) == SQLITE_OK);

    pluteus_repo_t* repo = NULL;
    const pluteus_status_t status = pluteus_repo_open_read_only(library, &repo);
    CHECK(sqlite3_vfs_unregister(&fault_vfs) == SQLITE_OK);
    CHECK(status == PLUTEUS_JOURNAL_UNAVAILABLE && repo == NULL);
    return EXIT_SUCCESS;
}
#endif

static int remove_utf8(const char* path) {
#ifdef _WIN32
    wchar_t wide[kMediaPathCapacity];
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, wide,
                             (int)(sizeof wide / sizeof wide[0]))) {
        return -1;
    }
    return _wremove(wide);
#else
    return remove(path);
#endif
}

static int mkdir_utf8(const char* path) {
#ifdef _WIN32
    wchar_t wide[kMediaPathCapacity];
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, wide,
                             (int)(sizeof wide / sizeof wide[0]))) {
        return -1;
    }
    return _wmkdir(wide);
#else
    return mkdir(path, 0700);
#endif
}

static int rmdir_utf8(const char* path) {
#ifdef _WIN32
    wchar_t wide[kMediaPathCapacity];
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, wide,
                             (int)(sizeof wide / sizeof wide[0]))) {
        return -1;
    }
    return _wrmdir(wide);
#else
    return rmdir(path);
#endif
}

static int test_in_memory(void) {
    pluteus_repo_t* repo = NULL;
    uint64_t count = 99;
    uint64_t id = 0;
    uint64_t book = 0;
    pluteus_item_view_t item = {0};
    CHECK(pluteus_repo_create(NULL) == PLUTEUS_INVALID_ARGUMENT);
    CHECK(pluteus_repo_create(&repo) == PLUTEUS_OK);
    CHECK(pluteus_repo_count(repo, &count) == PLUTEUS_OK && count == 0);
    CHECK(pluteus_repo_item_at(repo, 0, &item) == PLUTEUS_OUT_OF_RANGE);
    CHECK(pluteus_repo_add(repo, PLUTEUS_MEDIA_CD, "Album", "Artist", 2000, NULL, NULL, &id)
          == PLUTEUS_OK && id != 0);
    CHECK(pluteus_repo_add(repo, 99, "Title", "Creator", 2000, NULL, NULL, &id)
          == PLUTEUS_INVALID_ARGUMENT && id == 1);
    CHECK(pluteus_repo_add(repo, PLUTEUS_MEDIA_BOOK, NULL, "Creator", 2000, NULL, NULL, NULL)
          == PLUTEUS_INVALID_ARGUMENT);
    CHECK(pluteus_repo_add(repo, PLUTEUS_MEDIA_BOOK, "Book", "Author", 2024, "isbn", "notes",
                           &book) == PLUTEUS_OK && book == 2);
    CHECK(pluteus_repo_get(repo, book, &item) == PLUTEUS_OK && item.id == book);
    CHECK(pluteus_repo_get(NULL, book, &item) == PLUTEUS_INVALID_ARGUMENT);
    CHECK(pluteus_repo_get(repo, book, NULL) == PLUTEUS_INVALID_ARGUMENT);
    pluteus_item_summary_t summary = {0};
    CHECK(pluteus_repo_summary_at(repo, 0, &summary) == PLUTEUS_OK &&
          summary.id == id && summary.type == PLUTEUS_MEDIA_CD &&
          summary.release_year == 2000 && strcmp(summary.creator, "Artist") == 0);
    CHECK(pluteus_repo_summary_at(repo, 2, &summary) == PLUTEUS_OUT_OF_RANGE && summary.id == id);
    CHECK(pluteus_repo_summary_at(NULL, 0, &summary) == PLUTEUS_INVALID_ARGUMENT);
    CHECK(pluteus_repo_summary_at(repo, 0, NULL) == PLUTEUS_INVALID_ARGUMENT);
    const char* borrowed_title = item.title;
    const char* borrowed_notes = item.notes;
    CHECK(pluteus_repo_count(repo, &count) == PLUTEUS_OK && count == 2);
    CHECK(pluteus_repo_count(NULL, &count) == PLUTEUS_INVALID_ARGUMENT);
    CHECK(pluteus_repo_count(repo, NULL) == PLUTEUS_INVALID_ARGUMENT);

    /* In-memory enumeration follows insertion order. */
    CHECK(pluteus_repo_item_at(repo, 0, &item) == PLUTEUS_OK);
    CHECK(item.id == id && item.type == PLUTEUS_MEDIA_CD && item.release_year == 2000);
    CHECK(strcmp(item.title, "Album") == 0 && strcmp(item.creator, "Artist") == 0);
    CHECK(strcmp(item.external_id, "") == 0 && strcmp(item.notes, "") == 0);
    CHECK(pluteus_repo_item_at(repo, 1, &item) == PLUTEUS_OK);
    CHECK(item.id == book && strcmp(item.external_id, "isbn") == 0 &&
          strcmp(item.notes, "notes") == 0);
    CHECK(strcmp(borrowed_title, "Book") == 0 && strcmp(borrowed_notes, "notes") == 0);
    CHECK(pluteus_repo_item_at(repo, UINT64_MAX, &item) == PLUTEUS_OUT_OF_RANGE && item.id == book);
    CHECK(pluteus_repo_item_at(NULL, 0, &item) == PLUTEUS_INVALID_ARGUMENT);
    CHECK(pluteus_repo_item_at(repo, 0, NULL) == PLUTEUS_INVALID_ARGUMENT);

    CHECK(pluteus_repo_update(NULL, book, PLUTEUS_MEDIA_DVD, "Film", "Director", 2001, NULL,
                              NULL) == PLUTEUS_INVALID_ARGUMENT);
    CHECK(pluteus_repo_update(repo, book, PLUTEUS_MEDIA_DVD, NULL, "Director", 2001, NULL,
                              NULL) == PLUTEUS_INVALID_ARGUMENT);
    CHECK(pluteus_repo_update(repo, book, PLUTEUS_MEDIA_DVD, "Film", NULL, 2001, NULL,
                              NULL) == PLUTEUS_INVALID_ARGUMENT);
    CHECK(pluteus_repo_update(repo, book, PLUTEUS_MEDIA_DVD + 1, "Film", "Director", 2001, NULL,
                              NULL) == PLUTEUS_INVALID_ARGUMENT);
    CHECK(pluteus_repo_item_at(repo, 0, &item) == PLUTEUS_OK && item.id == id);
    CHECK(pluteus_repo_summary_at(repo, 0, &summary) == PLUTEUS_OK && summary.id == id);
    CHECK(pluteus_repo_update(repo, book, PLUTEUS_MEDIA_DVD, "A Film", "Director", 2001, NULL,
                              "boxed") == PLUTEUS_OK);
    CHECK(pluteus_repo_item_at(repo, 1, &item) == PLUTEUS_OK && item.id == book &&
          strcmp(item.title, "A Film") == 0);
    CHECK(pluteus_repo_summary_at(repo, 1, &summary) == PLUTEUS_OK && summary.id == book &&
          strcmp(summary.title, "A Film") == 0);
    CHECK(pluteus_repo_get(repo, book, &item) == PLUTEUS_OK && item.type == PLUTEUS_MEDIA_DVD &&
          strcmp(item.title, "A Film") == 0 && strcmp(item.notes, "boxed") == 0);
    CHECK(pluteus_repo_update(repo, 12345, PLUTEUS_MEDIA_DVD, "x", "y", 0, NULL, NULL)
          == PLUTEUS_NOT_FOUND);
    CHECK(pluteus_repo_get(repo, 12345, &item) == PLUTEUS_NOT_FOUND && item.id == book);
    CHECK(pluteus_repo_remove(NULL, id) == PLUTEUS_INVALID_ARGUMENT);
    CHECK(pluteus_image_add_file(repo, book, PLUTEUS_IMAGE_COVER, "cover.png", NULL)
          == PLUTEUS_INVALID_ARGUMENT);
    pluteus_image_view_t image = {0};
    image.id = 42;
    CHECK(pluteus_image_count(repo, book, &count) == PLUTEUS_OK && count == 0);
    CHECK(pluteus_image_at(repo, book, 0, &image) == PLUTEUS_OUT_OF_RANGE && image.id == 42);
    CHECK(pluteus_repo_remove(repo, id) == PLUTEUS_OK);
    CHECK(pluteus_repo_remove(repo, id) == PLUTEUS_NOT_FOUND);
    CHECK(pluteus_repo_count(repo, &count) == PLUTEUS_OK && count == 1);
    pluteus_repo_destroy(repo);
    pluteus_repo_destroy(NULL);
    return EXIT_SUCCESS;
}

static int test_library(const char* library, const char* source) {
    pluteus_repo_t* repo = NULL;
    pluteus_repo_t* readonly = NULL;
    uint64_t id = 0;
    uint64_t image = 0;
    uint64_t count = 0;
    pluteus_item_view_t item = {0};
    pluteus_image_view_t view = {0};
    pluteus_problem_view_t problem = {0};
    char media_path[kMediaPathCapacity * 4];
    char catalog_path[kCatalogPathCapacity];

    CHECK(pluteus_repo_open(NULL, &repo) == PLUTEUS_INVALID_ARGUMENT);
    CHECK(pluteus_repo_open("", &repo) == PLUTEUS_INVALID_ARGUMENT);
    CHECK(pluteus_repo_open(library, NULL) == PLUTEUS_INVALID_ARGUMENT);
    CHECK(pluteus_repo_open_read_only(NULL, &readonly) == PLUTEUS_INVALID_ARGUMENT);
    CHECK(pluteus_repo_open_read_only("", &readonly) == PLUTEUS_INVALID_ARGUMENT);
    CHECK(pluteus_repo_open_read_only(library, NULL) == PLUTEUS_INVALID_ARGUMENT);
    CHECK(pluteus_repo_open(library, &repo) == PLUTEUS_OK);
    CHECK(pluteus_repo_open_read_only(library, &readonly) == PLUTEUS_OK);
    CHECK(pluteus_repo_count(readonly, &count) == PLUTEUS_OK && count == 0);
    uint64_t unchanged_id = 99;
    CHECK(pluteus_repo_add(readonly, PLUTEUS_MEDIA_BOOK, "No write", "Author", 2020, NULL, NULL,
                           &unchanged_id) == PLUTEUS_IO_ERROR &&
          unchanged_id == 99);
    pluteus_repo_destroy(readonly);
    CHECK(pluteus_repo_add(repo, PLUTEUS_MEDIA_BOOK, "Book \xE2\x98\x83", "Author", 2020, "isbn",
                           NULL, &id)
          == PLUTEUS_OK);
    CHECK(pluteus_image_add_file(repo, id, 7, source, NULL) == PLUTEUS_INVALID_ARGUMENT);
    CHECK(pluteus_image_add_file(NULL, id, PLUTEUS_IMAGE_COVER, source, NULL)
          == PLUTEUS_INVALID_ARGUMENT);
    CHECK(pluteus_image_add_file(repo, id, PLUTEUS_IMAGE_COVER, NULL, NULL)
          == PLUTEUS_INVALID_ARGUMENT);
    CHECK(pluteus_image_add_file(repo, id, PLUTEUS_IMAGE_COVER, "", NULL)
          == PLUTEUS_INVALID_ARGUMENT);
    CHECK(pluteus_image_count(NULL, id, &count) == PLUTEUS_INVALID_ARGUMENT);
    CHECK(pluteus_image_count(repo, id, NULL) == PLUTEUS_INVALID_ARGUMENT);
    CHECK(pluteus_image_at(NULL, id, 0, &view) == PLUTEUS_INVALID_ARGUMENT);
    CHECK(pluteus_image_at(repo, id, 0, NULL) == PLUTEUS_INVALID_ARGUMENT);
    CHECK(pluteus_image_remove(NULL, 1) == PLUTEUS_INVALID_ARGUMENT);
    CHECK(pluteus_image_add_file(repo, id + 1, PLUTEUS_IMAGE_COVER, source, NULL)
          == PLUTEUS_NOT_FOUND);
    CHECK(pluteus_image_add_file(repo, id, PLUTEUS_IMAGE_COVER, library, NULL)
          == PLUTEUS_IO_ERROR);
    CHECK(pluteus_image_add_file(repo, id, PLUTEUS_IMAGE_COVER, source, &image) == PLUTEUS_OK);
    CHECK(snprintf(catalog_path, sizeof catalog_path, "%s/catalog.db", library) <
          (int)sizeof catalog_path);
    count = image;
    CHECK(pluteus_image_add_file(repo, id, PLUTEUS_IMAGE_PHOTO, catalog_path, &count)
          == PLUTEUS_UNSUPPORTED_FORMAT && count == image);
    pluteus_repo_destroy(repo);

    /* Reopening sees the item and its cover. */
    repo = NULL;
    CHECK(pluteus_repo_open(library, &repo) == PLUTEUS_OK);
    CHECK(pluteus_repo_count(repo, &count) == PLUTEUS_OK && count == 1);
    CHECK(pluteus_repo_get(repo, id, &item) == PLUTEUS_OK &&
          strcmp(item.title, "Book \xE2\x98\x83") == 0 &&
          strcmp(item.external_id, "isbn") == 0 && strcmp(item.notes, "") == 0);
    CHECK(strcmp(item.title, "Book \xE2\x98\x83") == 0);
    CHECK(pluteus_image_count(repo, id, &count) == PLUTEUS_OK && count == 1);
    CHECK(pluteus_image_at(repo, id, 1, &view) == PLUTEUS_OUT_OF_RANGE);
    CHECK(pluteus_image_at(repo, id, 0, &view) == PLUTEUS_OK);
    CHECK(view.id == image && view.item_id == id && view.role == PLUTEUS_IMAGE_COVER &&
          view.file_state == PLUTEUS_IMAGE_FILE_PRESENT && view.bytes == sizeof kPng - 1);
    CHECK(strcmp(view.sha256,
                 "401326cb307d7998aeec563482b28743a05152934359f5ceb397ff42cb9122b6") == 0);
    CHECK(strlen(view.path) < sizeof media_path);
    strcpy(media_path, view.path);
    CHECK(pluteus_repo_check(NULL, 0, &count) == PLUTEUS_INVALID_ARGUMENT);
    CHECK(pluteus_repo_check(repo, 0, NULL) == PLUTEUS_INVALID_ARGUMENT);
    CHECK(pluteus_repo_check(repo, 2, &count) == PLUTEUS_INVALID_ARGUMENT);
    CHECK(pluteus_repo_check(repo, PLUTEUS_CHECK_REHASH, &count) == PLUTEUS_OK && count == 0);

    /* A deleted library copy is reported, then restored by importing it again. */
    CHECK(remove_utf8(media_path) == 0);
    CHECK(pluteus_image_at(repo, id, 0, &view) == PLUTEUS_OK &&
          view.file_state == PLUTEUS_IMAGE_FILE_MISSING);
    CHECK(pluteus_repo_check(repo, 0, &count) == PLUTEUS_OK && count == 1);
    CHECK(pluteus_repo_problem_at(NULL, 0, &problem) == PLUTEUS_INVALID_ARGUMENT);
    CHECK(pluteus_repo_problem_at(repo, 0, NULL) == PLUTEUS_INVALID_ARGUMENT);
    CHECK(pluteus_repo_problem_at(repo, 1, &problem) == PLUTEUS_OUT_OF_RANGE);
    CHECK(pluteus_repo_problem_at(repo, 0, &problem) == PLUTEUS_OK);
    CHECK(problem.image_id == image && problem.item_id == id &&
          problem.kind == PLUTEUS_PROBLEM_MISSING && strcmp(problem.path, media_path) == 0);
    CHECK(pluteus_image_add_file(repo, id, PLUTEUS_IMAGE_PHOTO, source, &count) == PLUTEUS_OK &&
          count == image);
    CHECK(pluteus_repo_problem_at(repo, 0, &problem) == PLUTEUS_OUT_OF_RANGE);
    CHECK(pluteus_repo_check(repo, PLUTEUS_CHECK_REHASH, &count) == PLUTEUS_OK && count == 0);
    CHECK(pluteus_image_at(repo, id, 0, &view) == PLUTEUS_OK &&
          view.file_state == PLUTEUS_IMAGE_FILE_PRESENT);

    /* Anything other than a regular file keeps the metadata but is unavailable. */
    CHECK(remove_utf8(media_path) == 0 && mkdir_utf8(media_path) == 0);
    CHECK(pluteus_image_at(repo, id, 0, &view) == PLUTEUS_OK && view.id == image &&
          view.role == PLUTEUS_IMAGE_COVER &&
          view.file_state == PLUTEUS_IMAGE_FILE_UNAVAILABLE &&
          strcmp(view.path, media_path) == 0);
    CHECK(rmdir_utf8(media_path) == 0);
#ifndef _WIN32
    CHECK(symlink(source, media_path) == 0);
    CHECK(pluteus_image_at(repo, id, 0, &view) == PLUTEUS_OK &&
          view.file_state == PLUTEUS_IMAGE_FILE_UNAVAILABLE);
    CHECK(remove(media_path) == 0);
    {
        /* A symlinked shard is rejected even though the file behind it is intact. */
        char shard[kMediaPathCapacity * 4];
        char moved[kMediaPathCapacity * 4 + sizeof ".real"];
        strcpy(shard, media_path);
        *strrchr(shard, '/') = '\0';
        snprintf(moved, sizeof moved, "%s.real", shard);
        CHECK(pluteus_image_add_file(repo, id, PLUTEUS_IMAGE_COVER, source, NULL) == PLUTEUS_OK);
        CHECK(rename(shard, moved) == 0 && symlink(moved, shard) == 0);
        CHECK(pluteus_image_at(repo, id, 0, &view) == PLUTEUS_OK &&
              view.file_state == PLUTEUS_IMAGE_FILE_UNAVAILABLE);
        CHECK(remove(shard) == 0 && rename(moved, shard) == 0);
    }
#endif
    CHECK(pluteus_image_add_file(repo, id, PLUTEUS_IMAGE_COVER, source, NULL) == PLUTEUS_OK);
    CHECK(pluteus_image_at(repo, id, 0, &view) == PLUTEUS_OK &&
          view.file_state == PLUTEUS_IMAGE_FILE_PRESENT);
    CHECK(pluteus_image_count(repo, id, &count) == PLUTEUS_OK && count == 1);

    CHECK(pluteus_repo_open_read_only(library, &readonly) == PLUTEUS_OK);
    CHECK(pluteus_repo_get(readonly, id, &item) == PLUTEUS_OK);
    CHECK(pluteus_image_remove(repo, image) == PLUTEUS_OK);
    CHECK(pluteus_image_remove(repo, image) == PLUTEUS_NOT_FOUND);
    CHECK(pluteus_image_count(repo, id, &count) == PLUTEUS_OK && count == 0);
    CHECK(pluteus_repo_remove(repo, id) == PLUTEUS_OK);
    CHECK(pluteus_image_count(readonly, id, &count) == PLUTEUS_OK && count == 1);
    CHECK(pluteus_image_at(readonly, id, 0, &view) == PLUTEUS_OK && view.id == image);
    pluteus_repo_destroy(readonly);
    pluteus_repo_destroy(repo);
    return EXIT_SUCCESS;
}

static int test_image_snapshot_refresh(const char* library, const char* source) {
    pluteus_repo_t* reader = NULL;
    pluteus_repo_t* writer = NULL;
    uint64_t id = 0;
    uint64_t other = 0;
    uint64_t cover = 0;
    uint64_t photo = 0;
    uint64_t imported = 0;
    uint64_t count = 0;
    pluteus_image_view_t view = {0};
    pluteus_item_view_t item = {0};

    CHECK(pluteus_repo_open(library, &writer) == PLUTEUS_OK);
    CHECK(pluteus_repo_add(writer, PLUTEUS_MEDIA_BOOK, "Before", "Author", 2020, NULL, NULL,
                           &id) == PLUTEUS_OK);
    CHECK(pluteus_repo_add(writer, PLUTEUS_MEDIA_BOOK, "Other", "Author", 2020, NULL, NULL,
                           &other) == PLUTEUS_OK);
    CHECK(pluteus_image_add_file(writer, id, PLUTEUS_IMAGE_COVER, source, &cover) == PLUTEUS_OK);
    CHECK(pluteus_image_add_file(writer, other, PLUTEUS_IMAGE_PHOTO, source, &photo) == PLUTEUS_OK);

    CHECK(pluteus_repo_open(library, &reader) == PLUTEUS_OK);
    CHECK(pluteus_image_at(reader, id, 0, &view) == PLUTEUS_OK && view.id == cover);
    CHECK(pluteus_image_count(reader, other, &count) == PLUTEUS_OK && count == 1);
    CHECK(pluteus_repo_update(writer, id, PLUTEUS_MEDIA_BOOK, "After", "Author", 2020, NULL,
                              NULL) == PLUTEUS_OK);
    CHECK(pluteus_image_remove(writer, photo) == PLUTEUS_OK);
    CHECK(pluteus_repo_get(reader, id, &item) == PLUTEUS_OK && strcmp(item.title, "Before") == 0);
    CHECK(pluteus_image_count(reader, other, &count) == PLUTEUS_OK && count == 1);

    CHECK(pluteus_image_add_file(reader, id, PLUTEUS_IMAGE_COVER, source, &imported) == PLUTEUS_OK &&
          imported == cover);
    CHECK(pluteus_repo_get(reader, id, &item) == PLUTEUS_OK && strcmp(item.title, "After") == 0);
    CHECK(pluteus_image_count(reader, other, &count) == PLUTEUS_OK && count == 0);
    pluteus_repo_destroy(reader);

    CHECK(pluteus_repo_remove(writer, id) == PLUTEUS_OK);
    CHECK(pluteus_repo_remove(writer, other) == PLUTEUS_OK);
    pluteus_repo_destroy(writer);
    return EXIT_SUCCESS;
}

static int test_snapshot(const char* library) {
    pluteus_repo_t* first = NULL;
    pluteus_repo_t* second = NULL;
    uint64_t id = 0;
    uint64_t other = 0;
    uint64_t banana = 0;
    uint64_t replacement = 0;
    uint64_t count = 0;
    pluteus_item_view_t item = {0};
    pluteus_item_summary_t summary = {0};

    CHECK(pluteus_repo_open(library, &first) == PLUTEUS_OK);
    CHECK(pluteus_repo_add(first, PLUTEUS_MEDIA_BOOK, "Banana", "Author", 2020, NULL, NULL,
                           &banana) == PLUTEUS_OK);
    CHECK(pluteus_repo_add(first, PLUTEUS_MEDIA_BOOK, "apple", "Author", 2020, "isbn", "Notes",
                           &id) == PLUTEUS_OK);
    CHECK(pluteus_repo_add(first, PLUTEUS_MEDIA_BOOK, "APPLE", "Author", 2020, NULL, NULL,
                           &other) == PLUTEUS_OK);
    CHECK(pluteus_repo_open(library, &second) == PLUTEUS_OK);
    CHECK(pluteus_repo_summary_at(first, 0, &summary) == PLUTEUS_OK && summary.id == id);
    const char* borrowed_title = summary.title;
    CHECK(pluteus_repo_remove(second, id) == PLUTEUS_OK);

    /* A handle retains one consistent snapshot until that handle changes the catalog. */
    CHECK(pluteus_repo_count(first, &count) == PLUTEUS_OK && count == 3);
    CHECK(pluteus_repo_item_at(first, 0, &item) == PLUTEUS_OK && item.id == id);
    CHECK(strcmp(item.external_id, "isbn") == 0 && strcmp(item.notes, "Notes") == 0);
    CHECK(pluteus_repo_summary_at(first, 1, &summary) == PLUTEUS_OK && summary.id == other);
    CHECK(pluteus_repo_item_at(first, 1, &item) == PLUTEUS_OK && item.id == other);
    CHECK(pluteus_repo_summary_at(first, 2, &summary) == PLUTEUS_OK && summary.id == banana);
    CHECK(pluteus_repo_item_at(first, 2, &item) == PLUTEUS_OK && item.id == banana);
    CHECK(pluteus_repo_item_at(first, UINT64_MAX, &item) == PLUTEUS_OUT_OF_RANGE &&
          item.id == banana);
    CHECK(pluteus_repo_item_at(first, 0, &item) == PLUTEUS_OK && item.id == id);
    CHECK(pluteus_repo_remove(first, id) == PLUTEUS_NOT_FOUND);
    CHECK(strcmp(borrowed_title, "apple") == 0 &&
          pluteus_repo_count(first, &count) == PLUTEUS_OK && count == 3);
    CHECK(pluteus_repo_add(first, PLUTEUS_MEDIA_CD, "New", "Artist", 2021, NULL, NULL,
                           &replacement)
          == PLUTEUS_OK);
    CHECK(replacement != id);
    CHECK(pluteus_repo_count(first, &count) == PLUTEUS_OK && count == 3);
    CHECK(pluteus_repo_get(first, id, &item) == PLUTEUS_NOT_FOUND);
    CHECK(pluteus_repo_item_at(first, 0, &item) == PLUTEUS_OK && item.id == other);
    CHECK(pluteus_repo_summary_at(first, 0, &summary) == PLUTEUS_OK && summary.id == other);
    CHECK(pluteus_repo_update(first, other, PLUTEUS_MEDIA_BOOK, "zebra", "Author", 2020, NULL,
                              NULL) == PLUTEUS_OK);
    CHECK(pluteus_repo_item_at(first, 0, &item) == PLUTEUS_OK && item.id == banana);
    CHECK(pluteus_repo_summary_at(first, 0, &summary) == PLUTEUS_OK && summary.id == banana);
    CHECK(pluteus_repo_item_at(first, 2, &item) == PLUTEUS_OK && item.id == other);
    CHECK(pluteus_repo_summary_at(first, 2, &summary) == PLUTEUS_OK && summary.id == other);

    pluteus_repo_destroy(second);
    pluteus_repo_destroy(first);
    return EXIT_SUCCESS;
}

#ifdef _WIN32
static int utf8_from_wide(const wchar_t* wide, char* utf8, size_t capacity) {
    const int required = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide, -1, NULL, 0,
                                              NULL, NULL);
    if (required <= 0 || (size_t)required > capacity) {
        return 0;
    }
    return WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide, -1, utf8, required, NULL,
                               NULL) == required;
}

static void remove_library(const wchar_t* library) {
    wchar_t path[kMediaPathCapacity];
    swprintf(path, sizeof path / sizeof path[0],
             L"%ls\\media\\40\\401326cb307d7998aeec563482b28743a05152934359f5ceb397ff42cb9122b6.png",
             library);
    _wremove(path);
    swprintf(path, sizeof path / sizeof path[0], L"%ls\\media\\40", library);
    _wrmdir(path);
    swprintf(path, sizeof path / sizeof path[0], L"%ls\\media", library);
    _wrmdir(path);
    swprintf(path, sizeof path / sizeof path[0], L"%ls\\catalog.db", library);
    _wremove(path);
    swprintf(path, sizeof path / sizeof path[0], L"%ls\\catalog.db-wal", library);
    _wremove(path);
    swprintf(path, sizeof path / sizeof path[0], L"%ls\\catalog.db-shm", library);
    _wremove(path);
    _wrmdir(library);
}

#else
static long long wal_size(const char* library) {
    char path[kCatalogPathCapacity];
    struct stat info;
    const int length = snprintf(path, sizeof path, "%s/catalog.db-wal", library);
    if (length < 0 || (size_t)length >= sizeof path) {
        fprintf(stderr, "could not format WAL test path: %s\n", library);
        return -1;
    }
    return stat(path, &info) == 0 ? (long long)info.st_size : -1;
}

static int test_wal_recycling(const char* library) {
    pluteus_repo_t* writer = NULL;
    pluteus_repo_t* reader = NULL;
    pluteus_item_view_t item = {0};
    uint64_t id = 0;
    const int cycles = 2500;

    CHECK(pluteus_repo_open(library, &writer) == PLUTEUS_OK);
    CHECK(pluteus_repo_add(writer, PLUTEUS_MEDIA_BOOK, "WAL", "Author", 0, NULL, NULL, &id)
          == PLUTEUS_OK);
    for (int year = 1; year <= cycles; ++year) {
        CHECK(pluteus_repo_get(writer, id, &item) == PLUTEUS_OK && item.release_year == year - 1);
        CHECK(pluteus_repo_update(writer, id, PLUTEUS_MEDIA_BOOK, "WAL", "Author", year,
                                  NULL, NULL) == PLUTEUS_OK);
    }
    const long long recycled = wal_size(library);
    CHECK(recycled > 0 && recycled < 5 * 1024 * 1024);

    CHECK(pluteus_repo_open(library, &reader) == PLUTEUS_OK);
    CHECK(pluteus_repo_get(reader, id, &item) == PLUTEUS_OK && item.release_year == cycles);
    for (int year = cycles + 1; year <= 2 * cycles; ++year) {
        CHECK(pluteus_repo_get(writer, id, &item) == PLUTEUS_OK && item.release_year == year - 1);
        CHECK(pluteus_repo_update(writer, id, PLUTEUS_MEDIA_BOOK, "WAL", "Author", year,
                                  NULL, NULL) == PLUTEUS_OK);
    }
    CHECK(pluteus_repo_get(reader, id, &item) == PLUTEUS_OK && item.release_year == cycles);
    const long long pinned = wal_size(library);
    CHECK(pinned > recycled);
    pluteus_repo_destroy(reader);

    for (int year = 2 * cycles + 1; year <= 3 * cycles; ++year) {
        CHECK(pluteus_repo_get(writer, id, &item) == PLUTEUS_OK && item.release_year == year - 1);
        CHECK(pluteus_repo_update(writer, id, PLUTEUS_MEDIA_BOOK, "WAL", "Author", year,
                                  NULL, NULL) == PLUTEUS_OK);
    }
    const long long caught_up = wal_size(library);
    CHECK(caught_up > 0 && caught_up < pinned + 1024 * 1024);
    CHECK(pluteus_repo_get(writer, id, &item) == PLUTEUS_OK && item.release_year == 3 * cycles);
    pluteus_repo_destroy(writer);
    return EXIT_SUCCESS;
}

/* Best-effort removal of the files a library holds after test_library. */
static void remove_library(const char* library) {
    char path[kMediaPathCapacity];
    snprintf(path, sizeof path,
             "%s/media/40/401326cb307d7998aeec563482b28743a05152934359f5ceb397ff42cb9122b6.png",
             library);
    remove(path);
    snprintf(path, sizeof path, "%s/media/40", library);
    rmdir(path);
    snprintf(path, sizeof path, "%s/media", library);
    rmdir(path);
    snprintf(path, sizeof path, "%s/catalog.db", library);
    remove(path);
    snprintf(path, sizeof path, "%s/catalog.db-wal", library);
    remove(path);
    snprintf(path, sizeof path, "%s/catalog.db-shm", library);
    remove(path);
    rmdir(library);
}
#endif

int main(void) {
#ifdef _WIN32
    wchar_t temp[2048];
    wchar_t root[2048];
    wchar_t library[kLibraryPathCapacity];
    wchar_t source_path[sizeof root / sizeof root[0] + sizeof "/cover.png" - 1];
    char library_utf8[8192];
    char source_utf8[4 * (sizeof source_path / sizeof source_path[0])];
    DWORD temp_len = GetTempPathW((DWORD)(sizeof temp / sizeof temp[0]), temp);
    if (temp_len == 0 || temp_len >= sizeof temp / sizeof temp[0]) {
        return EXIT_FAILURE;
    }
    int root_created = 0;
    for (unsigned attempt = 0; attempt < 100; ++attempt) {
        const int length = swprintf(root, sizeof root / sizeof root[0],
                                    L"%lspluteus-capi-\u03A9-%ld-%lld-%u", temp,
                                    (long)getpid(), (long long)time(NULL), attempt);
        if (length < 0 || (size_t)length >= sizeof root / sizeof root[0]) {
            return EXIT_FAILURE;
        }
        if (CreateDirectoryW(root, NULL)) {
            root_created = 1;
            break;
        }
        const DWORD error = GetLastError();
        if (error != ERROR_ALREADY_EXISTS && error != ERROR_FILE_EXISTS) {
            return EXIT_FAILURE;
        }
    }
    if (!root_created) {
        return EXIT_FAILURE;
    }
    const int library_length =
        swprintf(library, sizeof library / sizeof library[0], L"%ls\\library", root);
    const int source_length =
        swprintf(source_path, sizeof source_path / sizeof source_path[0], L"%ls\\cover.png", root);
    if (library_length < 0 || (size_t)library_length >= sizeof library / sizeof library[0] ||
        source_length < 0 || (size_t)source_length >= sizeof source_path / sizeof source_path[0] ||
        test_in_memory() != EXIT_SUCCESS ||
        !utf8_from_wide(library, library_utf8, sizeof library_utf8) ||
        !utf8_from_wide(source_path, source_utf8, sizeof source_utf8)) {
        RemoveDirectoryW(root);
        return EXIT_FAILURE;
    }
    FILE* file = _wfopen(source_path, L"wb");
    if (!file || fwrite(kPng, 1, sizeof kPng - 1, file) != sizeof kPng - 1) {
        if (file) fclose(file);
        _wremove(source_path);
        RemoveDirectoryW(root);
        return EXIT_FAILURE;
    }
    fclose(file);
    int result = test_library(library_utf8, source_utf8);
#ifdef PLUTEUS_CAPI_STATIC_TEST
    if (result == EXIT_SUCCESS) {
        result = test_journal_unavailable(library_utf8);
    }
#endif
    if (result == EXIT_SUCCESS) {
        result = test_image_snapshot_refresh(library_utf8, source_utf8);
    }
    if (result == EXIT_SUCCESS) {
        result = test_snapshot(library_utf8);
    }
    _wremove(source_path);
    remove_library(library);
    RemoveDirectoryW(root);
    return result;
#else
    const char* tmp = getenv("TMPDIR");
    char root[1024];
    char library[kLibraryPathCapacity];
    char source[sizeof root + sizeof "/cover.png" - 1];
    int result = EXIT_FAILURE;

    if (test_in_memory() != EXIT_SUCCESS) {
        return EXIT_FAILURE;
    }
    if (!tmp || !*tmp) {
        tmp = getenv("TEMP");
    }
    if (!tmp || !*tmp) {
        tmp = "/tmp";
    }
    const int root_length = snprintf(root, sizeof root, "%s/pluteus-capi-XXXXXX", tmp);
    if (root_length < 0 || (size_t)root_length >= sizeof root || !mkdtemp(root)) {
        return EXIT_FAILURE;
    }
    const int library_length = snprintf(library, sizeof library, "%s/library", root);
    if (library_length < 0 || (size_t)library_length >= sizeof library) {
        rmdir(root);
        return EXIT_FAILURE;
    }
    const int source_length = snprintf(source, sizeof source, "%s/cover.png", root);
    if (source_length < 0 || (size_t)source_length >= sizeof source) {
        rmdir(root);
        return EXIT_FAILURE;
    }
    FILE* file = fopen(source, "wb");
    if (!file || fwrite(kPng, 1, sizeof kPng - 1, file) != sizeof kPng - 1) {
        if (file) fclose(file);
        remove(source);
        rmdir(root);
        return EXIT_FAILURE;
    }
    fclose(file);
    result = test_library(library, source);
#ifdef PLUTEUS_CAPI_STATIC_TEST
    if (result == EXIT_SUCCESS) {
        result = test_journal_unavailable(library);
    }
#endif
    if (result == EXIT_SUCCESS) {
        result = test_image_snapshot_refresh(library, source);
    }
    if (result == EXIT_SUCCESS) {
        result = test_snapshot(library);
    }
    if (result == EXIT_SUCCESS) {
        result = test_wal_recycling(library);
    }
    remove(source);
    remove_library(library);
    rmdir(root);
    return result;
#endif
}
