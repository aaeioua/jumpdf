# Release builds define G_DISABLE_ASSERT, under which g_test_init() exits
# instead of running anything. Undefine it for test code so tests run in
# every build type.
test_c_args = ['-UG_DISABLE_ASSERT']

glib_dep = dependency('glib-2.0', include_type : 'system')

foreach name : ['config', 'mark_store']
    test(name.replace('_', '-'),
            executable(name.replace('_', '-') + '-test', name + '_test.c',
                c_args : test_c_args,
                dependencies : [jumpdf_dep, glib_dep]),
            suite : 'unit', protocol : 'tap')
endforeach
