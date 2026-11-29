//
// Created by stas on 28.08.2026.
//

#ifndef QUAKEDB3_0_FLATMAP_H
#define QUAKEDB3_0_FLATMAP_H

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../../memory-mgmt/memory-mgmt/file_manager_c.h"

// Define a sentinel value that indicates an empty slot.
// This key cannot be used by actual data.
#define EMPTY_KEY -1

static inline int64_t create_key(int16_t a, int32_t b) {
    // Cast 'a' to uint16_t first to prevent sign extension of negative values,
    // then cast to uint64_t before shifting. Cast 'b' to uint32_t for the same reason.
    return ((int64_t)(int16_t)a << 32) | (int32_t)b;
}


static inline void read_key(int64_t key, int16_t *a, int32_t *b) {
    *a = (int16_t)(key >> 32);        // Extract upper 32 bits and cast back to int16_t
    *b = (int32_t)(key & 0xFFFFFFFF); // Mask lower 32 bits and cast back to int32_t
}

// Fast hash generator for 64-bit integers (SplitMix64)
static inline uint64_t splitmix64(uint64_t key) {
    key += 0x9e3779b97f4a7c15;
    key = (key ^ (key >> 30)) * 0xbf58476d1ce4e5b9;
    key = (key ^ (key >> 27)) * 0x94d049bb133111eb;
    return key ^ (key >> 31);
}

// Is home slot k outside the cyclic range (hole, j]? Then the entry at j can move into the hole.
// Used by the backward-shift delete: after it no probe chain has an empty slot inside.
static inline int flatmap_can_fill_hole(size_t hole, size_t j, size_t k) {
    if (hole <= j) return k <= hole || k > j;
    return k <= hole && k > j;
}

// ======================== Buffered FlatMap ========================
// Hash table split into pages. Only N pages live in RAM (buffer pool).
// Rest is on disk. Pattern: getExisting → loadIfSpace → evict.
// Pages hold Entry64 (int32 key, 64-bit value) — used for xids; Buffered FlatMap 64x64 below has int64 keys.
//
// ENTRIES_PER_PAGE = BLOCK_SIZE / sizeof(struct Entry64) = 682 — a page still takes a whole BLOCK_SIZE
// in the file, the 8 bytes after the table are unused
// totalPages = desired capacity / ENTRIES_PER_PAGE
// high bits of hash(key) % totalPages → pageId, low bits → slot within page

// An int32 key and a 64-bit value
struct __attribute__((__packed__)) Entry64 {
    int32_t key;
    int64_t value;
};

static inline void initialize_table64(struct Entry64* table, size_t size) {
    for (size_t i = 0; i < size; i++) {
        table[i].key = EMPTY_KEY;
        table[i].value = 0;
    }
}

// Insertion or update (Linear Probing)
static inline int insert64(struct Entry64* table, size_t size, int32_t key, int64_t value) {
    if (key == EMPTY_KEY) return -1; // Error: attempt to use the sentinel key

    uint64_t hash = splitmix64((uint64_t)key);
    size_t index = hash % size;
    size_t start_index = index;

    // Look for an empty slot or the same key (for update)
    while (table[index].key != EMPTY_KEY && table[index].key != key) {
        index = (index + 1) % size; // Step 1 to the right in case of a collision

        if (index == start_index) {
            return -1; // Error: Table is 100% full
        }
    }

    table[index].key = key;
    table[index].value = value;
    return 0; // Success
}

// Slot of the key, or -1
static inline int32_t find_slot64(struct Entry64* table, size_t size, int32_t key) {
    if (key == EMPTY_KEY) return -1;

    uint64_t hash = splitmix64((uint64_t)key);
    size_t index = hash % size;
    size_t start_index = index;

    // Iterate until we hit an empty slot
    while (table[index].key != EMPTY_KEY) {
        if (table[index].key == key) return (int32_t)index;
        index = (index + 1) % size;

        if (index == start_index) {
            break; // We traversed the entire table
        }
    }
    return -1;
}

