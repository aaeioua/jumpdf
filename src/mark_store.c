#include "mark_store.h"

#include <errno.h>
#include <glib/gstdio.h>
#include <math.h>
#include <sqlite3.h>
#include <stdlib.h>
#include <string.h>

#define SCHEMA_VERSION 3
#define BUSY_TIMEOUT_MS 5000
#define WAL_RETRY_INTERVAL_MS 10

#define SCHEMA_V2_SQL \
    "CREATE TABLE document (" \
    "    uri TEXT PRIMARY KEY," \
    "    current_group INTEGER NOT NULL," \
    "    previous_group INTEGER NOT NULL" \
    ");" \
    "CREATE TABLE mark_group (" \
    "    uri TEXT NOT NULL," \
    "    group_index INTEGER NOT NULL," \
    "    current_mark INTEGER NOT NULL," \
    "    previous_mark INTEGER NOT NULL," \
    "    PRIMARY KEY (uri, group_index)" \
    ") WITHOUT ROWID;" \
    "CREATE TABLE mark (" \
    "    uri TEXT NOT NULL," \
    "    group_index INTEGER NOT NULL," \
    "    mark_index INTEGER NOT NULL," \
    "    page INTEGER NOT NULL," \
    "    x_offset REAL NOT NULL," \
    "    y_offset REAL NOT NULL," \
    "    scale REAL NOT NULL," \
    "    center_mode INTEGER NOT NULL," \
    "    dark_mode INTEGER NOT NULL," \
    "    PRIMARY KEY (uri, group_index, mark_index)" \
    ") WITHOUT ROWID;"

#define MIGRATION_V2_V3_SQL \
    "ALTER TABLE mark ADD COLUMN slide_mode INTEGER NOT NULL DEFAULT 0;"

#define SET_VERSION_SQL \
    "PRAGMA user_version = " G_STRINGIFY(SCHEMA_VERSION) ";"

static const char *const migrations[SCHEMA_VERSION] = {
    [0] =
        "ALTER TABLE cursor_group"
        "    ADD COLUMN previous_mark INTEGER NOT NULL DEFAULT 0;"
        "ALTER TABLE mark_manager"
        "    ADD COLUMN previous_group INTEGER NOT NULL DEFAULT 0;",
    [1] =
        SCHEMA_V2_SQL
        "INSERT INTO document (uri, current_group, previous_group)"
        "    SELECT uri, current_group, previous_group FROM mark_manager;"
        "INSERT OR IGNORE INTO mark_group"
        "    (uri, group_index, current_mark, previous_mark)"
        "    SELECT link.mark_manager_uri, link.group_index,"
        "           g.current_mark, g.previous_mark"
        "    FROM mark_manager_contains_group AS link"
        "    JOIN cursor_group AS g ON g.id = link.group_id;"
        "INSERT OR IGNORE INTO mark"
        "    (uri, group_index, mark_index, page, x_offset, y_offset, scale,"
        "     center_mode, dark_mode)"
        "    SELECT link.mark_manager_uri, link.group_index, gc.cursor_index,"
        "           c.current_page, c.x_offset, c.y_offset, c.scale,"
        "           c.center_mode, c.dark_mode"
        "    FROM mark_manager_contains_group AS link"
        "    JOIN group_contains_cursor AS gc ON gc.group_id = link.group_id"
        "    JOIN cursor AS c ON c.id = gc.cursor_id;"
        "DROP TABLE group_contains_cursor;"
        "DROP TABLE mark_manager_contains_group;"
        "DROP TABLE cursor;"
        "DROP TABLE cursor_group;"
        "DROP TABLE mark_manager;",
    [2] = MIGRATION_V2_V3_SQL,
};

typedef enum {
    STMT_LOAD_DOCUMENT,
    STMT_LOAD_GROUPS,
    STMT_LOAD_MARKS,
    STMT_DELETE_MARKS,
    STMT_DELETE_GROUPS,
    STMT_DELETE_MARK,
    STMT_DELETE_GROUP,
    STMT_SAVE_DOCUMENT,
    STMT_ADD_DOCUMENT_IF_MISSING,
    STMT_SAVE_GROUP,
    STMT_SAVE_MARK,
    STMT_ADD_MARK_IF_MISSING,
    N_STATEMENTS
} StatementId;

#define LOADS_AS(index_column, value) \
    "CAST(" index_column " AS INTEGER) = " value

