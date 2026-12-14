# Release builds define G_DISABLE_ASSERT, under which g_test_init() exits
# instead of running anything. Undefine it for test code so tests run in
# every build type.
test_c_args = ['-UG_DISABLE_ASSERT']

glib_dep = dependency('glib-2.0', include_type : 'system')

mark_store_test = executable('mark-store-test', 'mark_store_test.c',
        c_args : test_c_args,
        dependencies : [jumpdf_dep, glib_dep])
test('mark-store', mark_store_test, suite : 'unit', protocol : 'tap')
