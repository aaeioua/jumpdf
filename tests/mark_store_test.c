#include <glib.h>
#include <glib/gstdio.h>
#include <sqlite3.h>
#include <stdlib.h>
#include <string.h>

#include "mark_store.h"

#define BUSY_TIMEOUT_MS 5000

typedef struct {
    gchar *dir;
    gchar *path;
} TestDir;

static void test_dir_set_up(TestDir *t, gconstpointer data)
{
    (void)data;
    GError *error = NULL;

    t->dir = g_dir_make_tmp("jumpdf-mark-store-XXXXXX", &error);
    g_assert_no_error(error);
    t->path = g_build_filename(t->dir, "marks.db", NULL);
}

static void remove_tree(const gchar *path)
{
    if (g_file_test(path, G_FILE_TEST_IS_DIR) &&
        !g_file_test(path, G_FILE_TEST_IS_SYMLINK)) {
        GDir *dir = g_dir_open(path, 0, NULL);
        const gchar *name;

        while (dir != NULL && (name = g_dir_read_name(dir)) != NULL) {
            gchar *child = g_build_filename(path, name, NULL);
            remove_tree(child);
            g_free(child);
        }
        if (dir != NULL) {
            g_dir_close(dir);
        }
    }

    g_assert_cmpint(g_remove(path), ==, 0);
}

static void test_dir_tear_down(TestDir *t, gconstpointer data)
{
    (void)data;

    remove_tree(t->dir);
    g_free(t->path);
    g_free(t->dir);
}

static sqlite3 *raw_open(const gchar *path)
{
    sqlite3 *db = NULL;

    g_assert_cmpint(sqlite3_open_v2(path, &db, SQLITE_OPEN_READWRITE |
        SQLITE_OPEN_CREATE, NULL), ==, SQLITE_OK);
    sqlite3_busy_timeout(db, BUSY_TIMEOUT_MS);

    return db;
}

static void raw_close(sqlite3 *db)
{
    g_assert_cmpint(sqlite3_close(db), ==, SQLITE_OK);
}

static void raw_exec(sqlite3 *db, const gchar *sql)
{
    char *message = NULL;

    if (sqlite3_exec(db, sql, NULL, NULL, &message) != SQLITE_OK) {
        g_error("%s\n%s", message, sql);
    }
}

/* Runs a one-row query and returns its first column as an integer */
static gint64 raw_int(sqlite3 *db, const gchar *sql)
{
    sqlite3_stmt *stmt = NULL;

    g_assert_cmpint(sqlite3_prepare_v2(db, sql, -1, &stmt, NULL), ==,
        SQLITE_OK);
    g_assert_cmpint(sqlite3_step(stmt), ==, SQLITE_ROW);
    const gint64 value = sqlite3_column_int64(stmt, 0);
    sqlite3_finalize(stmt);

    return value;
}

/* Runs a one-row query and returns its first column as text, or NULL */
static gchar *raw_text(sqlite3 *db, const gchar *sql)
{
    sqlite3_stmt *stmt = NULL;

    g_assert_cmpint(sqlite3_prepare_v2(db, sql, -1, &stmt, NULL), ==,
        SQLITE_OK);
    g_assert_cmpint(sqlite3_step(stmt), ==, SQLITE_ROW);
    gchar *value = g_strdup((const char *)sqlite3_column_text(stmt, 0));
    sqlite3_finalize(stmt);

    return value;
}

static gint64 user_version(const gchar *path)
{
    sqlite3 *db = raw_open(path);
    const gint64 version = raw_int(db, "PRAGMA user_version;");
    raw_close(db);

    return version;
}

/* The names in `dir` that end in `suffix`, sorted and joined by spaces */
static gchar *files_ending_in(const gchar *dir, const gchar *suffix)
{
    GDir *d = g_dir_open(dir, 0, NULL);
    GPtrArray *names = g_ptr_array_new_with_free_func(g_free);
    const gchar *name;

    g_assert_nonnull(d);
    while ((name = g_dir_read_name(d)) != NULL) {
        if (g_str_has_suffix(name, suffix)) {
            g_ptr_array_add(names, g_strdup(name));
        }
    }
    g_dir_close(d);

    g_ptr_array_sort_values(names, (GCompareFunc)g_strcmp0);
    g_ptr_array_add(names, NULL);
    gchar *joined = g_strjoinv(" ", (gchar **)names->pdata);
    g_ptr_array_unref(names);

    return joined;
}

/* Appends every row of `sql`, its columns joined by spaces, one per line */
static void append_rows(GString *out, sqlite3 *db, const gchar *sql)
{
    sqlite3_stmt *stmt = NULL;
    int rc;

    g_assert_cmpint(sqlite3_prepare_v2(db, sql, -1, &stmt, NULL), ==,
        SQLITE_OK);
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        for (int i = 0; i < sqlite3_column_count(stmt); i++) {
            const char *text = (const char *)sqlite3_column_text(stmt, i);
            g_string_append_printf(out, "%s%s", i > 0 ? " " : "",
                text != NULL ? text : "NULL");
        }
        g_string_append_c(out, '\n');
    }
    g_assert_cmpint(rc, ==, SQLITE_DONE);
    sqlite3_finalize(stmt);
}

/* The names of the tables in `db` that `where` selects, sorted */
static gchar **table_names(sqlite3 *db, const gchar *where)
{
    GString *names = g_string_new(NULL);
    gchar *sql = g_strdup_printf("SELECT name FROM sqlite_master"
        "    WHERE type = 'table' AND (%s) ORDER BY name;", where);

    append_rows(names, db, sql);
    g_free(sql);

    gchar **split = g_strsplit(g_strchomp(names->str), "\n", -1);
    g_string_free(names, TRUE);
    if (split[0] != NULL && split[0][0] == '\0') {
        g_clear_pointer(&split[0], g_free);
    }

    return split;
}

/* Every table in the file at `path`, with its row count */
static gchar *table_counts(const gchar *path)
{
    sqlite3 *db = raw_open(path);
    gchar **names = table_names(db, "1");
    GString *out = g_string_new(NULL);

    for (gchar **name = names; *name != NULL; name++) {
        gchar *count = g_strdup_printf("SELECT '%s', count(*) FROM \"%s\";",
            *name, *name);
        append_rows(out, db, count);
        g_free(count);
    }

    g_strfreev(names);
    raw_close(db);

    return g_string_free(out, FALSE);
}

/*
 * The schema of the file at `path` as SQLite reports it, independent of the
 * CREATE text.
 */
static gchar *schema_description(const gchar *path)
{
    sqlite3 *db = raw_open(path);
    gchar **names = table_names(db, "name NOT LIKE 'sqlite\\_%' ESCAPE '\\'");
    GString *out = g_string_new(NULL);

    for (gchar **name = names; *name != NULL; name++) {
        gchar *columns = g_strdup_printf(
            "SELECT 'column', name, type, \"notnull\", dflt_value, pk"
            "    FROM pragma_table_info('%s') ORDER BY cid;", *name);
        gchar *indexes = g_strdup_printf(
            "SELECT 'index', name, \"unique\", origin, partial"
            "    FROM pragma_index_list('%s') ORDER BY name;", *name);

        g_string_append_printf(out, "table %s\n", *name);
        append_rows(out, db, columns);
        append_rows(out, db, indexes);

        g_free(columns);
        g_free(indexes);
    }

    g_strfreev(names);
    raw_close(db);

    return g_string_free(out, FALSE);
}

static GBytes *file_bytes(const gchar *path)
{
    gchar *contents = NULL;
    gsize length = 0;
    GError *error = NULL;

    g_file_get_contents(path, &contents, &length, &error);
    g_assert_no_error(error);

    return g_bytes_new_take(contents, length);
}

static void assert_file_unchanged(const gchar *path, GBytes *before)
{
    GBytes *after = file_bytes(path);

    g_assert_true(g_bytes_equal(before, after));
    g_bytes_unref(after);
}

/* Asserts that `expected`, sorted and joined by spaces, is all `t` holds */
static void assert_files(const TestDir *t, const gchar *expected)
{
    gchar *files = files_ending_in(t->dir, "");

    g_assert_cmpstr(files, ==, expected);
    g_free(files);
}

static void assert_open_fails(const gchar *path)
{
    GError *error = NULL;

    g_assert_null(mark_store_open(path, &error));
    g_assert_nonnull(error);
    g_test_message("%s", error->message);
    g_error_free(error);
}

static ViewerMarkManager *empty_manager(unsigned int current_group,
    unsigned int previous_group)
{
    ViewerCursor *no_marks[NUM_MARKS] = {0};
    ViewerMarkGroup *groups[NUM_GROUPS];

    for (unsigned int i = 0; i < NUM_GROUPS; i++) {
        groups[i] = viewer_mark_group_new(no_marks, 0, 0);
    }

    return viewer_mark_manager_new(groups, current_group, previous_group);
}

static void set_group_marks(ViewerMarkManager *manager, unsigned int group_i,
    unsigned int current_mark, unsigned int previous_mark)
{
    manager->groups[group_i]->current_mark = current_mark;
    manager->groups[group_i]->previous_mark = previous_mark;
}