static const char *const statement_sql[N_STATEMENTS] = {
    [STMT_LOAD_DOCUMENT] =
        "SELECT current_group, previous_group FROM document WHERE uri = ?1;",
    [STMT_LOAD_GROUPS] =
        "SELECT group_index, current_mark, previous_mark"
        "    FROM mark_group WHERE uri = ?1;",
    [STMT_LOAD_MARKS] =
        "SELECT group_index, mark_index, page, x_offset, y_offset, scale,"
        "       center_mode, dark_mode, slide_mode"
        "    FROM mark WHERE uri = ?1;",
    [STMT_DELETE_MARKS] = "DELETE FROM mark WHERE uri = ?1;",
    [STMT_DELETE_GROUPS] = "DELETE FROM mark_group WHERE uri = ?1;",
    [STMT_DELETE_MARK] =
        "DELETE FROM mark WHERE uri = ?1"
        "    AND " LOADS_AS("group_index", "?2")
        "    AND " LOADS_AS("mark_index", "?3") ";",
    [STMT_DELETE_GROUP] =
        "DELETE FROM mark_group WHERE uri = ?1"
        "    AND " LOADS_AS("group_index", "?2") ";",
    [STMT_SAVE_DOCUMENT] =
        "INSERT OR REPLACE INTO document (uri, current_group, previous_group)"
        "    VALUES (?1, ?2, ?3);",
    [STMT_ADD_DOCUMENT_IF_MISSING] =
        "INSERT OR IGNORE INTO document (uri, current_group, previous_group)"
        "    VALUES (?1, ?2, ?3);",
    [STMT_SAVE_GROUP] =
        "INSERT INTO mark_group (uri, group_index, current_mark, previous_mark)"
        "    VALUES (?1, ?2, ?3, ?4);",
    [STMT_SAVE_MARK] =
        "INSERT INTO mark (uri, group_index, mark_index, page, x_offset,"
        "                  y_offset, scale, center_mode, dark_mode,"
        "                  slide_mode)"
        "    VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10);",
    [STMT_ADD_MARK_IF_MISSING] =
        "INSERT OR IGNORE INTO mark (uri, group_index, mark_index, page,"
        "                            x_offset, y_offset, scale, center_mode,"
        "                            dark_mode, slide_mode)"
        "    VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, ?10);",
};

typedef enum {
    NO_MARK,
    MARK_WITHOUT_ROW,
    MARK_WITH_ROW,
} SeenMarkRow;

typedef struct {
    SeenMarkRow row;
    ViewerCursor mark;
} SeenMark;

typedef struct {
    unsigned int current_mark;
    unsigned int previous_mark;
    SeenMark marks[NUM_MARKS];
} SeenGroup;

typedef struct {
    gboolean has_row;
    unsigned int current_group;
    unsigned int previous_group;
    SeenGroup groups[NUM_GROUPS];
} SeenDocument;

struct MarkStore {
    sqlite3 *db;
    sqlite3_stmt *statements[N_STATEMENTS];
    GHashTable *unsaveable_uris;
    GHashTable *seen_documents;
};

static GQuark mark_store_error_quark(void);
static gboolean is_in_memory(const char *path);
static gboolean ensure_parent_directory(const char *path, GError **error);
static gboolean migrate(sqlite3 *db, const char *path, GError **error);
static gboolean migrate_locked(sqlite3 *db, const char *path, GError **error);
static gboolean read_supported_version(sqlite3 *db, int *version,
    GError **error);
static gboolean back_up(const char *path, int version, GError **error);
static void remove_partial_backup(const char *partial_path);
static gboolean vacuum_into(const char *path, const char *copy_path,
    GError **error);
static gboolean rename_file(const char *from, const char *to, GError **error);
static gboolean switch_to_wal(sqlite3 *db, GError **error);
static gboolean prepare_statements(MarkStore *store, GError **error);
static gboolean query_int(sqlite3 *db, const char *sql, const char *arg,
    int *result, GError **error);
static gboolean exec(sqlite3 *db, const char *sql, GError **error);
static void set_sqlite_error(GError **error, sqlite3 *db, const char *what);

static MarkStoreLoadResult load_locked(MarkStore *store, const char *uri,
    ViewerMarkManager **manager, GError **error);
static gboolean load_groups(MarkStore *store, const char *uri,
    ViewerMarkGroup *groups[NUM_GROUPS], GError **error);
static gboolean load_marks(MarkStore *store, const char *uri,
    ViewerMarkGroup *groups[NUM_GROUPS], GError **error);
static gboolean save_locked(MarkStore *store, const char *uri,
    const ViewerMarkManager *manager, GError **error);