static inline int64_t search64(struct Entry64* table, size_t size, int32_t key, int* found) {
    int32_t slot = find_slot64(table, size, key);
    if (slot < 0) {
        *found = 0; // Return error flag if the key is not found
        return 0;
    }
    *found = 1;
    return table[slot].value;
}

// Remove the key; the entries after it in its probe chain are shifted back into the hole.
// Returns 1 if the key was removed, 0 if it was not there.
static inline int remove64(struct Entry64* table, size_t size, int32_t key) {
    int32_t slot = find_slot64(table, size, key);
    if (slot < 0) return 0;

    size_t hole = (size_t)slot;
    size_t j = hole;
    while (1) {
        j = (j + 1) % size;
        if (table[j].key == EMPTY_KEY || j == (size_t)slot) break;
        size_t k = splitmix64((uint64_t)table[j].key) % size;
        if (flatmap_can_fill_hole(hole, j, k)) {
            table[hole] = table[j];
            hole = j;
        }
    }
    table[hole].key = EMPTY_KEY;
    table[hole].value = 0;
    return 1;
}

#define ENTRIES_PER_PAGE (BLOCK_SIZE / (int)sizeof(struct Entry64))

// Single buffer page in the pool
typedef struct {
    struct Entry64 table[ENTRIES_PER_PAGE];
    int32_t pageId;
    int32_t entryCount;
    int32_t pinCount;
    int8_t isUsed;
    int8_t isDirty;
} FlatMapBuffor;

// Buffer pool managing pages
typedef struct {
    FlatMapBuffor *buffors;     // pool array
    int32_t poolSize;           // how many pages fit in RAM
    int32_t totalPages;         // total logical pages (RAM + disk)
    char filePath[512];         // path to the disk file
} FlatMapBuffered;

// ----- internal helpers -----

static inline void flatmap_page_init(FlatMapBuffor *buf) {
    initialize_table64(buf->table, ENTRIES_PER_PAGE);
    buf->pageId = -1;
    buf->entryCount = 0;
    buf->pinCount = 0;
    buf->isUsed = 0;
    buf->isDirty = 0;
}

static inline int32_t flatmap_count_entries(struct Entry64 *table) {
    int32_t count = 0;
    for (int i = 0; i < ENTRIES_PER_PAGE; i++) {
        if (table[i].key != EMPTY_KEY) count++;
    }
    return count;
}

// Page of a key: high bits of the hash. The slot within the page (insert64/search64) uses the low bits,
// so the page and the slot do not depend on each other.
static inline int32_t flatmap_page_of(FlatMapBuffered *fm, int32_t key) {
    return (int32_t)((splitmix64((uint64_t)key) >> 32) % (uint64_t)fm->totalPages);
}

// Save page to disk
static inline void flatmap_save_page(FlatMapBuffered *fm, FlatMapBuffor *buf) {
    FILE *f = fopen(fm->filePath, "r+b");
    if (f == NULL) {
        // file doesn't exist yet — create
        f = fopen(fm->filePath, "w+b");
        if (f == NULL) return;
    }
    fseek(f, (long)buf->pageId * BLOCK_SIZE, SEEK_SET);
    fwrite(buf->table, 1, sizeof(buf->table), f);
    fclose(f);
}

// Load page from disk into buffer slot
static inline void flatmap_load_from_disk(FlatMapBuffered *fm, FlatMapBuffor *buf, int32_t pageId) {
    FILE *f = fopen(fm->filePath, "rb");
    if (f != NULL) {
        fseek(f, (long)pageId * BLOCK_SIZE, SEEK_SET);
        size_t read = fread(buf->table, 1, sizeof(buf->table), f);
        fclose(f);
        if (read == sizeof(buf->table)) {
            buf->entryCount = flatmap_count_entries(buf->table);
        } else {
            // Page doesn't exist on disk yet — empty
            initialize_table64(buf->table, ENTRIES_PER_PAGE);
            buf->entryCount = 0;
        }
    } else {
        // File doesn't exist yet — empty page
        initialize_table64(buf->table, ENTRIES_PER_PAGE);
        buf->entryCount = 0;
    }
    buf->pageId = pageId;
    buf->isUsed = 1;
    buf->isDirty = 0;
    buf->pinCount = 1;
}

