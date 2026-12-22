#include <glib.h>
#include <glib/gstdio.h>
#include <locale.h>
#include <stdlib.h>
#include <unistd.h>

#include "config.h"
#include "project_config.h"

static Config *load(const gchar *text)
{
    GError *error = NULL;
    gchar *dir = g_build_filename(g_get_user_config_dir(), APP_NAME_STR,
        NULL);
    gchar *path = g_build_filename(dir, "config.toml", NULL);

    g_assert_cmpint(g_mkdir_with_parents(dir, 0700), ==, 0);
    g_file_set_contents(path, text, -1, &error);
    g_assert_no_error(error);
    g_free(path);
    g_free(dir);

    Config *config = config_new();
    config_load(config);

    return config;
}

static void unload(Config *config)
{
    config_destroy(config);
    free(config);
}

static void assert_steps(const gchar *value, int steps)
{
    gchar *text = g_strdup_printf("[Settings]\nsteps = %s\n", value);
    Config *config = load(text);

    g_assert_cmpint(config->steps, ==, steps);

    unload(config);
    g_free(text);
}

static void test_steps_that_fit_an_int_are_used(void)
{
    assert_steps("1", 1);
    assert_steps("2147483647", G_MAXINT);
}

static void test_steps_beyond_an_int_use_the_default(void)
{
    assert_steps("4294967297", 15);
    assert_steps("-2147483649", 15);
    assert_steps("9223372036854775807", 15);
}

static void test_scales_parse_in_a_comma_decimal_locale(void)
{
    gchar *saved = g_strdup(setlocale(LC_NUMERIC, NULL));

    if (!setlocale(LC_NUMERIC, "de_DE.UTF-8")) {
        g_free(saved);
        g_test_skip("de_DE.UTF-8 is not installed");
        return;
    }

    Config *config = load("[Settings]\ndefault_scale = 1.5\n"
                          "min_scale = 0.5\nscale_step = 0.25\n");

    g_assert_cmpfloat(config->default_scale, ==, 1.5);
    g_assert_cmpfloat(config->min_scale, ==, 0.5);
    g_assert_cmpfloat(config->scale_step, ==, 0.25);

    unload(config);
    setlocale(LC_NUMERIC, saved);
    g_free(saved);
}

static void test_unreadable_file_is_reported(void)
{
    if (g_test_subprocess()) {
        Config *config = load("[Settings]\nsteps = 30\n");
        unload(config);

        gchar *path = g_build_filename(g_get_user_config_dir(), APP_NAME_STR,
            "config.toml", NULL);
        g_assert_cmpint(g_chmod(path, 0), ==, 0);
        g_free(path);

        config = config_new();
        config_load(config);
        g_assert_cmpint(config->steps, ==, 15);
        unload(config);
        return;
    }

    if (geteuid() == 0) {
        g_test_skip("root can read a file with mode 000");
        return;
    }

    g_test_trap_subprocess(NULL, 0, G_TEST_SUBPROCESS_DEFAULT);
    g_test_trap_assert_passed();
    g_test_trap_assert_stderr("*config.toml*Permission denied*");
}

static void test_missing_file_is_silent(void)
{
    if (g_test_subprocess()) {
        Config *config = config_new();
        config_load(config);
        g_assert_cmpint(config->steps, ==, 15);
        unload(config);
        return;
    }

    g_test_trap_subprocess(NULL, 0, G_TEST_SUBPROCESS_DEFAULT);
    g_test_trap_assert_passed();
    g_test_trap_assert_stderr("");
}

int main(int argc, char *argv[])
{
    g_test_init(&argc, &argv, G_TEST_OPTION_ISOLATE_DIRS, NULL);

    g_test_add_func("/config/steps/that-fit-an-int-are-used",
        test_steps_that_fit_an_int_are_used);
    g_test_add_func("/config/steps/beyond-an-int-use-the-default",
        test_steps_beyond_an_int_use_the_default);
    g_test_add_func("/config/scales/parse-in-a-comma-decimal-locale",
        test_scales_parse_in_a_comma_decimal_locale);
    g_test_add_func("/config/file/unreadable-is-reported",
        test_unreadable_file_is_reported);
    g_test_add_func("/config/file/missing-is-silent",
        test_missing_file_is_silent);

    return g_test_run();
}