static gboolean save_changes_locked(MarkStore *store, const char *uri,
    const SeenDocument *seen, const SeenDocument *now, GError **error);
static gboolean save_group(MarkStore *store, const char *uri,
    unsigned int group_i, const ViewerMarkGroup *group, GError **error);
static gboolean save_group_row(MarkStore *store, const char *uri,
    unsigned int group_i, unsigned int current_mark,
    unsigned int previous_mark, GError **error);
static gboolean save_mark(MarkStore *store, StatementId id, const char *uri,
    unsigned int group_i, unsigned int mark_i, const ViewerCursor *mark,
    GError **error);
static gboolean delete_group_row(MarkStore *store, const char *uri,
    unsigned int group_i, GError **error);
static gboolean delete_mark_row(MarkStore *store, const char *uri,
    unsigned int group_i, unsigned int mark_i, GError **error);

static SeenDocument *seen_with_rows(const ViewerMarkManager *manager);
static void add_marks_without_rows(SeenDocument *seen,
    const ViewerMarkManager *manager);
static gboolean same_mark(const SeenMark *a, const SeenMark *b);

static sqlite3_stmt *statement(MarkStore *store, StatementId id,
    const char *uri);
static gboolean finish(MarkStore *store, sqlite3_stmt *stmt, int step_result,
    GError **error);
static gboolean run(MarkStore *store, sqlite3_stmt *stmt, GError **error);
static gboolean index_column(sqlite3_stmt *stmt, int column,
    unsigned int count, unsigned int *index);
static unsigned int clamped_index_column(sqlite3_stmt *stmt, int column,
    unsigned int count);
static double finite_or(double value, double fallback);

MarkStore *mark_store_open(const char *path, GError **error)
{
    g_return_val_if_fail(path != NULL, NULL);

    if (!is_in_memory(path) && !ensure_parent_directory(path, error)) {
        return NULL;
    }

    MarkStore *store = g_new0(MarkStore, 1);
    store->unsaveable_uris = g_hash_table_new_full(g_str_hash, g_str_equal,
        g_free, NULL);
    store->seen_documents = g_hash_table_new_full(g_str_hash, g_str_equal,
        g_free,
        g_free);

    if (sqlite3_open_v2(path, &store->db,
            SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, NULL) != SQLITE_OK) {
        set_sqlite_error(error, store->db, "Could not open the Mark store");
        mark_store_close(store);
        return NULL;
    }
    sqlite3_busy_timeout(store->db, BUSY_TIMEOUT_MS);

    if (!migrate(store->db, path, error) ||
        !switch_to_wal(store->db, error) ||
        !exec(store->db, "PRAGMA synchronous = NORMAL;", error) ||
        !prepare_statements(store, error)) {
        g_prefix_error(error, "%s: ", path);
        mark_store_close(store);
        return NULL;
    }

    return store;
}

void mark_store_close(MarkStore *store)
{
    if (store == NULL) {
        return;
    }

    for (int i = 0; i < N_STATEMENTS; i++) {
        sqlite3_finalize(store->statements[i]);
    }

    if (sqlite3_close(store->db) != SQLITE_OK) {
        g_printerr("Could not close the Mark store: %s\n",
            sqlite3_errmsg(store->db));
    }

    g_hash_table_destroy(store->unsaveable_uris);
    g_hash_table_destroy(store->seen_documents);
    g_free(store);
}

MarkStoreLoadResult mark_store_load(MarkStore *store, const char *uri,
    const char *old_uri, ViewerMarkManager **manager)
{
    g_return_val_if_fail(uri != NULL && manager != NULL, MARK_STORE_FAILED);

    *manager = NULL;
    if (store == NULL) {
        return MARK_STORE_NOT_FOUND;
    }

    GError *error = NULL;
    MarkStoreLoadResult result = MARK_STORE_FAILED;
    gboolean from_old_uri = FALSE;

    if (exec(store->db, "BEGIN;", &error)) {
        result = load_locked(store, uri, manager, &error);
        if (result == MARK_STORE_NOT_FOUND && old_uri != NULL) {
            result = load_locked(store, old_uri, manager, &error);
            from_old_uri = TRUE;
        }
        sqlite3_exec(store->db, "COMMIT;", NULL, NULL, NULL);
    }

    if (result == MARK_STORE_FAILED) {
        g_printerr("Could not load the Marks of %s: %s. "
                   "They will not be saved this session.\n",
            uri, error != NULL ? error->message : "unknown error");
        g_clear_error(&error);
        g_hash_table_add(store->unsaveable_uris, g_strdup(uri));
        return result;
    }

    if (result == MARK_STORE_NOT_FOUND) {
        ViewerMarkManager *defaults = viewer_mark_manager_new_default();
        SeenDocument *seen = g_new0(SeenDocument, 1);

        add_marks_without_rows(seen, defaults);
        g_hash_table_replace(store->seen_documents, g_strdup(uri), seen);
        viewer_mark_manager_destroy(defaults);
        return result;
    }

    SeenDocument *seen = seen_with_rows(*manager);

    viewer_mark_manager_ensure_current_mark(*manager);
    add_marks_without_rows(seen, *manager);

    if (from_old_uri) {
        g_free(seen);
        g_hash_table_remove(store->seen_documents, uri);
    } else {
        g_hash_table_replace(store->seen_documents, g_strdup(uri), seen);
    }

    return result;
}