static void set_mark(ViewerMarkManager *manager, unsigned int group_i,
    unsigned int mark_i, int page, double x_offset, double y_offset,
    double scale, bool center_mode, bool dark_mode, bool slide_mode)
{
    viewer_mark_manager_set_mark(manager, viewer_cursor_new(page, x_offset,
        y_offset, scale, center_mode, dark_mode, slide_mode), group_i, mark_i);
}

static void clear_mark(ViewerMarkManager *manager, unsigned int group_i,
    unsigned int mark_i)
{
    ViewerCursor *mark = viewer_mark_manager_get_mark(manager, group_i, mark_i);

    viewer_cursor_destroy(mark);
    free(mark);
    viewer_mark_manager_set_mark(manager, NULL, group_i, mark_i);
}

static void assert_group_selection(const ViewerMarkManager *manager,
    unsigned int current_group, unsigned int previous_group)
{
    g_assert_cmpuint(manager->current_group, ==, current_group);
    g_assert_cmpuint(manager->previous_group, ==, previous_group);
}

static void assert_group_marks(const ViewerMarkManager *manager,
    unsigned int group_i, unsigned int current_mark,
    unsigned int previous_mark)
{
    g_assert_cmpuint(manager->groups[group_i]->current_mark, ==, current_mark);
    g_assert_cmpuint(manager->groups[group_i]->previous_mark, ==,
        previous_mark);
}

static void assert_mark(ViewerMarkManager *manager, unsigned int group_i,
    unsigned int mark_i, int page, double x_offset, double y_offset,
    double scale, bool center_mode, bool dark_mode, bool slide_mode)
{
    const ViewerCursor *mark = viewer_mark_manager_get_mark(manager, group_i,
        mark_i);

    g_assert_nonnull(mark);
    g_assert_cmpint(mark->current_page, ==, page);
    g_assert_cmpfloat(mark->x_offset, ==, x_offset);
    g_assert_cmpfloat(mark->y_offset, ==, y_offset);
    g_assert_cmpfloat(mark->scale, ==, scale);
    g_assert_cmpint(mark->center_mode, ==, center_mode);
    g_assert_cmpint(mark->dark_mode, ==, dark_mode);
    g_assert_cmpint(mark->slide_mode, ==, slide_mode);
}

/* Asserts that exactly the Marks listed as "group:mark" pairs are set */
static void assert_marks_set(ViewerMarkManager *manager, const char *expected)
{
    GString *actual = g_string_new(NULL);

    for (unsigned int g = 0; g < NUM_GROUPS; g++) {
        for (unsigned int m = 0; m < NUM_MARKS; m++) {
            if (viewer_mark_manager_get_mark(manager, g, m) != NULL) {
                g_string_append_printf(actual, "%s%u:%u",
                    actual->len > 0 ? " " : "", g, m);
            }
        }
    }

    g_assert_cmpstr(actual->str, ==, expected);
    g_string_free(actual, TRUE);
}

static MarkStore *open_store(const gchar *path)
{
    GError *error = NULL;
    MarkStore *store = mark_store_open(path, &error);

    g_assert_no_error(error);
    g_assert_nonnull(store);

    return store;
}

static ViewerMarkManager *load_found(MarkStore *store, const char *uri)
{
    ViewerMarkManager *manager = NULL;

    g_assert_cmpint(mark_store_load(store, uri, NULL, &manager), ==,
        MARK_STORE_FOUND);
    g_assert_nonnull(manager);

    return manager;
}

/* Where a test points `*manager` before a load that must set it to NULL */
static ViewerMarkManager unset_manager;

#define URI_A "file:///home/reader/a.pdf"
#define URI_B "file:///home/reader/b.pdf"

/* jumpdf 1.0 to 1.1.x, identical in all */
#define SCHEMA_V0_SQL \
    "CREATE TABLE IF NOT EXISTS cursor (" \
    "   id INTEGER PRIMARY KEY AUTOINCREMENT," \
    "   current_page INTEGER NOT NULL," \
    "   x_offset REAL NOT NULL," \
    "   y_offset REAL NOT NULL," \
    "   scale REAL NOT NULL," \
    "   center_mode BOOLEAN NOT NULL," \
    "   dark_mode BOOLEAN NOT NULL," \
    "   input_number INTEGER NOT NULL" \
    ");" \
    "CREATE TABLE IF NOT EXISTS cursor_group (" \
    "   id INTEGER PRIMARY KEY AUTOINCREMENT," \
    "   current_mark INTEGER NOT NULL" \
    ");" \
    "CREATE TABLE IF NOT EXISTS mark_manager (" \
    "   uri TEXT PRIMARY KEY," \
    "   current_group INTEGER NOT NULL" \
    ");" \
    "CREATE TABLE IF NOT EXISTS group_contains_cursor (" \
    "   group_id INTEGER NOT NULL," \
    "   cursor_id INTEGER NOT NULL," \
    "   cursor_index INTEGER NOT NULL," \
    "   PRIMARY KEY(group_id, cursor_index)," \
    "   FOREIGN KEY(group_id) REFERENCES cursor_group(id)," \
    "   FOREIGN KEY(cursor_id) REFERENCES cursor(id)" \
    ");" \
    "CREATE TABLE IF NOT EXISTS mark_manager_contains_group (" \
    "   mark_manager_uri INTEGER NOT NULL," \
    "   group_id INTEGER NOT NULL," \
    "   group_index INTEGER NOT NULL," \
    "   PRIMARY KEY(mark_manager_uri, group_index)," \
    "   FOREIGN KEY(mark_manager_uri) REFERENCES mark_manager(uri)," \
    "   FOREIGN KEY(group_id) REFERENCES cursor_group(id)" \
    ");" \
    "CREATE INDEX IF NOT EXISTS idx_cursor_id ON cursor(id);" \
    "CREATE INDEX IF NOT EXISTS idx_cursor_group_id ON cursor_group(id);" \
    "CREATE INDEX IF NOT EXISTS idx_mark_manager_uri ON mark_manager(uri);" \
    "CREATE INDEX IF NOT EXISTS idx_group_contains_cursor_group_id_cursor_id ON group_contains_cursor(group_id, cursor_id);" \
    "CREATE INDEX IF NOT EXISTS idx_mark_manager_contains_group_mark_manager_uri ON mark_manager_contains_group(mark_manager_uri);"

/* jumpdf 1.2.x */
#define SCHEMA_V1_SQL \
    "PRAGMA user_version = 1;" \
    "CREATE TABLE IF NOT EXISTS cursor (" \
    "   id INTEGER PRIMARY KEY AUTOINCREMENT," \
    "   current_page INTEGER NOT NULL," \
    "   x_offset REAL NOT NULL," \
    "   y_offset REAL NOT NULL," \
    "   scale REAL NOT NULL," \
    "   center_mode BOOLEAN NOT NULL," \
    "   dark_mode BOOLEAN NOT NULL," \
    "   input_number INTEGER NOT NULL" \
    ");" \
    "CREATE TABLE IF NOT EXISTS cursor_group (" \
    "   id INTEGER PRIMARY KEY AUTOINCREMENT," \
    "   current_mark INTEGER NOT NULL," \
    "   previous_mark INTEGER NOT NULL" \
    ");" \
    "CREATE TABLE IF NOT EXISTS mark_manager (" \
    "   uri TEXT PRIMARY KEY," \
    "   current_group INTEGER NOT NULL," \
    "   previous_group INTEGER NOT NULL" \
    ");" \
    "CREATE TABLE IF NOT EXISTS group_contains_cursor (" \
    "   group_id INTEGER NOT NULL," \
    "   cursor_id INTEGER NOT NULL," \
    "   cursor_index INTEGER NOT NULL," \
    "   PRIMARY KEY(group_id, cursor_index)," \
    "   FOREIGN KEY(group_id) REFERENCES cursor_group(id)," \
    "   FOREIGN KEY(cursor_id) REFERENCES cursor(id)" \
    ");" \
    "CREATE TABLE IF NOT EXISTS mark_manager_contains_group (" \
    "   mark_manager_uri INTEGER NOT NULL," \
    "   group_id INTEGER NOT NULL," \
    "   group_index INTEGER NOT NULL," \
    "   PRIMARY KEY(mark_manager_uri, group_index)," \
    "   FOREIGN KEY(mark_manager_uri) REFERENCES mark_manager(uri)," \
    "   FOREIGN KEY(group_id) REFERENCES cursor_group(id)" \
    ");" \
    "CREATE INDEX IF NOT EXISTS idx_cursor_id ON cursor(id);" \
    "CREATE INDEX IF NOT EXISTS idx_cursor_group_id ON cursor_group(id);" \
    "CREATE INDEX IF NOT EXISTS idx_mark_manager_uri ON mark_manager(uri);" \
    "CREATE INDEX IF NOT EXISTS idx_group_contains_cursor_group_id_cursor_id ON group_contains_cursor(group_id, cursor_id);" \
    "CREATE INDEX IF NOT EXISTS idx_mark_manager_contains_group_mark_manager_uri ON mark_manager_contains_group(mark_manager_uri);"

