project('imgui', 'cpp', default_options: ['cpp_std=c++11'])

imgui_sources = files(
  'imgui.cpp',
  'imgui_draw.cpp',
  'imgui_tables.cpp',
  'imgui_widgets.cpp',
  'backends/imgui_impl_sdl2.cpp',
  'backends/imgui_impl_sdlrenderer2.cpp',
)

imgui_dep = declare_dependency(
  sources: imgui_sources,
  include_directories: include_directories('.', 'backends'),
)