gboolean mark_store_save(MarkStore *store, const char *uri,
    const ViewerMarkManager *manager)
{
    g_return_val_if_fail(uri != NULL && manager != NULL, FALSE);

    if (store == NULL || g_hash_table_contains(store->unsaveable_uris, uri)) {
        return FALSE;
    }

    const SeenDocument *seen = g_hash_table_lookup(store->seen_documents, uri);
    SeenDocument *now = seen_with_rows(manager);
    GError *error = NULL;
    gboolean saved = exec(store->db, "BEGIN IMMEDIATE;", &error);
    if (saved) {
        saved = (seen != NULL
                ? save_changes_locked(store, uri, seen, now, &error)
                : save_locked(store, uri, manager, &error)) &&
            exec(store->db, "COMMIT;", &error);
        if (!saved) {
            sqlite3_exec(store->db, "ROLLBACK;", NULL, NULL, NULL);
        }
    }

    if (saved) {
        g_hash_table_replace(store->seen_documents, g_strdup(uri), now);
    } else {
        g_printerr("Could not save the Marks of %s: %s\n", uri,
            error != NULL ? error->message : "unknown error");
        g_clear_error(&error);
        g_free(now);
    }

    return saved;
}

static GQuark mark_store_error_quark(void)
{
    return g_quark_from_static_string("mark-store-error-quark");
}

static gboolean is_in_memory(const char *path)
{
    return path[0] == '\0' || strcmp(path, ":memory:") == 0;
}

static gboolean ensure_parent_directory(const char *path, GError **error)
{
    gchar *dir = g_path_get_dirname(path);
    gboolean created = g_mkdir_with_parents(dir, 0700) == 0;

    if (!created) {
        int saved_errno = errno;
        g_set_error(error, G_FILE_ERROR, g_file_error_from_errno(saved_errno),
            "Could not create %s: %s", dir, g_strerror(saved_errno));
    }

    g_free(dir);
    return created;
}

static gboolean migrate(sqlite3 *db, const char *path, GError **error)
{
    int version;

    if (!read_supported_version(db, &version, error)) {
        return FALSE;
    }

    if (version == SCHEMA_VERSION) {
        return TRUE;
    }

    gboolean migrated = exec(db, "BEGIN IMMEDIATE;", error);
    if (migrated) {
        migrated = migrate_locked(db, path, error) &&
            exec(db, "COMMIT;", error);
        if (!migrated) {
            sqlite3_exec(db, "ROLLBACK;", NULL, NULL, NULL);
        }
    }

    if (!migrated) {
        g_prefix_error(error, "Could not migrate from schema version %d: ",
            version);
    }

    return migrated;
}

static gboolean migrate_locked(sqlite3 *db, const char *path, GError **error)
{
    int version;
    int has_v0_tables;

    if (!read_supported_version(db, &version, error)) {
        return FALSE;
    }

    if (version == SCHEMA_VERSION) {
        return TRUE;
    }

    if (version == 0) {
        if (!query_int(db,
                "SELECT count(*) FROM sqlite_master"
                "    WHERE type = 'table' AND name = ?1;",
                "mark_manager", &has_v0_tables, error)) {
            return FALSE;
        }

        if (!has_v0_tables) {
            return exec(db, SCHEMA_V2_SQL MIGRATION_V2_V3_SQL SET_VERSION_SQL,
                error);
        }
    }

    if (!back_up(path, version, error)) {
        return FALSE;
    }

    for (int from = version; from < SCHEMA_VERSION; from++) {
        if (!exec(db, migrations[from], error)) {
            return FALSE;
        }
    }

    return exec(db, SET_VERSION_SQL, error);
}