#define ROWS_V0_SQL \
    "INSERT INTO cursor VALUES (1, 5, 1.5, 200.25, 1.25, 0, 1, 0);" \
    "INSERT INTO cursor VALUES (2, 17, 0.0, 33.5, 2.0, 1, 0, 7);" \
    "INSERT INTO cursor VALUES (3, 99, 0.0, -4.0, 0.75, 1, 1, 0);" \
    "INSERT INTO cursor VALUES (4, 666, 0.0, 0.0, 1.0, 1, 0, 0);" \
    "INSERT INTO cursor_group VALUES (1, 0);" \
    "INSERT INTO cursor_group VALUES (2, 3);" \
    "INSERT INTO cursor_group VALUES (3, 0);" \
    "INSERT INTO cursor_group VALUES (4, 1);" \
    "INSERT INTO mark_manager VALUES ('" URI_A "', 2);" \
    "INSERT INTO group_contains_cursor VALUES (1, 1, 0);" \
    "INSERT INTO group_contains_cursor VALUES (2, 2, 3);" \
    "INSERT INTO group_contains_cursor VALUES (2, 3, 8);" \
    "INSERT INTO group_contains_cursor VALUES (4, 4, 1);" \
    "INSERT INTO mark_manager_contains_group VALUES ('" URI_A "', 1, 0);" \
    "INSERT INTO mark_manager_contains_group VALUES ('" URI_A "', 3, 1);" \
    "INSERT INTO mark_manager_contains_group VALUES ('" URI_A "', 2, 2);"

#define ROWS_V1_SQL \
    "INSERT INTO cursor VALUES (1, 5, 1.5, 200.25, 1.25, 0, 1, 0);" \
    "INSERT INTO cursor VALUES (2, 17, 0.0, 33.5, 2.0, 1, 0, 7);" \
    "INSERT INTO cursor VALUES (3, 99, 0.0, -4.0, 0.75, 1, 1, 0);" \
    "INSERT INTO cursor VALUES (4, 666, 0.0, 0.0, 1.0, 1, 0, 0);" \
    "INSERT INTO cursor VALUES (5, 667, 0.0, 0.0, 1.0, 1, 0, 0);" \
    "INSERT INTO cursor_group VALUES (1, 0, 4);" \
    "INSERT INTO cursor_group VALUES (2, 3, 8);" \
    "INSERT INTO cursor_group VALUES (3, 0, 0);" \
    "INSERT INTO cursor_group VALUES (4, 1, 2);" \
    "INSERT INTO cursor_group VALUES (5, 2, 6);" \
    "INSERT INTO cursor_group VALUES (6, 0, 0);" \
    "INSERT INTO mark_manager VALUES ('" URI_A "', 2, 1);" \
    "INSERT INTO mark_manager VALUES ('" URI_B "', 4, 5);" \
    "INSERT INTO group_contains_cursor VALUES (1, 1, 0);" \
    "INSERT INTO group_contains_cursor VALUES (2, 2, 3);" \
    "INSERT INTO group_contains_cursor VALUES (2, 3, 8);" \
    "INSERT INTO group_contains_cursor VALUES (4, 4, 1);" \
    "INSERT INTO group_contains_cursor VALUES (4, 5, 2);" \
    "INSERT INTO mark_manager_contains_group VALUES ('" URI_A "', 1, 0);" \
    "INSERT INTO mark_manager_contains_group VALUES ('" URI_A "', 3, 1);" \
    "INSERT INTO mark_manager_contains_group VALUES ('" URI_A "', 2, 2);" \
    "INSERT INTO mark_manager_contains_group VALUES ('" URI_B "', 5, 4);" \
    "INSERT INTO mark_manager_contains_group VALUES ('" URI_B "', 6, 5);"

typedef struct {
    int version;
    const char *sql;
} OldStore;

static const OldStore old_v0 = {0, SCHEMA_V0_SQL ROWS_V0_SQL};
static const OldStore old_v1 = {1, SCHEMA_V1_SQL ROWS_V1_SQL};

static void write_old_store(const gchar *path, const OldStore *old)
{
    sqlite3 *db = raw_open(path);
    raw_exec(db, old->sql);
    g_assert_cmpint(raw_int(db, "PRAGMA user_version;"), ==, old->version);
    raw_close(db);
}

/* Asserts that `store`, migrated from `old`, gives back URI_A's Marks */
static void assert_migrated_marks(MarkStore *store, const OldStore *old)
{
    ViewerMarkManager *loaded = load_found(store, URI_A);

    assert_group_selection(loaded, 2, old->version == 0 ? 0 : 1);
    assert_mark(loaded, 0, 0, 5, 1.5, 200.25, 1.25, false, true, false);
    assert_mark(loaded, 2, 3, 17, 0.0, 33.5, 2.0, true, false, false);
    assert_mark(loaded, 2, 8, 99, 0.0, -4.0, 0.75, true, true, false);
    assert_marks_set(loaded, "0:0 2:3 2:8");
    viewer_mark_manager_destroy(loaded);
}

/* Asserts that the backup of `path` has `version` and the rows in `counts` */
static void assert_backup(const gchar *path, int version, const gchar *counts)
{
    gchar *backup = g_strdup_printf("%s.v%d.bak", path, version);

    g_assert_true(g_file_test(backup, G_FILE_TEST_IS_REGULAR));
    g_assert_cmpint(user_version(backup), ==, version);
    gchar *backup_counts = table_counts(backup);
    g_assert_cmpstr(backup_counts, ==, counts);

    g_free(backup_counts);
    g_free(backup);
}

static void test_save_then_load_gives_back_every_field(TestDir *t,
    gconstpointer data)
{
    (void)data;
    MarkStore *store = open_store(t->path);
    ViewerMarkManager *saved = empty_manager(4, 7);

    set_group_marks(saved, 4, 2, 5);
    set_mark(saved, 4, 2, 41, -12.5, 3.25, 1.75, false, true, false);
    set_mark(saved, 4, 5, 0, 0.0, 0.0, 1.0, true, false, true);
    set_group_marks(saved, 7, 8, 0);
    set_mark(saved, 7, 8, 123456, 0.125, -987.0625, 0.5, true, true, true);
    set_group_marks(saved, 0, 3, 1);

    g_assert_true(mark_store_save(store, URI_A, saved));
    ViewerMarkManager *loaded = load_found(store, URI_A);

    assert_group_selection(loaded, 4, 7);
    assert_group_marks(loaded, 4, 2, 5);
    assert_group_marks(loaded, 7, 8, 0);
    assert_group_marks(loaded, 0, 3, 1);
    assert_mark(loaded, 4, 2, 41, -12.5, 3.25, 1.75, false, true, false);
    assert_mark(loaded, 4, 5, 0, 0.0, 0.0, 1.0, true, false, true);
    assert_mark(loaded, 7, 8, 123456, 0.125, -987.0625, 0.5, true, true, true);
    assert_marks_set(loaded, "4:2 4:5 7:8");

    viewer_mark_manager_destroy(loaded);
    viewer_mark_manager_destroy(saved);
    mark_store_close(store);
}

static void test_unsaved_document_is_not_found(TestDir *t, gconstpointer data)
{
    (void)data;
    MarkStore *store = open_store(t->path);
    ViewerMarkManager *manager = empty_manager(0, 0);

    g_assert_true(mark_store_save(store, URI_A, manager));
    viewer_mark_manager_destroy(manager);

    manager = &unset_manager;
    g_assert_cmpint(mark_store_load(store, URI_B, NULL, &manager), ==,
        MARK_STORE_NOT_FOUND);
    g_assert_null(manager);

    mark_store_close(store);
}

static void test_second_save_replaces_first(TestDir *t, gconstpointer data)
{
    (void)data;
    MarkStore *store = open_store(t->path);
    ViewerMarkManager *manager = empty_manager(1, 2);

    set_group_marks(manager, 1, 0, 6);
    set_mark(manager, 1, 0, 3, 0.0, 10.0, 1.0, true, false, false);
    set_mark(manager, 1, 6, 9, 0.0, 20.0, 1.0, true, false, false);
    set_mark(manager, 2, 0, 12, 0.0, 30.0, 1.0, true, false, false);
    g_assert_true(mark_store_save(store, URI_A, manager));

    /* Clear Mark 6 of Group 1 and move the Group selection */
    clear_mark(manager, 1, 6);
    manager->groups[1]->marks[0]->current_page = 4;
    manager->current_group = 2;
    manager->previous_group = 1;
    g_assert_true(mark_store_save(store, URI_A, manager));
    viewer_mark_manager_destroy(manager);

    ViewerMarkManager *loaded = load_found(store, URI_A);
    assert_group_selection(loaded, 2, 1);
    assert_mark(loaded, 1, 0, 4, 0.0, 10.0, 1.0, true, false, false);
    assert_mark(loaded, 2, 0, 12, 0.0, 30.0, 1.0, true, false, false);
    assert_marks_set(loaded, "1:0 2:0");

    viewer_mark_manager_destroy(loaded);
    mark_store_close(store);
}

