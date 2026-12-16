ddraw_res = wrc_generator.process('version.rc')

ddraw_src = [
  'd3d7_device.cpp',
  'd3d7_interface.cpp',
  'ddraw_clipper.cpp',
  'ddraw_format.cpp',
  'ddraw_fvf.cpp',
  'ddraw_interface.cpp',
  'ddraw_main.cpp',
  'ddraw_palette.cpp',
  'ddraw_present.cpp',
  'ddraw_surface.cpp',
  'ddraw_surface_iface.cpp',
]

ddraw_dll = shared_library('ddraw', ddraw_src, ddraw_res,
  dependencies        : [ lib_d3d9, lib_gdi32, util_dep ],
  include_directories : dxvk_include_path,
  install             : true,
  vs_module_defs      : 'ddraw.def',
  kwargs              : dxvk_so_version,
)
