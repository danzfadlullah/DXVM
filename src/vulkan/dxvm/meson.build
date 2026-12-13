dxvm_icd = custom_target(
  'dxvm_icd',
  input: [vk_icd_gen, vk_api_xml],
  output: 'wrapper_icd.@0@.json'.format(host_machine.cpu()),
  command: [
    prog_python,
    '@INPUT0@',
    '--api-version', '1.3',
    '--xml', '@INPUT1@',
    '--icd-lib-path', join_paths(get_option('prefix'), get_option('libdir')),
    '--icd-filename', 'libvulkan_wrapper.so',
    '--sizeof-pointer', sizeof_pointer,
    '--out', '@OUTPUT@',
  ],
  build_by_default: true,
  install_dir: with_vulkan_icd_dir,
  install: true,
)

dxvm_print_stubs = custom_target(
  'dxvm_print_stubs',
  input: [files('gen_print_stubs.py'), vk_api_xml],
  output: 'dxvm_print_stubs.h',
  command: [prog_python, '@INPUT0@', '--xml', '@INPUT1@', '--out', '@OUTPUT@'],
)

dxvm_entrypoints = custom_target(
  'dxvm_entrypoints',
  input: [vk_entrypoints_gen, vk_api_xml],
  output: ['dxvm_entrypoints.h', 'dxvm_entrypoints.c'],
  command: [
    prog_python,
    '@INPUT0@',
    '--xml', '@INPUT1@',
    '--proto',
    '--weak',
    vulkan_gen_beta_arg,
    '--out-h', '@OUTPUT0@',
    '--out-c', '@OUTPUT1@',
    '--prefix', 'dxvm',
  ],
  depend_files: vk_entrypoints_gen_depend_files,
)

dxvm_trampolines_gen = files('vk_dxvm_trampolines_gen.py')

dxvm_trampolines = custom_target(
  'dxvm_trampolines',
  input: [dxvm_trampolines_gen, vk_api_xml],
  output: ['dxvm_trampolines.c', 'dxvm_trampolines.h'],
  command: [
    prog_python,
    '@INPUT0@',
    '--xml', '@INPUT1@',
    '--out-c', '@OUTPUT0@',
    '--out-h', '@OUTPUT1@',
    '--beta', with_vulkan_beta.to_string(),
  ],
  depend_files: vk_dispatch_trampolines_gen_depend_files + files('vk_entrypoints.py'),
)

dxvm_features_gen = files('vk_dxvm_features_gen.py')

dxvm_features = custom_target(
  'vk_dxvm_features',
  input: [dxvm_features_gen, vk_api_xml],
  output: ['dxvm_features.c'],
  command: [
    prog_python,
    '@INPUT0@',
    '--xml', '@INPUT1@',
    '--out-c', '@OUTPUT0@',
    '--beta', with_vulkan_beta.to_string(),
  ],
  depend_files: vk_physical_device_features_gen_depend_files,
)

unwrapper_gen = files('vk_unwrapper_gen.py')

unwrappers = custom_target(
  'vk_unwrappers',
  input: [unwrapper_gen, vk_api_xml, files('vk_unwrapper.c.mako'), files('vk_unwrapper.h.mako')],

  output: ['vk_unwrappers.c', 'vk_unwrappers.h'],
  command: [
    prog_python,
    '@INPUT0@',
    '--xml', '@INPUT1@',
    '--out-c', '@OUTPUT0@',
    '--out-h', '@OUTPUT1@',
    '--in-c', '@INPUT2@',
    '--in-h', '@INPUT3@',
    # vulkan_gen_beta_arg,
  ],
  depend_files: vk_physical_device_features_gen_depend_files,
)


# adrenotools_subproj = subproject('libadrenotools')

#adrenotools_dep = declare_dependency(
#  include_directories: adrenotools_subproj.get_variable('adrenotools_inc'),
#  link_with: adrenotools_subproj.get_variable('adrenotools_lib'),
#)


dxvm_files = files(
  'dxvm_device.c',
  'dxvm_compat.c',
  'dxvm_host_stubs.c',
  'dxvm_device_memory.c',
  'dxvm_instance.c',
  'dxvm_physical_device.c',
  'dxvm_image.c',
  'dxvm_log.c',
  'dxvm_debug.c',
  'dxvm_present.c',
  'dxvm_semaphore.c',
  'dxvm_objects.c',
  'spirv_edit.cpp',
  'graphics_env_hooks.cpp',
  'artifacts.cpp',
  'bcdec.c',
  'dxvm_astc.cpp',
)

dxvm_deps = [
  idep_vulkan_runtime,
  idep_vulkan_util,
#  adrenotools_dep,
  idep_vulkan_wsi,
  dep_android,
]