static void test_documents_do_not_affect_each_other(TestDir *t, gconstpointer data)
{
    (void)data;
    MarkStore *store = open_store(t->path);
    ViewerMarkManager *a = empty_manager(3, 0);
    ViewerMarkManager *b = empty_manager(5, 6);

    set_mark(a, 3, 0, 1, 0.0, 0.0, 1.0, true, false, false);
    set_mark(a, 3, 1, 2, 0.0, 0.0, 1.0, true, false, false);
    set_mark(b, 5, 0, 100, 5.0, 6.0, 2.0, false, true, true);
    g_assert_true(mark_store_save(store, URI_A, a));
    g_assert_true(mark_store_save(store, URI_B, b));

    /* Saving A again, with fewer Marks, leaves B alone */
    clear_mark(a, 3, 1);
    g_assert_true(mark_store_save(store, URI_A, a));

    ViewerMarkManager *loaded_a = load_found(store, URI_A);
    ViewerMarkManager *loaded_b = load_found(store, URI_B);

    assert_group_selection(loaded_a, 3, 0);
    assert_mark(loaded_a, 3, 0, 1, 0.0, 0.0, 1.0, true, false, false);
    assert_marks_set(loaded_a, "3:0");

    assert_group_selection(loaded_b, 5, 6);
    assert_mark(loaded_b, 5, 0, 100, 5.0, 6.0, 2.0, false, true, true);
    assert_marks_set(loaded_b, "5:0");

    viewer_mark_manager_destroy(loaded_a);
    viewer_mark_manager_destroy(loaded_b);
    viewer_mark_manager_destroy(a);
    viewer_mark_manager_destroy(b);
    mark_store_close(store);
}

static void test_saved_without_marks_loads_with_current_mark(TestDir *t,
    gconstpointer data)
{
    (void)data;
    MarkStore *store = open_store(t->path);
    ViewerMarkManager *manager = empty_manager(6, 2);

    set_group_marks(manager, 6, 4, 7);
    g_assert_true(mark_store_save(store, URI_A, manager));
    viewer_mark_manager_destroy(manager);

    ViewerMarkManager *loaded = load_found(store, URI_A);
    assert_group_selection(loaded, 6, 2);
    assert_group_marks(loaded, 6, 4, 7);
    /* viewer_mark_manager_ensure_current_mark's top of the first page */
    assert_mark(loaded, 6, 4, 0, 0.0, 0.0, 1.0, true, false, false);
    assert_marks_set(loaded, "6:4");

    viewer_mark_manager_destroy(loaded);
    mark_store_close(store);
}

static void test_bad_stored_values_come_back_cleaned(TestDir *t,
    gconstpointer data)
{
    (void)data;
    MarkStore *store = open_store(t->path);
    sqlite3 *db = raw_open(t->path);

    /*
     * 4294967296 is 2^32, which reads as 0 through a 32-bit int. SQLite
     * stores a bound NaN as NULL, which these NOT NULL columns refuse, so
     * the infinities are the literal 9e999.
     */
    raw_exec(db,
        "INSERT INTO document VALUES ('" URI_A "', 4294967296, -3);"
        "INSERT INTO mark_group VALUES ('" URI_A "', 0, 2, 3);"
        "INSERT INTO mark_group VALUES ('" URI_A "', 1, -7, 9);"
        "INSERT INTO mark_group VALUES ('" URI_A "', 8, 99, -1);"
        /* Outside 0 to 8: skipped, rather than clamped onto 0 or 8 */
        "INSERT INTO mark_group VALUES ('" URI_A "', -1, 5, 5);"
        "INSERT INTO mark_group VALUES ('" URI_A "', 9, 6, 6);"
        "INSERT INTO mark VALUES ('" URI_A "', 0, 2, 3, 4.0, 5.0, 1.5,"
        "    1, 1, 1);"
        /* Reads as Mark 0:2 again: skipped */
        "INSERT INTO mark VALUES ('" URI_A "', 0, 2.5, 9, 0.0, 0.0, 1.0,"
        "    0, 0, 0);"
        "INSERT INTO mark VALUES ('" URI_A "', 8, 8, -5, 9e999, -9e999, 0.0,"
        "    1, 0, 0);"
        "INSERT INTO mark VALUES ('" URI_A "', 8, 0, 7, 1.0, 2.0, -2.0,"
        "    0, 1, 0);"
        "INSERT INTO mark VALUES ('" URI_A "', 8, 1, 7, 1.0, 2.0, 9e999,"
        "    0, 0, 1);"
        "INSERT INTO mark VALUES ('" URI_A "', 8, 2, 7, 1.0, 2.0, -9e999,"
        "    0, 0, 0);"
        "INSERT INTO mark VALUES ('" URI_A "', -1, 0, 1, 0.0, 0.0, 1.0,"
        "    0, 0, 0);"
        "INSERT INTO mark VALUES ('" URI_A "', 9, 0, 1, 0.0, 0.0, 1.0,"
        "    0, 0, 0);"
        "INSERT INTO mark VALUES ('" URI_A "', 0, -1, 1, 0.0, 0.0, 1.0,"
        "    0, 0, 0);"
        "INSERT INTO mark VALUES ('" URI_A "', 0, 9, 1, 0.0, 0.0, 1.0,"
        "    0, 0, 0);"
        "INSERT INTO mark VALUES ('" URI_A "', 4294967296, 4294967297, 1,"
        "    0.0, 0.0, 1.0, 0, 0, 0);");
    raw_close(db);

    ViewerMarkManager *loaded = load_found(store, URI_A);

    assert_group_selection(loaded, 8, 0);
    assert_group_marks(loaded, 0, 2, 3);
    assert_group_marks(loaded, 1, 0, 8);
    assert_group_marks(loaded, 8, 8, 0);

    assert_mark(loaded, 0, 2, 3, 4.0, 5.0, 1.5, true, true, true);
    assert_mark(loaded, 8, 8, 0, 0.0, 0.0, 1.0, true, false, false);
    assert_mark(loaded, 8, 0, 7, 1.0, 2.0, 1.0, false, true, false);
    assert_mark(loaded, 8, 1, 7, 1.0, 2.0, 1.0, false, false, true);
    assert_mark(loaded, 8, 2, 7, 1.0, 2.0, 1.0, false, false, false);
    assert_marks_set(loaded, "0:2 8:0 8:1 8:2 8:8");

    viewer_mark_manager_destroy(loaded);
    mark_store_close(store);
}

static void test_failed_load_refuses_saves_until_closed(TestDir *t,
    gconstpointer data)
{
    (void)data;
    MarkStore *store = open_store(t->path);
    ViewerMarkManager *manager = empty_manager(3, 1);

    set_mark(manager, 3, 0, 10, 0.0, 0.0, 1.0, true, false, false);
    g_assert_true(mark_store_save(store, URI_A, manager));
    g_assert_true(mark_store_save(store, URI_B, manager));

    sqlite3 *db = raw_open(t->path);
    gchar *create_mark = raw_text(db,
        "SELECT sql FROM sqlite_master WHERE name = 'mark';");
    raw_exec(db, "DROP TABLE mark;");

    ViewerMarkManager *loaded = &unset_manager;
    g_assert_cmpint(mark_store_load(store, URI_A, NULL, &loaded), ==,
        MARK_STORE_FAILED);
    g_assert_null(loaded);

    raw_exec(db, create_mark);
    g_free(create_mark);

    /* Default Marks must not overwrite the stored document row */
    manager->current_group = 5;
    g_assert_false(mark_store_save(store, URI_A, manager));
    g_assert_cmpint(raw_int(db,
        "SELECT current_group FROM document WHERE uri = '" URI_A "';"), ==, 3);
    g_assert_true(mark_store_save(store, URI_B, manager));
    raw_close(db);

    mark_store_close(store);
    store = open_store(t->path);
    g_assert_true(mark_store_save(store, URI_A, manager));

    loaded = load_found(store, URI_A);
    assert_group_selection(loaded, 5, 1);
    assert_mark(loaded, 3, 0, 10, 0.0, 0.0, 1.0, true, false, false);

    viewer_mark_manager_destroy(loaded);
    viewer_mark_manager_destroy(manager);
    mark_store_close(store);
}