// Give the file all totalPages pages. A page saved past the end of the file leaves a hole of zeros,
// and a page loaded from the hole looks full of key 0 — so missing pages are written as empty ones.
static inline int flatmap_extend_file(FlatMapBuffered *fm) {
    FILE *f = fopen(fm->filePath, "r+b");
    if (f == NULL) {
        // file doesn't exist yet — create
        f = fopen(fm->filePath, "w+b");
        if (f == NULL) return -1;
    }
    fseek(f, 0, SEEK_END);
    long pagesOnDisk = ftell(f) / BLOCK_SIZE;
    // a whole block: an empty table, then the unused bytes
    uint8_t empty[BLOCK_SIZE] = {0};
    initialize_table64((struct Entry64 *)empty, ENTRIES_PER_PAGE);
    fseek(f, pagesOnDisk * BLOCK_SIZE, SEEK_SET);
    for (long p = pagesOnDisk; p < fm->totalPages; p++) {
        fwrite(empty, 1, BLOCK_SIZE, f);
    }
    fclose(f);
    return 0;
}

// ----- buffer pool management (same pattern as BtreeBuffors) -----

// 1. Check if page is already in pool
static inline FlatMapBuffor* flatmap_get_existing(FlatMapBuffered *fm, int32_t pageId) {
    for (int i = 0; i < fm->poolSize; i++) {
        if (fm->buffors[i].isUsed && fm->buffors[i].pageId == pageId) {
            fm->buffors[i].pinCount = 1;
            return &fm->buffors[i];
        }
    }
    return NULL;
}

// 2. Load into empty pool slot
static inline FlatMapBuffor* flatmap_load_if_space(FlatMapBuffered *fm, int32_t pageId) {
    for (int i = 0; i < fm->poolSize; i++) {
        if (!fm->buffors[i].isUsed) {
            flatmap_load_from_disk(fm, &fm->buffors[i], pageId);
            return &fm->buffors[i];
        }
    }
    return NULL;
}

// 3. Evict a page (dirty → save to disk), then load the new one
static inline FlatMapBuffor* flatmap_evict(FlatMapBuffered *fm, int32_t pageId) {
    while (1) {
        for (int i = 0; i < fm->poolSize; i++) {
            if (fm->buffors[i].isUsed && fm->buffors[i].pinCount == 0) {
                // Write back if dirty
                if (fm->buffors[i].isDirty) {
                    flatmap_save_page(fm, &fm->buffors[i]);
                }
                // Load the new page into this slot
                flatmap_load_from_disk(fm, &fm->buffors[i], pageId);
                return &fm->buffors[i];
            }
        }
    }
}

// Main function: get page from pool (getExisting → loadIfSpace → evict).
// NULL when the map has no pool (flatmap_init failed, e.g. the file could not be created).
static inline FlatMapBuffor* flatmap_get_page(FlatMapBuffered *fm, int32_t pageId) {
    if (fm->buffors == NULL) return NULL;

    FlatMapBuffor *buf = flatmap_get_existing(fm, pageId);
    if (buf != NULL) return buf;

    buf = flatmap_load_if_space(fm, pageId);
    if (buf != NULL) return buf;

    return flatmap_evict(fm, pageId);
}

// ----- public API -----

// Initialize buffered flatMap
//   poolSize   — how many pages to keep in RAM (e.g. 4)
//   totalPages — total logical pages (e.g. 147 for ~100k entries); changing it for an existing file
//                loses its entries — keys are looked up on other pages
//   filePath   — path to the disk file (e.g. "/path/to/flatmap_1.bin")
static inline int flatmap_init(FlatMapBuffered *fm, int32_t poolSize,
                               int32_t totalPages, const char *filePath) {
    if (fm == NULL || poolSize <= 0 || totalPages <= 0) return -1;
    fm->poolSize = poolSize;
    fm->totalPages = totalPages;
    snprintf(fm->filePath, sizeof(fm->filePath), "%s", filePath);
    fm->buffors = (FlatMapBuffor *)calloc(poolSize, sizeof(FlatMapBuffor));
    if (fm->buffors == NULL) return -1;
    for (int i = 0; i < poolSize; i++) {
        flatmap_page_init(&fm->buffors[i]);
    }
    // Create the file if it doesn't exist and give it all totalPages pages
    if (flatmap_extend_file(fm) != 0) {
        free(fm->buffors);
        fm->buffors = NULL;
        return -1;
    }
    return 0;
}