s3tc = custom_target(
  's3tc.spv.h',
  input : [files('s3tc.comp')],
  output : 's3tc.spv.h',
  command : [
      prog_glslang, '-V', '-S', 'comp', '-x', '--nan-clamp', '-Os', '-o', '@OUTPUT@', '@INPUT@',
      glslang_quiet, glslang_depfile,
  ],
  depfile : 's3tc.spv.h.d',
)
bc6 = custom_target(
  'bc6.spv.h',
  input : [files('bc6.comp')],
  output : 'bc6.spv.h',
  command : [
      prog_glslang, '-V', '-S', 'comp', '-x', '--nan-clamp', '-Os', '-o', '@OUTPUT@', '@INPUT@',
      glslang_quiet, glslang_depfile,
  ],
  depfile : 'bc6.spv.h.d',
)
bc7 = custom_target(
  'bc7.spv.h',
  input : [files('bc7.comp')],
  output : 'bc7.spv.h',
  command : [
      prog_glslang, '-V', '-S', 'comp', '-x', '--nan-clamp', '-Os', '-o', '@OUTPUT@', '@INPUT@',
      glslang_quiet, glslang_depfile,
  ],
  depfile : 'bc7.spv.h.d',
)


s3tc_iv = custom_target(
  's3tc_iv.spv.h',
  input : [files('s3tc.comp')],
  output : 's3tc_iv.spv.h',
  command : [
      prog_glslang, '-V', '-S', 'comp', '-DUSE_IMAGE_VIEW_OUTPUT', '-x', '--nan-clamp', '-Os', '-o', '@OUTPUT@', '@INPUT@',
      glslang_quiet, glslang_depfile,
  ],
  depfile : 's3tc_iv.spv.h.d',
)
bc6_iv = custom_target(
  'bc6_iv.spv.h',
  input : [files('bc6.comp')],
  output : 'bc6_iv.spv.h',
  command : [
      prog_glslang, '-V', '-S', 'comp', '-DUSE_IMAGE_VIEW_OUTPUT', '-x', '--nan-clamp', '-Os', '-o', '@OUTPUT@', '@INPUT@',
      glslang_quiet, glslang_depfile,
  ],
  depfile : 'bc6_iv.spv.h.d',
)
bc7_iv = custom_target(
  'bc7_iv.spv.h',
  input : [files('bc7.comp')],
  output : 'bc7_iv.spv.h',
  command : [
      prog_glslang, '-V', '-S', 'comp', '-DUSE_IMAGE_VIEW_OUTPUT', '-x', '--nan-clamp', '-Os', '-o', '@OUTPUT@', '@INPUT@',
      glslang_quiet, glslang_depfile,
  ],
  depfile : 'bc7_iv.spv.h.d',
)

# Prefer the statically linked tools shipped by Termux in src/vulkan/dxvm/lib,
# then fall back to the system installation (desktop/CI builds).
spirv_tools_lib_dir = meson.current_source_dir() / 'lib'
spirv_tools_libs = []
foreach spirv_tools_name : ['SPIRV-Tools-opt', 'SPIRV-Tools-link', 'SPIRV-Tools-diff', 'SPIRV-Tools']
  lib = cpp.find_library(spirv_tools_name,
                         dirs: [spirv_tools_lib_dir],
                         static: true,
                         required: false)
  if not lib.found()
    lib = cpp.find_library(spirv_tools_name, required: true)
  endif
  spirv_tools_libs += lib
endforeach
spirv_tools_inc = include_directories('include')

spirv_tools_deps = declare_dependency(
  dependencies: spirv_tools_libs,
  include_directories: spirv_tools_inc,
)


# Basis Universal transcoder (vendored subset from v2_50)
basisu_inc = include_directories('third_party/basisu')
basisu_files = files(
  'third_party/basisu/basisu_transcoder.cpp',
)
dxvm_basisu = static_library(
  'dxvm_basisu',
  basisu_files,
  include_directories: [basisu_inc],
  c_args: [
    '-DBASISD_SUPPORT_KTX2=0',
    '-DBASISD_SUPPORT_KTX2_ZSTD=0',
    '-fno-strict-aliasing',
  ],
  cpp_args: [
    '-DBASISD_SUPPORT_KTX2=0',
    '-DBASISD_SUPPORT_KTX2_ZSTD=0',
    '-fno-strict-aliasing',
  ],
)


libvulkan_dxvm = shared_library(
  'vulkan_wrapper',
  [dxvm_entrypoints, dxvm_print_stubs, dxvm_trampolines, dxvm_features, dxvm_files, unwrappers, s3tc, bc6, bc7, s3tc_iv, bc6_iv, bc7_iv],
  include_directories: [
    inc_include,
    inc_src,
  ],
  c_args: ['-DVK_ENTRY_USE_WEAK'],
  cpp_args: ['-DVK_ENTRY_USE_WEAK'] + (get_option('dxvm-patched-spirv-tools') ? ['-DDXVM_USE_PATCHED_SPIRV_TOOLS'] : []),
  # XCB/X11 symbols are resolved from the imagefs at runtime; the linker stubs
  # must still be recorded as DT_NEEDED entries.
  link_args: ['-Wl,--no-as-needed', '-L/tmp/opencode/x11-stubs', '-l:libxcb-sync.so'],
  link_with: [dxvm_basisu],
  dependencies: [dxvm_deps, vulkan_wsi_deps, spirv_tools_deps],
  gnu_symbol_visibility: 'hidden',
  install: true,
)