static void test_failed_save_writes_nothing(TestDir *t, gconstpointer data)
{
    (void)data;
    MarkStore *store = open_store(t->path);
    ViewerMarkManager *first = empty_manager(0, 2);

    set_group_marks(first, 0, 1, 0);
    set_mark(first, 0, 1, 11, 0.0, 1.0, 1.0, true, false, false);
    set_mark(first, 3, 7, 37, 0.0, 2.0, 1.0, true, false, false);
    set_mark(first, 5, 4, 54, 0.0, 3.0, 1.0, true, false, false);
    g_assert_true(mark_store_save(store, URI_A, first));
    viewer_mark_manager_destroy(first);

    sqlite3 *db = raw_open(t->path);
    raw_exec(db,
        "CREATE TRIGGER fail_mark_4 BEFORE INSERT ON mark"
        "    WHEN NEW.mark_index = 4"
        "    BEGIN SELECT RAISE(ABORT, 'forced failure'); END;");
    raw_close(db);

    /*
     * Group 5's Mark 4 fails after the save has written the document row,
     * Groups 0 to 5 and Group 0's Mark 2
     */
    ViewerMarkManager *second = empty_manager(6, 7);
    set_group_marks(second, 0, 2, 1);
    set_mark(second, 0, 2, 99, 0.0, 9.0, 2.0, false, true, true);
    set_mark(second, 5, 4, 77, 0.0, 9.0, 2.0, false, true, true);
    g_assert_false(mark_store_save(store, URI_A, second));
    viewer_mark_manager_destroy(second);

    ViewerMarkManager *loaded = load_found(store, URI_A);
    assert_group_selection(loaded, 0, 2);
    assert_group_marks(loaded, 0, 1, 0);
    assert_mark(loaded, 0, 1, 11, 0.0, 1.0, 1.0, true, false, false);
    assert_mark(loaded, 3, 7, 37, 0.0, 2.0, 1.0, true, false, false);
    assert_mark(loaded, 5, 4, 54, 0.0, 3.0, 1.0, true, false, false);
    assert_marks_set(loaded, "0:1 3:7 5:4");
    viewer_mark_manager_destroy(loaded);

    /* The store is still usable */
    ViewerMarkManager *third = empty_manager(1, 0);
    set_mark(third, 1, 0, 5, 0.0, 0.0, 1.0, true, false, false);
    g_assert_true(mark_store_save(store, URI_A, third));
    viewer_mark_manager_destroy(third);

    mark_store_close(store);
}

static void test_null_store_keeps_nothing(void)
{
    ViewerMarkManager *manager = empty_manager(0, 0);
    ViewerMarkManager *loaded = &unset_manager;

    g_assert_cmpint(mark_store_load(NULL, URI_A, NULL, &loaded), ==,
        MARK_STORE_NOT_FOUND);
    g_assert_null(loaded);
    g_assert_false(mark_store_save(NULL, URI_A, manager));
    mark_store_close(NULL);

    viewer_mark_manager_destroy(manager);
}

static void test_marks_survive_reopening(TestDir *t, gconstpointer data)
{
    (void)data;
    MarkStore *store = open_store(t->path);
    ViewerMarkManager *manager = empty_manager(2, 8);

    set_group_marks(manager, 2, 3, 0);
    set_mark(manager, 2, 3, 15, 1.5, 2.5, 3.5, false, true, true);
    set_mark(manager, 8, 0, 80, 0.0, 0.0, 1.0, true, false, false);
    g_assert_true(mark_store_save(store, URI_A, manager));
    viewer_mark_manager_destroy(manager);
    mark_store_close(store);

    store = open_store(t->path);
    ViewerMarkManager *loaded = load_found(store, URI_A);
    assert_group_selection(loaded, 2, 8);
    assert_group_marks(loaded, 2, 3, 0);
    assert_mark(loaded, 2, 3, 15, 1.5, 2.5, 3.5, false, true, true);
    assert_mark(loaded, 8, 0, 80, 0.0, 0.0, 1.0, true, false, false);
    assert_marks_set(loaded, "2:3 8:0");
    viewer_mark_manager_destroy(loaded);
    mark_store_close(store);

    g_assert_cmpint(user_version(t->path), ==, 3);
    gchar *backups = files_ending_in(t->dir, ".bak");
    g_assert_cmpstr(backups, ==, "");
    g_free(backups);
}

static ViewerMarkManager *load_or_default(MarkStore *store, const char *uri)
{
    ViewerMarkManager *manager = NULL;

    if (mark_store_load(store, uri, NULL, &manager) == MARK_STORE_NOT_FOUND) {
        return viewer_mark_manager_new_default();
    }
    g_assert_nonnull(manager);

    return manager;
}

static void test_other_process_keeps_changed_mark(TestDir *t,
    gconstpointer data)
{
    (void)data;
    MarkStore *seed = open_store(t->path);
    ViewerMarkManager *seeded = viewer_mark_manager_new_default();

    set_mark(seeded, 0, 1, 7, 0.0, 3.0, 1.0, true, false, false);
    g_assert_true(mark_store_save(seed, URI_A, seeded));
    viewer_mark_manager_destroy(seeded);
    mark_store_close(seed);

    MarkStore *a = open_store(t->path);
    MarkStore *b = open_store(t->path);
    ViewerMarkManager *in_a = load_found(a, URI_A);
    ViewerMarkManager *in_b = load_found(b, URI_A);

    /* A moves Mark 1 of Group 0 and closes; B only scrolled Mark 0 */
    in_a->groups[0]->marks[1]->current_page = 42;
    in_a->groups[0]->marks[1]->y_offset = 0.0;
    g_assert_true(mark_store_save(a, URI_A, in_a));
    in_b->groups[0]->marks[0]->y_offset = 5.0;
    g_assert_true(mark_store_save(b, URI_A, in_b));

    MarkStore *fresh = open_store(t->path);
    ViewerMarkManager *loaded = load_found(fresh, URI_A);
    assert_mark(loaded, 0, 0, 0, 0.0, 5.0, 1.0, true, false, false);
    assert_mark(loaded, 0, 1, 42, 0.0, 0.0, 1.0, true, false, false);
    assert_marks_set(loaded, "0:0 0:1");

    viewer_mark_manager_destroy(loaded);
    viewer_mark_manager_destroy(in_a);
    viewer_mark_manager_destroy(in_b);
    mark_store_close(fresh);
    mark_store_close(a);
    mark_store_close(b);
}

static void test_clearing_mark_keeps_other_process_marks(TestDir *t,
    gconstpointer data)
{
    (void)data;
    MarkStore *seed = open_store(t->path);
    ViewerMarkManager *seeded = viewer_mark_manager_new_default();

    set_mark(seeded, 0, 1, 10, 0.0, 0.0, 1.0, true, false, false);
    set_mark(seeded, 0, 2, 20, 0.0, 0.0, 1.0, true, false, false);
    g_assert_true(mark_store_save(seed, URI_A, seeded));
    viewer_mark_manager_destroy(seeded);
    mark_store_close(seed);

    MarkStore *a = open_store(t->path);
    MarkStore *b = open_store(t->path);
    ViewerMarkManager *in_a = load_found(a, URI_A);
    ViewerMarkManager *in_b = load_found(b, URI_A);

    /* B moves Mark 1 and closes, then A clears Mark 2 and closes */
    in_b->groups[0]->marks[1]->current_page = 11;
    g_assert_true(mark_store_save(b, URI_A, in_b));
    clear_mark(in_a, 0, 2);
    g_assert_true(mark_store_save(a, URI_A, in_a));

    MarkStore *fresh = open_store(t->path);
    ViewerMarkManager *loaded = load_found(fresh, URI_A);
    assert_mark(loaded, 0, 0, 0, 0.0, 0.0, 1.0, true, false, false);
    assert_mark(loaded, 0, 1, 11, 0.0, 0.0, 1.0, true, false, false);
    assert_marks_set(loaded, "0:0 0:1");

    viewer_mark_manager_destroy(loaded);
    viewer_mark_manager_destroy(in_a);
    viewer_mark_manager_destroy(in_b);
    mark_store_close(fresh);
    mark_store_close(a);
    mark_store_close(b);
}

static void test_untouched_new_document_keeps_other_process_marks(TestDir *t,
    gconstpointer data)
{
    (void)data;
    MarkStore *a = open_store(t->path);
    MarkStore *b = open_store(t->path);
    ViewerMarkManager *in_a = load_or_default(a, URI_A);
    ViewerMarkManager *in_b = load_or_default(b, URI_A);

    /* A moves Mark 0 and switches to Group 2; B changes nothing */
    in_a->groups[0]->marks[0]->current_page = 42;
    set_mark(in_a, 2, 0, 42, 0.0, 0.0, 1.0, true, false, false);
    in_a->current_group = 2;
    in_a->previous_group = 0;
    g_assert_true(mark_store_save(a, URI_A, in_a));
    g_assert_true(mark_store_save(b, URI_A, in_b));

    MarkStore *fresh = open_store(t->path);
    ViewerMarkManager *loaded = load_found(fresh, URI_A);
    assert_mark(loaded, 0, 0, 42, 0.0, 0.0, 1.0, true, false, false);
    assert_marks_set(loaded, "0:0 2:0");
    assert_group_selection(loaded, 2, 0);

    viewer_mark_manager_destroy(loaded);
    viewer_mark_manager_destroy(in_a);
    viewer_mark_manager_destroy(in_b);
    mark_store_close(fresh);
    mark_store_close(a);
    mark_store_close(b);
}

static void test_untouched_first_mark_is_saved(TestDir *t, gconstpointer data)
{
    (void)data;
    MarkStore *store = open_store(t->path);
    ViewerMarkManager *manager = load_or_default(store, URI_A);

    /* `m2` on a new document, then a move: Mark 0 stays at the top */
    set_mark(manager, 0, 1, 9, 0.0, 0.0, 1.0, true, false, false);
    set_group_marks(manager, 0, 1, 0);
    g_assert_true(mark_store_save(store, URI_A, manager));
    viewer_mark_manager_destroy(manager);
    mark_store_close(store);

    store = open_store(t->path);
    ViewerMarkManager *loaded = load_found(store, URI_A);
    assert_group_marks(loaded, 0, 1, 0);
    assert_mark(loaded, 0, 0, 0, 0.0, 0.0, 1.0, true, false, false);
    assert_mark(loaded, 0, 1, 9, 0.0, 0.0, 1.0, true, false, false);
    assert_marks_set(loaded, "0:0 0:1");

    viewer_mark_manager_destroy(loaded);
    mark_store_close(store);
}

