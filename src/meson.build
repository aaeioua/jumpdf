lib_sources = [
    'config.c',
    'toml.c',
    'utils.c',
    'app.c',
    'window.c',
    'window_state.c',
    'statusline.c',
    'outline_panel.c',
    'statusline_layout.c',
    'statusline_format.c',
    'mark_store.c',
    'open_documents.c',
    'viewer.c',
    'renderer.c',
    'page_image.c',
    'input.c',
    'keymap.c',
    'document_version.c',
    'document.c',
    'viewer_cursor.c',
    'viewport.c',
    'search.c',
    'page_links.c',
    'viewer_mark_group.c',
    'viewer_mark_manager.c',
]

conf_data = configuration_data()
conf_data.set('app_name', app_name)
conf_data.set('app_id', app_id)
conf_data.set('app_version', app_version)
configure_file(input : 'project_config.h.in',
           output : 'project_config.h',
           configuration : conf_data)

# Everything but main.c, so that tests link the code the app runs
jumpdf_core = static_library('jumpdf_core',
       sources : lib_sources,
       dependencies : deps)

jumpdf_dep = declare_dependency(
       link_with : jumpdf_core,
       include_directories : include_directories('.'),
       dependencies : deps)

executable(app_name,
       sources : 'main.c',
       dependencies : jumpdf_dep,
       install : true)