// Insert key-value into the buffered flatMap
static inline int flatmap_insert(FlatMapBuffered *fm, int32_t key, int64_t value) {
    if (fm == NULL || key == EMPTY_KEY) return -1;

    FlatMapBuffor *page = flatmap_get_page(fm, flatmap_page_of(fm, key));
    if (page == NULL) return -1;

    // Check if key already exists (update vs new insert)
    int found = 0;
    search64(page->table, ENTRIES_PER_PAGE, key, &found);

    int result = insert64(page->table, ENTRIES_PER_PAGE, key, value);
    if (result == 0) {
        if (!found) {
            page->entryCount++;
        }
        page->isDirty = 1;
    }
    page->pinCount = 0;
    return result;
}

// Search for a key in the buffered flatMap
static inline int64_t flatmap_search(FlatMapBuffered *fm, int32_t key, int *found) {
    if (fm == NULL || key == EMPTY_KEY) {
        *found = 0;
        return 0;
    }

    FlatMapBuffor *page = flatmap_get_page(fm, flatmap_page_of(fm, key));
    if (page == NULL) {
        *found = 0;
        return 0;
    }

    int64_t value = search64(page->table, ENTRIES_PER_PAGE, key, found);
    page->pinCount = 0;
    return value;
}

// Remove a key from the buffered flatMap. Returns 1 if removed, 0 if not there.
static inline int flatmap_remove(FlatMapBuffered *fm, int32_t key) {
    if (fm == NULL || key == EMPTY_KEY) return 0;

    FlatMapBuffor *page = flatmap_get_page(fm, flatmap_page_of(fm, key));
    if (page == NULL) return 0;

    int removed = remove64(page->table, ENTRIES_PER_PAGE, key);
    if (removed) {
        page->entryCount--;
        page->isDirty = 1;
    }
    page->pinCount = 0;
    return removed;
}

// Flush all dirty pages to disk
static inline void flatmap_flush(FlatMapBuffered *fm) {
    if (fm == NULL || fm->buffors == NULL) return;
    for (int i = 0; i < fm->poolSize; i++) {
        if (fm->buffors[i].isUsed && fm->buffors[i].isDirty) {
            flatmap_save_page(fm, &fm->buffors[i]);
            fm->buffors[i].isDirty = 0;
        }
    }
}

// Free all buffers and flush dirty pages
static inline void flatmap_free(FlatMapBuffered *fm) {
    if (fm == NULL) return;
    flatmap_flush(fm);
    free(fm->buffors);
    fm->buffors = NULL;
    fm->poolSize = 0;
}

// ======================== Buffered FlatMap 64x64 ========================
// Same as the Buffered FlatMap above, but with an int64 key and an int64 value.
// A separate type, so the int32-key map keeps its 12-byte entries.
//
// ENTRIES_PER_PAGE64 = BLOCK_SIZE / sizeof(struct Entry64x64) = 512 — a page is exactly one block
// totalPages = desired capacity / ENTRIES_PER_PAGE64

struct __attribute__((__packed__)) Entry64x64 {
    int64_t key;
    int64_t value;
};

static inline void initialize_table64x64(struct Entry64x64* table, size_t size) {
    for (size_t i = 0; i < size; i++) {
        table[i].key = EMPTY_KEY;
        table[i].value = 0;
    }
}

// Same as insert64, for Entry64x64
static inline int insert64x64(struct Entry64x64* table, size_t size, int64_t key, int64_t value) {
    if (key == EMPTY_KEY) return -1; // Error: attempt to use the sentinel key

    uint64_t hash = splitmix64((uint64_t)key);
    size_t index = hash % size;
    size_t start_index = index;

    while (table[index].key != EMPTY_KEY && table[index].key != key) {
        index = (index + 1) % size;

        if (index == start_index) {
            return -1; // Error: Table is 100% full
        }
    }

    table[index].key = key;
    table[index].value = value;
    return 0; // Success
}