/* Where v1.3.0 kept a document that it opened through a symlink */
#define URI_LINK "file:///home/reader/link.pdf"

static void test_marks_move_from_old_uri(TestDir *t, gconstpointer data)
{
    (void)data;
    MarkStore *store = open_store(t->path);
    ViewerMarkManager *saved = empty_manager(3, 1);

    set_group_marks(saved, 3, 4, 2);
    set_mark(saved, 3, 4, 34, 1.0, 2.0, 1.5, false, true, false);
    set_mark(saved, 3, 2, 32, 0.0, 0.0, 1.0, true, false, true);
    set_mark(saved, 1, 0, 10, 0.0, 0.0, 1.0, true, false, false);
    g_assert_true(mark_store_save(store, URI_LINK, saved));
    viewer_mark_manager_destroy(saved);
    mark_store_close(store);

    store = open_store(t->path);
    ViewerMarkManager *loaded = NULL;
    g_assert_cmpint(mark_store_load(store, URI_A, URI_LINK, &loaded), ==,
        MARK_STORE_FOUND);
    assert_group_selection(loaded, 3, 1);
    assert_group_marks(loaded, 3, 4, 2);
    assert_mark(loaded, 3, 4, 34, 1.0, 2.0, 1.5, false, true, false);
    assert_mark(loaded, 3, 2, 32, 0.0, 0.0, 1.0, true, false, true);
    assert_mark(loaded, 1, 0, 10, 0.0, 0.0, 1.0, true, false, false);
    assert_marks_set(loaded, "1:0 3:2 3:4");

    /* Closed unchanged: the save puts every Mark under the new URI */
    g_assert_true(mark_store_save(store, URI_A, loaded));
    viewer_mark_manager_destroy(loaded);
    mark_store_close(store);

    store = open_store(t->path);
    loaded = load_found(store, URI_A);
    assert_group_selection(loaded, 3, 1);
    assert_group_marks(loaded, 3, 4, 2);
    assert_mark(loaded, 3, 4, 34, 1.0, 2.0, 1.5, false, true, false);
    assert_mark(loaded, 3, 2, 32, 0.0, 0.0, 1.0, true, false, true);
    assert_mark(loaded, 1, 0, 10, 0.0, 0.0, 1.0, true, false, false);
    assert_marks_set(loaded, "1:0 3:2 3:4");
    viewer_mark_manager_destroy(loaded);

    /* The old URI's Marks stay where they were */
    loaded = load_found(store, URI_LINK);
    assert_marks_set(loaded, "1:0 3:2 3:4");
    viewer_mark_manager_destroy(loaded);
    mark_store_close(store);
}

static void test_found_uri_ignores_old_uri(TestDir *t, gconstpointer data)
{
    (void)data;
    MarkStore *store = open_store(t->path);
    ViewerMarkManager *at_new = empty_manager(0, 0);
    ViewerMarkManager *at_old = empty_manager(5, 0);

    set_mark(at_new, 0, 0, 1, 0.0, 0.0, 1.0, true, false, false);
    set_mark(at_old, 5, 0, 50, 0.0, 0.0, 1.0, true, false, false);
    g_assert_true(mark_store_save(store, URI_A, at_new));
    g_assert_true(mark_store_save(store, URI_LINK, at_old));
    viewer_mark_manager_destroy(at_new);
    viewer_mark_manager_destroy(at_old);

    ViewerMarkManager *loaded = NULL;
    g_assert_cmpint(mark_store_load(store, URI_A, URI_LINK, &loaded), ==,
        MARK_STORE_FOUND);
    assert_group_selection(loaded, 0, 0);
    assert_mark(loaded, 0, 0, 1, 0.0, 0.0, 1.0, true, false, false);
    assert_marks_set(loaded, "0:0");

    viewer_mark_manager_destroy(loaded);
    mark_store_close(store);
}

static void test_failed_old_uri_load_refuses_saves(TestDir *t,
    gconstpointer data)
{
    (void)data;
    MarkStore *store = open_store(t->path);
    ViewerMarkManager *manager = empty_manager(3, 1);

    set_mark(manager, 3, 0, 10, 0.0, 0.0, 1.0, true, false, false);
    g_assert_true(mark_store_save(store, URI_LINK, manager));

    sqlite3 *db = raw_open(t->path);
    gchar *create_mark = raw_text(db,
        "SELECT sql FROM sqlite_master WHERE name = 'mark';");
    raw_exec(db, "DROP TABLE mark;");

    ViewerMarkManager *loaded = &unset_manager;
    g_assert_cmpint(mark_store_load(store, URI_A, URI_LINK, &loaded), ==,
        MARK_STORE_FAILED);
    g_assert_null(loaded);

    raw_exec(db, create_mark);
    g_free(create_mark);
    raw_close(db);

    /* Default Marks under the new URI would hide the old URI's */
    g_assert_false(mark_store_save(store, URI_A, manager));

    viewer_mark_manager_destroy(manager);
    mark_store_close(store);
}

/* Migration */

static void test_v0_migration_keeps_marks(TestDir *t, gconstpointer data)
{
    (void)data;
    write_old_store(t->path, &old_v0);
    MarkStore *store = open_store(t->path);

    /* 1.1 stored no previous Group or Mark, and 1.3 added Slide mode */
    ViewerMarkManager *loaded = load_found(store, URI_A);
    assert_group_selection(loaded, 2, 0);
    assert_group_marks(loaded, 0, 0, 0);
    assert_group_marks(loaded, 2, 3, 0);
    assert_mark(loaded, 0, 0, 5, 1.5, 200.25, 1.25, false, true, false);
    assert_mark(loaded, 2, 3, 17, 0.0, 33.5, 2.0, true, false, false);
    assert_mark(loaded, 2, 8, 99, 0.0, -4.0, 0.75, true, true, false);
    assert_marks_set(loaded, "0:0 2:3 2:8");
    viewer_mark_manager_destroy(loaded);
    mark_store_close(store);

    /* The unlinked Group's Marks went nowhere */
    sqlite3 *db = raw_open(t->path);
    g_assert_cmpint(raw_int(db, "SELECT count(*) FROM mark;"), ==, 3);
    raw_close(db);
}

static void test_v1_migration_keeps_marks(TestDir *t, gconstpointer data)
{
    (void)data;
    write_old_store(t->path, &old_v1);
    MarkStore *store = open_store(t->path);

    ViewerMarkManager *loaded = load_found(store, URI_A);
    assert_group_selection(loaded, 2, 1);
    assert_group_marks(loaded, 0, 0, 4);
    assert_group_marks(loaded, 2, 3, 8);
    assert_mark(loaded, 0, 0, 5, 1.5, 200.25, 1.25, false, true, false);
    assert_mark(loaded, 2, 3, 17, 0.0, 33.5, 2.0, true, false, false);
    assert_mark(loaded, 2, 8, 99, 0.0, -4.0, 0.75, true, true, false);
    assert_marks_set(loaded, "0:0 2:3 2:8");
    viewer_mark_manager_destroy(loaded);

    /* Linked Groups without Marks keep their indices */
    loaded = load_found(store, URI_B);
    assert_group_selection(loaded, 4, 5);
    assert_group_marks(loaded, 4, 2, 6);
    assert_mark(loaded, 4, 2, 0, 0.0, 0.0, 1.0, true, false, false);
    assert_marks_set(loaded, "4:2");
    viewer_mark_manager_destroy(loaded);
    mark_store_close(store);

    /* The unlinked Group's Marks went nowhere */
    sqlite3 *db = raw_open(t->path);
    g_assert_cmpint(raw_int(db, "SELECT count(*) FROM mark;"), ==, 3);
    raw_close(db);
}

static void test_migration_sets_user_version_3(TestDir *t, gconstpointer data)
{
    write_old_store(t->path, data);
    mark_store_close(open_store(t->path));

    g_assert_cmpint(user_version(t->path), ==, 3);
}

static void test_migration_backs_up_old_file(TestDir *t, gconstpointer data)
{
    const OldStore *old = data;
    write_old_store(t->path, old);
    gchar *counts = table_counts(t->path);

    mark_store_close(open_store(t->path));

    gchar *backup = g_strdup_printf("%s.v%d.bak", t->path, old->version);
    g_assert_true(g_file_test(backup, G_FILE_TEST_IS_REGULAR));
    g_assert_cmpint(user_version(backup), ==, old->version);
    gchar *backup_counts = table_counts(backup);
    g_assert_cmpstr(backup_counts, ==, counts);

    g_free(backup_counts);
    g_free(backup);
    g_free(counts);
}