static gboolean read_supported_version(sqlite3 *db, int *version,
    GError **error)
{
    if (!query_int(db, "PRAGMA user_version;", NULL, version, error)) {
        return FALSE;
    }

    if (*version < 0) {
        g_set_error(error, mark_store_error_quark(), 0,
            "not written by jumpdf (schema version %d)", *version);
        return FALSE;
    }

    if (*version > SCHEMA_VERSION) {
        g_set_error(error, mark_store_error_quark(), 0,
            "written by a newer jumpdf (schema version %d, expected at most %d)",
            *version, SCHEMA_VERSION);
        return FALSE;
    }

    return TRUE;
}

static gboolean back_up(const char *path, int version, GError **error)
{
    if (is_in_memory(path)) {
        return TRUE;
    }

    gchar *backup_path = g_strdup_printf("%s.v%d.bak", path, version);
    gboolean backed_up = g_file_test(backup_path, G_FILE_TEST_EXISTS);

    if (!backed_up) {
        gchar *partial_path = g_strconcat(backup_path, ".tmp", NULL);

        remove_partial_backup(partial_path);
        backed_up = vacuum_into(path, partial_path, error) &&
            rename_file(partial_path, backup_path, error);
        if (!backed_up) {
            remove_partial_backup(partial_path);
            g_prefix_error(error, "Could not back up to %s: ", backup_path);
        }

        g_free(partial_path);
    }

    g_free(backup_path);
    return backed_up;
}

static void remove_partial_backup(const char *partial_path)
{
    gchar *journal_path = g_strconcat(partial_path, "-journal", NULL);

    g_remove(partial_path);
    g_remove(journal_path);
    g_free(journal_path);
}

static gboolean vacuum_into(const char *path, const char *copy_path,
    GError **error)
{
    sqlite3 *db;
    gboolean copied = FALSE;

    if (sqlite3_open_v2(path, &db, SQLITE_OPEN_READONLY, NULL) != SQLITE_OK) {
        set_sqlite_error(error, db, "Could not open the Mark store");
    } else {
        sqlite3_busy_timeout(db, BUSY_TIMEOUT_MS);
        char *sql = sqlite3_mprintf("PRAGMA synchronous = FULL;"
                                    "VACUUM INTO %Q;", copy_path);
        copied = exec(db, sql, error);
        sqlite3_free(sql);
    }

    sqlite3_close(db);
    return copied;
}

static gboolean rename_file(const char *from, const char *to, GError **error)
{
    if (g_rename(from, to) == 0) {
        return TRUE;
    }

    int saved_errno = errno;
    g_set_error(error, G_FILE_ERROR, g_file_error_from_errno(saved_errno),
        "Could not rename %s: %s", from, g_strerror(saved_errno));
    return FALSE;
}

/*
 * SQLite can report the store busy here without waiting for its busy timeout,
 * so this does all the waiting itself, for as long as that timeout.
 */
static gboolean switch_to_wal(sqlite3 *db, GError **error)
{
    const gint64 deadline = g_get_monotonic_time() +
        BUSY_TIMEOUT_MS * G_TIME_SPAN_MILLISECOND;
    int rc;

    sqlite3_busy_timeout(db, 0);
    while ((rc = sqlite3_exec(db, "PRAGMA journal_mode = WAL;", NULL, NULL,
                NULL)) == SQLITE_BUSY && g_get_monotonic_time() < deadline) {
        g_usleep(WAL_RETRY_INTERVAL_MS * G_TIME_SPAN_MILLISECOND);
    }

    if (rc != SQLITE_OK) {
        set_sqlite_error(error, db, "Could not switch to WAL mode");
    }
    sqlite3_busy_timeout(db, BUSY_TIMEOUT_MS);

    return rc == SQLITE_OK;
}

static gboolean prepare_statements(MarkStore *store, GError **error)
{
    for (int i = 0; i < N_STATEMENTS; i++) {
        if (sqlite3_prepare_v3(store->db, statement_sql[i], -1,
                SQLITE_PREPARE_PERSISTENT, &store->statements[i],
                NULL) != SQLITE_OK) {
            set_sqlite_error(error, store->db, "Could not prepare a query");
            return FALSE;
        }
    }

    return TRUE;
}

