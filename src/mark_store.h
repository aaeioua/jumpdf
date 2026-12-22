#pragma once

#include <glib.h>

#include "viewer_mark_manager.h"

/* Keeps each document's Mark Manager between sessions, keyed by URI. */
typedef struct MarkStore MarkStore;

typedef enum {
    MARK_STORE_FOUND,
    MARK_STORE_NOT_FOUND,
    MARK_STORE_FAILED,
} MarkStoreLoadResult;

/*
 * Opens the store at `path`, creating the file and its directory if needed,
 * and migrates older schemas, first backing the file up to <path>.v<N>.bak.
 */
MarkStore *mark_store_open(const char *path, GError **error);
void mark_store_close(MarkStore *store);

/*
 * On FOUND, `*manager` is a new Mark Manager owned by the caller, with every
 * index in range and the current Mark set. A NULL store gives NOT_FOUND.
 *
 * When nothing is stored for `uri`, loads what is stored for `old_uri`
 * instead, unless it is NULL. The first save of `uri` then writes all of it,
 * and `old_uri` keeps its Marks.
 *
 * After FAILED, of either URI, mark_store_save refuses `uri` for the rest of
 * the session so that default Marks never overwrite stored ones.
 */
MarkStoreLoadResult mark_store_load(MarkStore *store, const char *uri,
    const char *old_uri, ViewerMarkManager **manager);

/*
 * Saves `manager` as what is stored for `uri`.
 *
 * Other jumpdf processes may share the store. After this store loaded or
 * saved `uri`, a save writes only what changed since then, so another
 * process's changes to the Group selection, a Group's current and previous
 * Mark, or other Marks stay.
 *
 * Returns FALSE and writes nothing on error, for a NULL store, or for a URI
 * whose load FAILED.
 */
gboolean mark_store_save(MarkStore *store, const char *uri,
    const ViewerMarkManager *manager);