static void test_migration_matches_new_schema(TestDir *t, gconstpointer data)
{
    write_old_store(t->path, data);
    mark_store_close(open_store(t->path));

    gchar *new_path = g_build_filename(t->dir, "new.db", NULL);
    mark_store_close(open_store(new_path));

    gchar *migrated = schema_description(t->path);
    gchar *created = schema_description(new_path);
    g_assert_cmpstr(migrated, ==, created);
    /* Guards against both being empty */
    g_assert_nonnull(strstr(created, "column slide_mode INTEGER 1 0 0\n"));

    g_free(created);
    g_free(migrated);
    g_free(new_path);
}

static void test_failed_migration_step_leaves_file(TestDir *t,
    gconstpointer data)
{
    (void)data;
    write_old_store(t->path, &old_v1);
    sqlite3 *db = raw_open(t->path);
    raw_exec(db, "DROP TABLE cursor;");
    raw_close(db);
    gchar *counts = table_counts(t->path);
    gchar *schema = schema_description(t->path);

    assert_open_fails(t->path);

    g_assert_cmpint(user_version(t->path), ==, 1);
    gchar *counts_after = table_counts(t->path);
    gchar *schema_after = schema_description(t->path);
    g_assert_cmpstr(counts_after, ==, counts);
    g_assert_cmpstr(schema_after, ==, schema);

    gchar *backup = g_strdup_printf("%s.v1.bak", t->path);
    g_assert_cmpint(user_version(backup), ==, 1);
    gchar *backup_counts = table_counts(backup);
    g_assert_cmpstr(backup_counts, ==, counts);

    g_free(backup_counts);
    g_free(backup);
    g_free(schema_after);
    g_free(counts_after);
    g_free(schema);
    g_free(counts);
}

static void test_failed_v0_migration_leaves_file(TestDir *t,
    gconstpointer data)
{
    (void)data;
    write_old_store(t->path, &old_v0);
    sqlite3 *db = raw_open(t->path);
    raw_exec(db, "DROP TABLE cursor;");
    raw_close(db);
    gchar *counts = table_counts(t->path);
    gchar *schema = schema_description(t->path);

    /* Version 0 to 1 works without a cursor table; 1 to 2 doesn't */
    for (int attempt = 0; attempt < 2; attempt++) {
        assert_open_fails(t->path);

        g_assert_cmpint(user_version(t->path), ==, 0);
        gchar *counts_after = table_counts(t->path);
        gchar *schema_after = schema_description(t->path);
        g_assert_cmpstr(counts_after, ==, counts);
        g_assert_cmpstr(schema_after, ==, schema);
        assert_files(t, "marks.db marks.db.v0.bak");

        g_free(schema_after);
        g_free(counts_after);
    }

    g_free(schema);
    g_free(counts);
}

static void assert_schema_is_refused(TestDir *t, const char *set_version)
{
    sqlite3 *db = raw_open(t->path);
    raw_exec(db,
        "CREATE TABLE from_the_future (x INTEGER);"
        "INSERT INTO from_the_future VALUES (42);");
    raw_exec(db, set_version);
    raw_close(db);
    GBytes *before = file_bytes(t->path);

    assert_open_fails(t->path);

    assert_file_unchanged(t->path, before);
    gchar *others = files_ending_in(t->dir, "");
    g_assert_cmpstr(others, ==, "marks.db");

    g_free(others);
    g_bytes_unref(before);
}

static void test_newer_schema_is_refused(TestDir *t, gconstpointer data)
{
    (void)data;
    assert_schema_is_refused(t, "PRAGMA user_version = 4;");
}

static void test_negative_schema_is_refused(TestDir *t, gconstpointer data)
{
    (void)data;
    assert_schema_is_refused(t, "PRAGMA user_version = -1;");
}

static void test_existing_backup_is_kept(TestDir *t, gconstpointer data)
{
    const OldStore *old = data;
    gchar *backup = g_strdup_printf("%s.v%d.bak", t->path, old->version);
    const char known[] = "an earlier backup, kept as it is";
    GError *error = NULL;

    g_file_set_contents(backup, known, sizeof known, &error);
    g_assert_no_error(error);
    GBytes *before = file_bytes(backup);
    write_old_store(t->path, old);

    mark_store_close(open_store(t->path));

    g_assert_cmpint(user_version(t->path), ==, 3);
    assert_file_unchanged(backup, before);

    g_bytes_unref(before);
    g_free(backup);
}

static void test_interrupted_backup_is_replaced(TestDir *t,
    gconstpointer data)
{
    (void)data;
    const gchar *const leftovers[] = {".v1.bak.tmp", ".v1.bak.tmp-journal"};
    GError *error = NULL;

    write_old_store(t->path, &old_v1);
    gchar *counts = table_counts(t->path);
    for (gsize i = 0; i < G_N_ELEMENTS(leftovers); i++) {
        gchar *leftover = g_strconcat(t->path, leftovers[i], NULL);
        g_file_set_contents(leftover, "cut short", -1, &error);
        g_assert_no_error(error);
        g_free(leftover);
    }

    MarkStore *store = open_store(t->path);

    assert_migrated_marks(store, &old_v1);
    mark_store_close(store);
    assert_backup(t->path, 1, counts);
    assert_files(t, "marks.db marks.db.v1.bak");

    g_free(counts);
}

static void test_failed_backup_leaves_none(TestDir *t, gconstpointer data)
{
    (void)data;
    write_old_store(t->path, &old_v1);
    sqlite3 *db = raw_open(t->path);
    const gsize page_size = raw_int(db, "PRAGMA page_size;");
    const gsize cursor_page = raw_int(db,
        "SELECT rootpage FROM sqlite_master WHERE name = 'cursor';");
    raw_close(db);

    /* The copy fails when it reaches the cursor table */
    gchar *contents = NULL;
    gsize length = 0;
    GError *error = NULL;
    g_file_get_contents(t->path, &contents, &length, &error);
    g_assert_no_error(error);
    g_assert_cmpuint(cursor_page * page_size, <=, length);
    memset(contents + (cursor_page - 1) * page_size, 0xff, page_size);
    g_file_set_contents(t->path, contents, length, &error);
    g_assert_no_error(error);
    g_free(contents);
    GBytes *before = file_bytes(t->path);

    assert_open_fails(t->path);

    assert_files(t, "marks.db");
    assert_file_unchanged(t->path, before);
    g_bytes_unref(before);
}

static void test_new_store_creates_folders(TestDir *t, gconstpointer data)
{
    (void)data;
    gchar *outer = g_build_filename(t->dir, "data", NULL);
    gchar *inner = g_build_filename(outer, "jumpdf", NULL);
    gchar *path = g_build_filename(inner, "marks.db", NULL);

    mark_store_close(open_store(path));

    GStatBuf st;
    g_assert_cmpint(g_stat(outer, &st), ==, 0);
    g_assert_cmpint(st.st_mode & 07777, ==, 0700);
    g_assert_cmpint(g_stat(inner, &st), ==, 0);
    g_assert_cmpint(st.st_mode & 07777, ==, 0700);
    g_assert_cmpint(user_version(path), ==, 3);
    gchar *backups = files_ending_in(inner, ".bak");
    g_assert_cmpstr(backups, ==, "");

    g_free(backups);
    g_free(path);
    g_free(inner);
    g_free(outer);
}

#define CONCURRENT_ROUNDS 50

#define WRITER_HOLDS_LOCK_US (300 * G_TIME_SPAN_MILLISECOND)

typedef struct {
    const gchar *path;
    GMutex mutex;
    GCond cond;
    gboolean has_write_lock;
} Writer;

/* Takes the write lock, reports it, and commits a little later */
static gpointer write_for_a_while(gpointer data)
{
    Writer *writer = data;
    sqlite3 *db = raw_open(writer->path);
    raw_exec(db, "BEGIN IMMEDIATE;");

    g_mutex_lock(&writer->mutex);
    writer->has_write_lock = TRUE;
    g_cond_signal(&writer->cond);
    g_mutex_unlock(&writer->mutex);

    g_usleep(WRITER_HOLDS_LOCK_US);
    raw_exec(db, "COMMIT;");
    raw_close(db);

    return NULL;
}

typedef struct {
    const gchar *path;
    gint *n_not_ready;
    MarkStore *store;
    GError *error;
} Opener;

static gpointer open_together(gpointer data)
{
    Opener *opener = data;

    g_atomic_int_add(opener->n_not_ready, -1);
    while (g_atomic_int_get(opener->n_not_ready) > 0) {
        g_thread_yield();
    }

    opener->store = mark_store_open(opener->path, &opener->error);
    return NULL;
}

/* Opens `path` from two threads released together */
static void open_twice_at_once(const gchar *path, MarkStore *stores[2])
{
    gint n_not_ready = 2;
    Opener openers[2] = {
        {.path = path, .n_not_ready = &n_not_ready},
        {.path = path, .n_not_ready = &n_not_ready},
    };
    GThread *threads[2];

    for (int i = 0; i < 2; i++) {
        threads[i] = g_thread_new("opener", open_together, &openers[i]);
    }
    for (int i = 0; i < 2; i++) {
        g_thread_join(threads[i]);
    }
    for (int i = 0; i < 2; i++) {
        g_assert_no_error(openers[i].error);
        g_assert_nonnull(openers[i].store);
        stores[i] = openers[i].store;
    }
}