static gboolean query_int(sqlite3 *db, const char *sql, const char *arg,
    int *result, GError **error)
{
    sqlite3_stmt *stmt;

    if (sqlite3_prepare_v2(db, sql, -1, &stmt, NULL) != SQLITE_OK) {
        set_sqlite_error(error, db, sql);
        return FALSE;
    }

    if (arg != NULL) {
        sqlite3_bind_text(stmt, 1, arg, -1, SQLITE_STATIC);
    }

    gboolean has_row = sqlite3_step(stmt) == SQLITE_ROW;
    if (has_row) {
        *result = sqlite3_column_int(stmt, 0);
    } else {
        set_sqlite_error(error, db, sql);
    }

    sqlite3_finalize(stmt);
    return has_row;
}

static gboolean exec(sqlite3 *db, const char *sql, GError **error)
{
    char *message = NULL;

    if (sqlite3_exec(db, sql, NULL, NULL, &message) != SQLITE_OK) {
        g_set_error(error, mark_store_error_quark(), 0, "%s",
            message != NULL ? message : sqlite3_errmsg(db));
        sqlite3_free(message);
        return FALSE;
    }

    return TRUE;
}

static void set_sqlite_error(GError **error, sqlite3 *db, const char *what)
{
    g_set_error(error, mark_store_error_quark(), 0, "%s: %s", what,
        db != NULL ? sqlite3_errmsg(db) : "out of memory");
}

static MarkStoreLoadResult load_locked(MarkStore *store, const char *uri,
    ViewerMarkManager **manager, GError **error)
{
    sqlite3_stmt *stmt = statement(store, STMT_LOAD_DOCUMENT, uri);
    int rc = sqlite3_step(stmt);

    if (rc == SQLITE_DONE) {
        finish(store, stmt, rc, error);
        return MARK_STORE_NOT_FOUND;
    }
    if (rc != SQLITE_ROW) {
        finish(store, stmt, rc, error);
        return MARK_STORE_FAILED;
    }

    const unsigned int current_group = clamped_index_column(stmt, 0,
        NUM_GROUPS);
    const unsigned int previous_group = clamped_index_column(stmt, 1,
        NUM_GROUPS);
    finish(store, stmt, SQLITE_DONE, NULL);

    ViewerCursor *empty_marks[NUM_MARKS] = {0};
    ViewerMarkGroup *groups[NUM_GROUPS];
    for (unsigned int i = 0; i < NUM_GROUPS; i++) {
        groups[i] = viewer_mark_group_new(empty_marks, 0, 0);
    }

    if (!load_groups(store, uri, groups, error) ||
        !load_marks(store, uri, groups, error)) {
        for (unsigned int i = 0; i < NUM_GROUPS; i++) {
            viewer_mark_group_destroy(groups[i]);
            free(groups[i]);
        }
        return MARK_STORE_FAILED;
    }

    *manager = viewer_mark_manager_new(groups, current_group, previous_group);

    return MARK_STORE_FOUND;
}

static gboolean load_groups(MarkStore *store, const char *uri,
    ViewerMarkGroup *groups[NUM_GROUPS], GError **error)
{
    sqlite3_stmt *stmt = statement(store, STMT_LOAD_GROUPS, uri);
    int rc;

    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        unsigned int group_i;
        if (!index_column(stmt, 0, NUM_GROUPS, &group_i)) {
            continue;
        }

        groups[group_i]->current_mark = clamped_index_column(stmt, 1,
            NUM_MARKS);
        groups[group_i]->previous_mark = clamped_index_column(stmt, 2,
            NUM_MARKS);
    }

    return finish(store, stmt, rc, error);
}

static gboolean load_marks(MarkStore *store, const char *uri,
    ViewerMarkGroup *groups[NUM_GROUPS], GError **error)
{
    sqlite3_stmt *stmt = statement(store, STMT_LOAD_MARKS, uri);
    int rc;

    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        unsigned int group_i, mark_i;
        if (!index_column(stmt, 0, NUM_GROUPS, &group_i) ||
            !index_column(stmt, 1, NUM_MARKS, &mark_i) ||
            groups[group_i]->marks[mark_i] != NULL) {
            continue;
        }

        const double scale = sqlite3_column_double(stmt, 5);
        groups[group_i]->marks[mark_i] = viewer_cursor_new(
            MAX(0, sqlite3_column_int(stmt, 2)),
            finite_or(sqlite3_column_double(stmt, 3), 0.0),
            finite_or(sqlite3_column_double(stmt, 4), 0.0),
            isfinite(scale) && scale > 0.0 ? scale : 1.0,
            sqlite3_column_int(stmt, 6) != 0,
            sqlite3_column_int(stmt, 7) != 0,
            sqlite3_column_int(stmt, 8) != 0);
    }

    return finish(store, stmt, rc, error);
}

