subdir('shader')
subdir('reshade')

imgui_src = [
    'imgui/imgui.cpp',
    'imgui/imgui_draw.cpp',
    'imgui/imgui_tables.cpp',
    'imgui/imgui_widgets.cpp',
    'imgui/backends/imgui_impl_vulkan.cpp',
]

overlay_src = [
    'overlay/imgui_overlay.cpp',
    'overlay/view_add_effects.cpp',
    'overlay/view_configs.cpp',
    'overlay/view_debug.cpp',
    'overlay/view_diagnostics.cpp',
    'overlay/view_settings.cpp',
    'overlay/view_shader_manager.cpp',
    'overlay/view_shader_test.cpp',
    'overlay/view_main.cpp',
    'overlay/params/field_editor.cpp',
    'overlay/params/fields/field_bool.cpp',
    'overlay/params/fields/field_float.cpp',
    'overlay/params/fields/field_floatvec.cpp',
    'overlay/params/fields/field_int.cpp',
    'overlay/params/fields/field_intvec.cpp',
    'overlay/params/fields/field_uint.cpp',
    'overlay/params/fields/field_uintvec.cpp',
]

vkBasalt_src = [
    'basalt.cpp',
    'buffer.cpp',
    'command_buffer.cpp',
    'config.cpp',
    'config_serializer.cpp',
    'settings_manager.cpp',
    'session_detector.cpp',
    'descriptor_set.cpp',
    'effects/effect.cpp',
    'effects/effect_registry.cpp',
    'effects/effect_reshade.cpp',
    'effects/effect_simple.cpp',
    'effects/effect_transfer.cpp',
    'effects/builtin/builtin_effects.cpp',
    'effects/builtin/effect_cas.cpp',
    'effects/builtin/effect_deband.cpp',
    'effects/builtin/effect_dls.cpp',
    'effects/builtin/effect_fxaa.cpp',
    'effects/builtin/effect_lut.cpp',
    'effects/builtin/effect_smaa.cpp',
    'reshade_parser.cpp',
    'fake_swapchain.cpp',
    'format.cpp',
    'framebuffer.cpp',
    'graphics_pipeline.cpp',
    'image.cpp',
    'image_view.cpp',
    'keyboard_input.cpp',
    'logger.cpp',
    'logical_swapchain.cpp',
   'lut_cube.cpp',
    'memory.cpp',
    'renderpass.cpp',
    'reshade_uniforms.cpp',
    'sampler.cpp',
    'shader.cpp',
    'stb_image.c',
    'stb_image_resize.c',
    'util.cpp',
    'vkdispatch.cpp',
]

x11_dep = dependency('x11')
xi_dep = dependency('xi')
xfixes_dep = dependency('xfixes', required: false)
dl_dep = meson.get_compiler('cpp').find_library('dl')

conf_paths = configuration_data()
conf_paths.set_quoted('SYSCONFDIR', join_paths(get_option('prefix'), get_option('sysconfdir')))
conf_paths.set_quoted('DATADIR', join_paths(get_option('prefix'), get_option('datadir')))

configure_file(output: 'config_paths.hpp',
               configuration : conf_paths)

# X11/X.h library contains many definitions (e.g. None)
# which conflicts with the rest codebase with with Meson --unity=on option
keyboard_input_x11_lib = static_library('keyboard_input_x11', 'keyboard_input_x11.cpp')
mouse_input_lib = static_library('mouse_input', 'mouse_input.cpp')
# F-007: kernel-evdev pointer capture for the overlay's virtual cursor while
# blocking (separate static library - same X11-header isolation pattern).
evdev_cursor_lib = static_library('evdev_cursor', 'evdev_cursor.cpp')

# F-006: X11 interpositions + input-blocking state live in their own preload
# library with NO Vulkan exports, so it can be merged into Steam's LD_PRELOAD
# (which also carries gameoverlayrenderer) without the swapchain-level
# conflicts seen with the combined library. Consumed by the layer through the
# weak C boundary in hooks_api.hpp / input_hook_control.hpp.
xcb_dep = dependency('xcb')
vkbasalt_hooks_lib = shared_library('vkbasalt-hooks',
    ['x11_hook.cpp', 'input_blocker.cpp', 'logger.cpp', 'logger_instance.cpp'],
    include_directories : [vkBasalt_include_path],
    cpp_args : ['-DVKBASALT_LOG_FILE_SUFFIX=".hooks"', '-DVKBASALT_LOG_FILE_APPEND'],
    dependencies : [x11_dep, xcb_dep, dl_dep],
    # --no-as-needed: this library only DEFINES interpositions and never calls
    # Xlib/xcb directly, so --as-needed would drop the X11/xcb dependencies.
    # They must stay in DT_NEEDED: as RTLD_GLOBAL preload dependencies they pin
    # libX11/libxcb into the global scope before any Vulkan loader dlopen, which
    # the dlsym(RTLD_NEXT) resolution inside the hooks depends on (F-006).
    link_args : ['-Wl,--no-as-needed'],
    gnu_symbol_visibility: 'hidden',
    install : true,
    install_dir : lib_dir)

imgui_inc = include_directories('imgui')
overlay_inc = include_directories('overlay')
effects_inc = include_directories('effects')
effects_builtin_inc = include_directories('effects/builtin')
effects_params_inc = include_directories('effects/params')

shared_library(meson.project_name().to_lower(),
    vkBasalt_src, overlay_src, imgui_src, shader_include,
    link_with: [keyboard_input_x11_lib, mouse_input_lib, evdev_cursor_lib],
    include_directories : [vkBasalt_include_path, imgui_inc, overlay_inc, effects_inc, effects_builtin_inc, effects_params_inc],
    cpp_args : ['-DIMGUI_IMPL_VULKAN_NO_PROTOTYPES'],
    dependencies : [x11_dep, xi_dep, xfixes_dep, reshade_dep, dl_dep],
    gnu_symbol_visibility: 'hidden',
    install : true,
    install_dir : lib_dir)