static void test_old_store_opens_twice_at_once(TestDir *t, gconstpointer data)
{
    const OldStore *old = data;

    for (int round = 0; round < CONCURRENT_ROUNDS; round++) {
        gchar *path = g_strdup_printf("%s/%d.db", t->dir, round);
        write_old_store(path, old);
        gchar *counts = table_counts(path);
        MarkStore *stores[2];

        open_twice_at_once(path, stores);

        for (int i = 0; i < 2; i++) {
            assert_migrated_marks(stores[i], old);
            mark_store_close(stores[i]);
        }
        g_assert_cmpint(user_version(path), ==, 3);
        assert_backup(path, old->version, counts);

        g_free(counts);
        g_free(path);
    }
}

static void test_new_store_opens_twice_at_once(TestDir *t, gconstpointer data)
{
    (void)data;

    for (int round = 0; round < CONCURRENT_ROUNDS; round++) {
        gchar *path = g_strdup_printf("%s/%d.db", t->dir, round);
        MarkStore *stores[2];

        open_twice_at_once(path, stores);

        /* What one saves, the other loads */
        ViewerMarkManager *saved = empty_manager(4, 7);
        set_mark(saved, 4, 0, 41, 0.0, 3.25, 1.75, false, true, true);
        g_assert_true(mark_store_save(stores[0], URI_A, saved));
        ViewerMarkManager *loaded = load_found(stores[1], URI_A);
        assert_group_selection(loaded, 4, 7);
        assert_mark(loaded, 4, 0, 41, 0.0, 3.25, 1.75, false, true, true);
        assert_marks_set(loaded, "4:0");

        viewer_mark_manager_destroy(loaded);
        viewer_mark_manager_destroy(saved);
        mark_store_close(stores[0]);
        mark_store_close(stores[1]);
        g_assert_cmpint(user_version(path), ==, 3);
        g_free(path);
    }

    gchar *backups = files_ending_in(t->dir, ".bak");
    g_assert_cmpstr(backups, ==, "");
    g_free(backups);
}

static void test_wal_switch_waits_for_writer(TestDir *t, gconstpointer data)
{
    (void)data;
    mark_store_close(open_store(t->path));
    sqlite3 *db = raw_open(t->path);
    raw_exec(db, "PRAGMA journal_mode = DELETE;");
    raw_close(db);

    Writer writer = {.path = t->path};
    g_mutex_init(&writer.mutex);
    g_cond_init(&writer.cond);
    GThread *thread = g_thread_new("writer", write_for_a_while, &writer);
    g_mutex_lock(&writer.mutex);
    while (!writer.has_write_lock) {
        g_cond_wait(&writer.cond, &writer.mutex);
    }
    g_mutex_unlock(&writer.mutex);

    MarkStore *store = open_store(t->path);

    g_thread_join(thread);
    g_cond_clear(&writer.cond);
    g_mutex_clear(&writer.mutex);
    db = raw_open(t->path);
    gchar *journal_mode = raw_text(db, "PRAGMA journal_mode;");
    g_assert_cmpstr(journal_mode, ==, "wal");
    g_free(journal_mode);
    raw_close(db);
    mark_store_close(store);
}

static void test_current_store_ignores_writer(TestDir *t, gconstpointer data)
{
    (void)data;
    mark_store_close(open_store(t->path));

    /* Held until after the open, so an open that waited for it would fail */
    sqlite3 *writer = raw_open(t->path);
    raw_exec(writer, "BEGIN IMMEDIATE;");

    mark_store_close(open_store(t->path));

    raw_exec(writer, "COMMIT;");
    raw_close(writer);
}

static void test_non_sqlite_file_is_refused(TestDir *t, gconstpointer data)
{
    (void)data;
    gchar text[512];
    GError *error = NULL;

    for (gsize i = 0; i < sizeof text; i++) {
        text[i] = "Not a database, just some text.\n"[i % 32];
    }
    g_file_set_contents(t->path, text, sizeof text, &error);
    g_assert_no_error(error);
    GBytes *before = file_bytes(t->path);

    assert_open_fails(t->path);

    assert_file_unchanged(t->path, before);
    g_bytes_unref(before);
}

int main(int argc, char *argv[])
{
    g_test_init(&argc, &argv, NULL);

#define ADD_WITH(name, data, func) \
    g_test_add(name, TestDir, data, test_dir_set_up, func, \
        test_dir_tear_down)
#define ADD(name, func) ADD_WITH(name, NULL, func)

    ADD("/mark-store/save-then-load-gives-back-every-field",
        test_save_then_load_gives_back_every_field);
    ADD("/mark-store/unsaved-document-is-not-found",
        test_unsaved_document_is_not_found);
    ADD("/mark-store/second-save-replaces-first",
        test_second_save_replaces_first);
    ADD("/mark-store/documents-do-not-affect-each-other",
        test_documents_do_not_affect_each_other);
    ADD("/mark-store/saved-without-marks-loads-with-current-mark",
        test_saved_without_marks_loads_with_current_mark);
    ADD("/mark-store/bad-stored-values-come-back-cleaned",
        test_bad_stored_values_come_back_cleaned);
    ADD("/mark-store/failed-load-refuses-saves-until-closed",
        test_failed_load_refuses_saves_until_closed);
    ADD("/mark-store/failed-save-writes-nothing",
        test_failed_save_writes_nothing);
    g_test_add_func("/mark-store/null-store-keeps-nothing",
        test_null_store_keeps_nothing);
    ADD("/mark-store/marks-survive-reopening", test_marks_survive_reopening);
    ADD("/mark-store/untouched-first-mark-is-saved",
        test_untouched_first_mark_is_saved);

    ADD("/mark-store/two-processes/other-keeps-changed-mark",
        test_other_process_keeps_changed_mark);
    ADD("/mark-store/two-processes/clearing-mark-keeps-other-marks",
        test_clearing_mark_keeps_other_process_marks);
    ADD("/mark-store/two-processes/untouched-new-document-keeps-other-marks",
        test_untouched_new_document_keeps_other_process_marks);

    ADD("/mark-store/old-uri/marks-move-to-new-uri",
        test_marks_move_from_old_uri);
    ADD("/mark-store/old-uri/found-uri-ignores-old-uri",
        test_found_uri_ignores_old_uri);
    ADD("/mark-store/old-uri/failed-load-refuses-saves",
        test_failed_old_uri_load_refuses_saves);

    ADD("/mark-store/migration/v0/keeps-marks",
        test_v0_migration_keeps_marks);
    ADD("/mark-store/migration/v1/keeps-marks",
        test_v1_migration_keeps_marks);
    ADD_WITH("/mark-store/migration/v0/sets-user-version-3", &old_v0,
        test_migration_sets_user_version_3);
    ADD_WITH("/mark-store/migration/v1/sets-user-version-3", &old_v1,
        test_migration_sets_user_version_3);
    ADD_WITH("/mark-store/migration/v0/backs-up-old-file", &old_v0,
        test_migration_backs_up_old_file);
    ADD_WITH("/mark-store/migration/v1/backs-up-old-file", &old_v1,
        test_migration_backs_up_old_file);
    ADD_WITH("/mark-store/migration/v0/matches-new-schema", &old_v0,
        test_migration_matches_new_schema);
    ADD_WITH("/mark-store/migration/v1/matches-new-schema", &old_v1,
        test_migration_matches_new_schema);
    ADD_WITH("/mark-store/migration/v0/keeps-existing-backup", &old_v0,
        test_existing_backup_is_kept);
    ADD_WITH("/mark-store/migration/v1/keeps-existing-backup", &old_v1,
        test_existing_backup_is_kept);
    ADD("/mark-store/migration/failed-step-leaves-file",
        test_failed_migration_step_leaves_file);
    ADD("/mark-store/migration/v0/failed-step-leaves-file",
        test_failed_v0_migration_leaves_file);
    ADD("/mark-store/migration/newer-schema-is-refused",
        test_newer_schema_is_refused);
    ADD("/mark-store/migration/negative-schema-is-refused",
        test_negative_schema_is_refused);
    ADD("/mark-store/migration/interrupted-backup-is-replaced",
        test_interrupted_backup_is_replaced);
    ADD("/mark-store/migration/failed-backup-leaves-none",
        test_failed_backup_leaves_none);
    ADD("/mark-store/open/new-store-creates-folders",
        test_new_store_creates_folders);
    ADD_WITH("/mark-store/open/v0/twice-at-once", &old_v0,
        test_old_store_opens_twice_at_once);
    ADD_WITH("/mark-store/open/v1/twice-at-once", &old_v1,
        test_old_store_opens_twice_at_once);
    ADD("/mark-store/open/new-store-twice-at-once",
        test_new_store_opens_twice_at_once);
    ADD("/mark-store/open/wal-switch-waits-for-writer",
        test_wal_switch_waits_for_writer);
    ADD("/mark-store/open/current-store-ignores-writer",
        test_current_store_ignores_writer);
    ADD("/mark-store/open/non-sqlite-file-is-refused",
        test_non_sqlite_file_is_refused);

#undef ADD
#undef ADD_WITH

    return g_test_run();
}