static gboolean save_locked(MarkStore *store, const char *uri,
    const ViewerMarkManager *manager, GError **error)
{
    if (!run(store, statement(store, STMT_DELETE_MARKS, uri), error) ||
        !run(store, statement(store, STMT_DELETE_GROUPS, uri), error)) {
        return FALSE;
    }

    sqlite3_stmt *stmt = statement(store, STMT_SAVE_DOCUMENT, uri);
    sqlite3_bind_int64(stmt, 2, manager->current_group);
    sqlite3_bind_int64(stmt, 3, manager->previous_group);
    if (!run(store, stmt, error)) {
        return FALSE;
    }

    for (unsigned int i = 0; i < NUM_GROUPS; i++) {
        if (manager->groups[i] != NULL &&
            !save_group(store, uri, i, manager->groups[i], error)) {
            return FALSE;
        }
    }

    return TRUE;
}

static gboolean save_changes_locked(MarkStore *store, const char *uri,
    const SeenDocument *seen, const SeenDocument *now, GError **error)
{
    const gboolean selection_changed =
        now->current_group != seen->current_group ||
        now->previous_group != seen->previous_group;

    if (selection_changed || !seen->has_row) {
        sqlite3_stmt *stmt = statement(store, selection_changed
            ? STMT_SAVE_DOCUMENT : STMT_ADD_DOCUMENT_IF_MISSING, uri);
        sqlite3_bind_int64(stmt, 2, now->current_group);
        sqlite3_bind_int64(stmt, 3, now->previous_group);
        if (!run(store, stmt, error)) {
            return FALSE;
        }
    }

    for (unsigned int g = 0; g < NUM_GROUPS; g++) {
        const SeenGroup *was = &seen->groups[g];
        const SeenGroup *is = &now->groups[g];

        if ((is->current_mark != was->current_mark ||
                is->previous_mark != was->previous_mark) &&
            (!delete_group_row(store, uri, g, error) ||
                !save_group_row(store, uri, g, is->current_mark,
                    is->previous_mark, error))) {
            return FALSE;
        }

        for (unsigned int m = 0; m < NUM_MARKS; m++) {
            const SeenMark *was_mark = &was->marks[m];
            const SeenMark *is_mark = &is->marks[m];
            gboolean written = TRUE;

            if (is_mark->row == NO_MARK) {
                if (was_mark->row != NO_MARK) {
                    written = delete_mark_row(store, uri, g, m, error);
                }
            } else if (!same_mark(is_mark, was_mark)) {
                written = delete_mark_row(store, uri, g, m, error) &&
                    save_mark(store, STMT_SAVE_MARK, uri, g, m,
                        &is_mark->mark, error);
            } else if (was_mark->row == MARK_WITHOUT_ROW) {
                written = save_mark(store, STMT_ADD_MARK_IF_MISSING, uri, g,
                    m, &is_mark->mark, error);
            }

            if (!written) {
                return FALSE;
            }
        }
    }

    return TRUE;
}

static gboolean save_group(MarkStore *store, const char *uri,
    unsigned int group_i, const ViewerMarkGroup *group, GError **error)
{
    if (!save_group_row(store, uri, group_i, group->current_mark,
            group->previous_mark, error)) {
        return FALSE;
    }

    for (unsigned int i = 0; i < NUM_MARKS; i++) {
        if (group->marks[i] != NULL &&
            !save_mark(store, STMT_SAVE_MARK, uri, group_i, i,
                group->marks[i], error)) {
            return FALSE;
        }
    }

    return TRUE;
}

static gboolean save_group_row(MarkStore *store, const char *uri,
    unsigned int group_i, unsigned int current_mark,
    unsigned int previous_mark, GError **error)
{
    sqlite3_stmt *stmt = statement(store, STMT_SAVE_GROUP, uri);
    sqlite3_bind_int64(stmt, 2, group_i);
    sqlite3_bind_int64(stmt, 3, current_mark);
    sqlite3_bind_int64(stmt, 4, previous_mark);
    return run(store, stmt, error);
}

static gboolean save_mark(MarkStore *store, StatementId id, const char *uri,
    unsigned int group_i, unsigned int mark_i, const ViewerCursor *mark,
    GError **error)
{
    sqlite3_stmt *stmt = statement(store, id, uri);
    sqlite3_bind_int64(stmt, 2, group_i);
    sqlite3_bind_int64(stmt, 3, mark_i);
    sqlite3_bind_int64(stmt, 4, mark->current_page);
    sqlite3_bind_double(stmt, 5, mark->x_offset);
    sqlite3_bind_double(stmt, 6, mark->y_offset);
    sqlite3_bind_double(stmt, 7, mark->scale);
    sqlite3_bind_int(stmt, 8, mark->center_mode);
    sqlite3_bind_int(stmt, 9, mark->dark_mode);
    sqlite3_bind_int(stmt, 10, mark->slide_mode);
    return run(store, stmt, error);
}