// Same as find_slot64, for Entry64x64
static inline int32_t find_slot64x64(struct Entry64x64* table, size_t size, int64_t key) {
    if (key == EMPTY_KEY) return -1;

    uint64_t hash = splitmix64((uint64_t)key);
    size_t index = hash % size;
    size_t start_index = index;

    while (table[index].key != EMPTY_KEY) {
        if (table[index].key == key) return (int32_t)index;
        index = (index + 1) % size;

        if (index == start_index) {
            break;
        }
    }
    return -1;
}

static inline int64_t search64x64(struct Entry64x64* table, size_t size, int64_t key, int* found) {
    int32_t slot = find_slot64x64(table, size, key);
    if (slot < 0) {
        *found = 0;
        return 0;
    }
    *found = 1;
    return table[slot].value;
}

// Same as remove64, for Entry64x64
static inline int remove64x64(struct Entry64x64* table, size_t size, int64_t key) {
    int32_t slot = find_slot64x64(table, size, key);
    if (slot < 0) return 0;

    size_t hole = (size_t)slot;
    size_t j = hole;
    while (1) {
        j = (j + 1) % size;
        if (table[j].key == EMPTY_KEY || j == (size_t)slot) break;
        size_t k = splitmix64((uint64_t)table[j].key) % size;
        if (flatmap_can_fill_hole(hole, j, k)) {
            table[hole] = table[j];
            hole = j;
        }
    }
    table[hole].key = EMPTY_KEY;
    table[hole].value = 0;
    return 1;
}

#define ENTRIES_PER_PAGE64 (BLOCK_SIZE / (int)sizeof(struct Entry64x64))

// pages are read and written as BLOCK_SIZE bytes straight from/to the table
_Static_assert(ENTRIES_PER_PAGE64 * sizeof(struct Entry64x64) == BLOCK_SIZE, "a FlatMap64 page must be exactly one block");

// Single buffer page in the pool
typedef struct {
    struct Entry64x64 table[ENTRIES_PER_PAGE64];
    int32_t pageId;
    int32_t entryCount;
    int32_t pinCount;
    int8_t isUsed;
    int8_t isDirty;
} FlatMapBuffor64;

// Buffer pool managing pages
typedef struct {
    FlatMapBuffor64 *buffors;   // pool array
    int32_t poolSize;           // how many pages fit in RAM
    int32_t totalPages;         // total logical pages (RAM + disk)
    char filePath[512];         // path to the disk file
} FlatMapBuffered64;

// ----- internal helpers -----

static inline void flatmap64_page_init(FlatMapBuffor64 *buf) {
    initialize_table64x64(buf->table, ENTRIES_PER_PAGE64);
    buf->pageId = -1;
    buf->entryCount = 0;
    buf->pinCount = 0;
    buf->isUsed = 0;
    buf->isDirty = 0;
}

static inline int32_t flatmap64_count_entries(struct Entry64x64 *table) {
    int32_t count = 0;
    for (int i = 0; i < ENTRIES_PER_PAGE64; i++) {
        if (table[i].key != EMPTY_KEY) count++;
    }
    return count;
}

// Page of a key: high bits of the hash, the slot within the page uses the low bits
static inline int32_t flatmap64_page_of(FlatMapBuffered64 *fm, int64_t key) {
    return (int32_t)((splitmix64((uint64_t)key) >> 32) % (uint64_t)fm->totalPages);
}

// Save page to disk
static inline void flatmap64_save_page(FlatMapBuffered64 *fm, FlatMapBuffor64 *buf) {
    FILE *f = fopen(fm->filePath, "r+b");
    if (f == NULL) {
        // file doesn't exist yet — create
        f = fopen(fm->filePath, "w+b");
        if (f == NULL) return;
    }
    fseek(f, (long)buf->pageId * BLOCK_SIZE, SEEK_SET);
    fwrite(buf->table, 1, BLOCK_SIZE, f);
    fclose(f);
}