static gboolean delete_group_row(MarkStore *store, const char *uri,
    unsigned int group_i, GError **error)
{
    sqlite3_stmt *stmt = statement(store, STMT_DELETE_GROUP, uri);
    sqlite3_bind_int64(stmt, 2, group_i);
    return run(store, stmt, error);
}

static gboolean delete_mark_row(MarkStore *store, const char *uri,
    unsigned int group_i, unsigned int mark_i, GError **error)
{
    sqlite3_stmt *stmt = statement(store, STMT_DELETE_MARK, uri);
    sqlite3_bind_int64(stmt, 2, group_i);
    sqlite3_bind_int64(stmt, 3, mark_i);
    return run(store, stmt, error);
}

static SeenDocument *seen_with_rows(const ViewerMarkManager *manager)
{
    SeenDocument *seen = g_new0(SeenDocument, 1);

    seen->has_row = TRUE;
    seen->current_group = manager->current_group;
    seen->previous_group = manager->previous_group;

    for (unsigned int g = 0; g < NUM_GROUPS; g++) {
        const ViewerMarkGroup *group = manager->groups[g];

        seen->groups[g].current_mark = group->current_mark;
        seen->groups[g].previous_mark = group->previous_mark;
        for (unsigned int m = 0; m < NUM_MARKS; m++) {
            if (group->marks[m] != NULL) {
                seen->groups[g].marks[m] =
                    (SeenMark){MARK_WITH_ROW, *group->marks[m]};
            }
        }
    }

    return seen;
}

static void add_marks_without_rows(SeenDocument *seen,
    const ViewerMarkManager *manager)
{
    for (unsigned int g = 0; g < NUM_GROUPS; g++) {
        for (unsigned int m = 0; m < NUM_MARKS; m++) {
            SeenMark *slot = &seen->groups[g].marks[m];
            const ViewerCursor *mark = manager->groups[g]->marks[m];

            if (slot->row == NO_MARK && mark != NULL) {
                *slot = (SeenMark){MARK_WITHOUT_ROW, *mark};
            }
        }
    }
}

static gboolean same_mark(const SeenMark *a, const SeenMark *b)
{
    if (a->row == NO_MARK || b->row == NO_MARK) {
        return a->row == b->row;
    }

    return a->mark.current_page == b->mark.current_page &&
        a->mark.x_offset == b->mark.x_offset &&
        a->mark.y_offset == b->mark.y_offset &&
        a->mark.scale == b->mark.scale &&
        a->mark.center_mode == b->mark.center_mode &&
        a->mark.dark_mode == b->mark.dark_mode &&
        a->mark.slide_mode == b->mark.slide_mode;
}

static sqlite3_stmt *statement(MarkStore *store, StatementId id,
    const char *uri)
{
    sqlite3_stmt *stmt = store->statements[id];
    sqlite3_bind_text(stmt, 1, uri, -1, SQLITE_STATIC);
    return stmt;
}

static gboolean finish(MarkStore *store, sqlite3_stmt *stmt, int step_result,
    GError **error)
{
    const gboolean done = step_result == SQLITE_DONE;
    if (!done) {
        set_sqlite_error(error, store->db, sqlite3_sql(stmt));
    }

    sqlite3_reset(stmt);
    sqlite3_clear_bindings(stmt);

    return done;
}

static gboolean run(MarkStore *store, sqlite3_stmt *stmt, GError **error)
{
    return finish(store, stmt, sqlite3_step(stmt), error);
}

static gboolean index_column(sqlite3_stmt *stmt, int column,
    unsigned int count, unsigned int *index)
{
    const sqlite3_int64 value = sqlite3_column_int64(stmt, column);
    if (value < 0 || value >= (sqlite3_int64)count) {
        return FALSE;
    }

    *index = (unsigned int)value;
    return TRUE;
}

static unsigned int clamped_index_column(sqlite3_stmt *stmt, int column,
    unsigned int count)
{
    const sqlite3_int64 value = sqlite3_column_int64(stmt, column);
    return (unsigned int)CLAMP(value, 0, (sqlite3_int64)count - 1);
}

static double finite_or(double value, double fallback)
{
    return isfinite(value) ? value : fallback;
}