// Load page from disk into buffer slot
static inline void flatmap64_load_from_disk(FlatMapBuffered64 *fm, FlatMapBuffor64 *buf, int32_t pageId) {
    FILE *f = fopen(fm->filePath, "rb");
    if (f != NULL) {
        fseek(f, (long)pageId * BLOCK_SIZE, SEEK_SET);
        size_t read = fread(buf->table, 1, BLOCK_SIZE, f);
        fclose(f);
        if (read == BLOCK_SIZE) {
            buf->entryCount = flatmap64_count_entries(buf->table);
        } else {
            // Page doesn't exist on disk yet — empty
            initialize_table64x64(buf->table, ENTRIES_PER_PAGE64);
            buf->entryCount = 0;
        }
    } else {
        // File doesn't exist yet — empty page
        initialize_table64x64(buf->table, ENTRIES_PER_PAGE64);
        buf->entryCount = 0;
    }
    buf->pageId = pageId;
    buf->isUsed = 1;
    buf->isDirty = 0;
    buf->pinCount = 1;
}

// Give the file all totalPages pages, missing pages are written as empty ones (see flatmap_extend_file)
static inline int flatmap64_extend_file(FlatMapBuffered64 *fm) {
    FILE *f = fopen(fm->filePath, "r+b");
    if (f == NULL) {
        // file doesn't exist yet — create
        f = fopen(fm->filePath, "w+b");
        if (f == NULL) return -1;
    }
    fseek(f, 0, SEEK_END);
    long pagesOnDisk = ftell(f) / BLOCK_SIZE;
    struct Entry64x64 empty[ENTRIES_PER_PAGE64];
    initialize_table64x64(empty, ENTRIES_PER_PAGE64);
    fseek(f, pagesOnDisk * BLOCK_SIZE, SEEK_SET);
    for (long p = pagesOnDisk; p < fm->totalPages; p++) {
        fwrite(empty, 1, BLOCK_SIZE, f);
    }
    fclose(f);
    return 0;
}

// ----- buffer pool management (same as the int32-key map) -----

// 1. Check if page is already in pool
static inline FlatMapBuffor64* flatmap64_get_existing(FlatMapBuffered64 *fm, int32_t pageId) {
    for (int i = 0; i < fm->poolSize; i++) {
        if (fm->buffors[i].isUsed && fm->buffors[i].pageId == pageId) {
            fm->buffors[i].pinCount = 1;
            return &fm->buffors[i];
        }
    }
    return NULL;
}

// 2. Load into empty pool slot
static inline FlatMapBuffor64* flatmap64_load_if_space(FlatMapBuffered64 *fm, int32_t pageId) {
    for (int i = 0; i < fm->poolSize; i++) {
        if (!fm->buffors[i].isUsed) {
            flatmap64_load_from_disk(fm, &fm->buffors[i], pageId);
            return &fm->buffors[i];
        }
    }
    return NULL;
}

// 3. Evict a page (dirty → save to disk), then load the new one
static inline FlatMapBuffor64* flatmap64_evict(FlatMapBuffered64 *fm, int32_t pageId) {
    while (1) {
        for (int i = 0; i < fm->poolSize; i++) {
            if (fm->buffors[i].isUsed && fm->buffors[i].pinCount == 0) {
                // Write back if dirty
                if (fm->buffors[i].isDirty) {
                    flatmap64_save_page(fm, &fm->buffors[i]);
                }
                // Load the new page into this slot
                flatmap64_load_from_disk(fm, &fm->buffors[i], pageId);
                return &fm->buffors[i];
            }
        }
    }
}

// Main function: get page from pool (getExisting → loadIfSpace → evict).
// The page comes back pinned — set pinCount = 0 when done with it.
// NULL when the map has no pool (flatmap64_init failed, e.g. the file could not be created).
static inline FlatMapBuffor64* flatmap64_get_page(FlatMapBuffered64 *fm, int32_t pageId) {
    if (fm->buffors == NULL) return NULL;

    FlatMapBuffor64 *buf = flatmap64_get_existing(fm, pageId);
    if (buf != NULL) return buf;

    buf = flatmap64_load_if_space(fm, pageId);
    if (buf != NULL) return buf;

    return flatmap64_evict(fm, pageId);
}

// ----- public API -----

// Initialize buffered flatMap64
//   poolSize   — how many pages to keep in RAM (e.g. 4)
//   totalPages — total logical pages (e.g. 196 for ~100k entries); changing it for an existing file
//                loses its entries — keys are looked up on other pages
//   filePath   — path to the disk file (e.g. "/path/to/flatmap64_1.bin")
static inline int flatmap64_init(FlatMapBuffered64 *fm, int32_t poolSize,
                                 int32_t totalPages, const char *filePath) {
    if (fm == NULL || poolSize <= 0 || totalPages <= 0) return -1;
    fm->poolSize = poolSize;
    fm->totalPages = totalPages;
    snprintf(fm->filePath, sizeof(fm->filePath), "%s", filePath);
    fm->buffors = (FlatMapBuffor64 *)calloc(poolSize, sizeof(FlatMapBuffor64));
    if (fm->buffors == NULL) return -1;
    for (int i = 0; i < poolSize; i++) {
        flatmap64_page_init(&fm->buffors[i]);
    }
    // Create the file if it doesn't exist and give it all totalPages pages
    if (flatmap64_extend_file(fm) != 0) {
        free(fm->buffors);
        fm->buffors = NULL;
        return -1;
    }
    return 0;
}

// Insert key-value into the buffered flatMap64
static inline int flatmap64_insert(FlatMapBuffered64 *fm, int64_t key, int64_t value) {
    if (fm == NULL || key == EMPTY_KEY) return -1;

    FlatMapBuffor64 *page = flatmap64_get_page(fm, flatmap64_page_of(fm, key));
    if (page == NULL) return -1;

    // Check if key already exists (update vs new insert)
    int found = 0;
    search64x64(page->table, ENTRIES_PER_PAGE64, key, &found);

    int result = insert64x64(page->table, ENTRIES_PER_PAGE64, key, value);
    if (result == 0) {
        if (!found) {
            page->entryCount++;
        }
        page->isDirty = 1;
    }
    page->pinCount = 0;
    return result;
}

// Search for a key in the buffered flatMap64
static inline int64_t flatmap64_search(FlatMapBuffered64 *fm, int64_t key, int *found) {
    if (fm == NULL || key == EMPTY_KEY) {
        *found = 0;
        return 0;
    }

    FlatMapBuffor64 *page = flatmap64_get_page(fm, flatmap64_page_of(fm, key));
    if (page == NULL) {
        *found = 0;
        return 0;
    }

    int64_t value = search64x64(page->table, ENTRIES_PER_PAGE64, key, found);
    page->pinCount = 0;
    return value;
}

// Remove a key from the buffered flatMap64. Returns 1 if removed, 0 if not there.
static inline int flatmap64_remove(FlatMapBuffered64 *fm, int64_t key) {
    if (fm == NULL || key == EMPTY_KEY) return 0;

    FlatMapBuffor64 *page = flatmap64_get_page(fm, flatmap64_page_of(fm, key));
    if (page == NULL) return 0;

    int removed = remove64x64(page->table, ENTRIES_PER_PAGE64, key);
    if (removed) {
        page->entryCount--;
        page->isDirty = 1;
    }
    page->pinCount = 0;
    return removed;
}

// Flush all dirty pages to disk
static inline void flatmap64_flush(FlatMapBuffered64 *fm) {
    if (fm == NULL || fm->buffors == NULL) return;
    for (int i = 0; i < fm->poolSize; i++) {
        if (fm->buffors[i].isUsed && fm->buffors[i].isDirty) {
            flatmap64_save_page(fm, &fm->buffors[i]);
            fm->buffors[i].isDirty = 0;
        }
    }
}

// Free all buffers and flush dirty pages
static inline void flatmap64_free(FlatMapBuffered64 *fm) {
    if (fm == NULL) return;
    flatmap64_flush(fm);
    free(fm->buffors);
    fm->buffors = NULL;
    fm->poolSize = 0;
}

#endif //QUAKEDB3_0_FLATMAP_H
