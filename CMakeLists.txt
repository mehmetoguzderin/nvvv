cmake_minimum_required(VERSION 3.28)

project(
  NVVV
  VERSION 0.1.0
  DESCRIPTION "Production-quality, security-first C++20 skeleton with CMake presets + vcpkg + Clang tooling"
  LANGUAGES CXX
)

# ---- Language / Standard -----------------------------------------------------

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# ---- Options ----------------------------------------------------------------

option(PROJECT_ENABLE_WARNINGS "Enable strict compiler warnings for project sources." ON)
option(PROJECT_WARNINGS_AS_ERRORS "Treat compiler warnings as errors for project sources (Werror/WX)." OFF)

option(PROJECT_ENABLE_CLANG_TIDY "Run clang-tidy during the build for project sources (auto-detected)." OFF)

option(PROJECT_ENABLE_HARDENING "Enable best-effort security hardening flags (stack protector, relro/now, etc.)." ON)
option(PROJECT_ENABLE_IPO "Enable best-effort IPO/LTO for release builds when supported." OFF)

option(PROJECT_ENABLE_FRAME_POINTERS "Keep frame pointers for better stack traces / profiling (best-effort)." ON)

option(PROJECT_ENABLE_STDLIB_HARDENING
  "Enable best-effort standard library hardening (_LIBCPP_HARDENING_MODE / _GLIBCXX_ASSERTIONS when available)."
  ON
)

option(PROJECT_ENABLE_TRIVIAL_AUTO_VAR_INIT
  "Enable Clang -ftrivial-auto-var-init=pattern (best-effort; useful for finding uninitialized reads)."
  OFF
)

option(PROJECT_ENABLE_ASAN "Enable AddressSanitizer (best-effort)." OFF)
option(PROJECT_ENABLE_UBSAN "Enable UndefinedBehaviorSanitizer (best-effort)." OFF)
option(PROJECT_ENABLE_TSAN "Enable ThreadSanitizer (best-effort; disabled on Windows)." OFF)

# ---- Dependencies (vcpkg manifest mode) -------------------------------------

find_package(SDL3 CONFIG REQUIRED)
find_package(volk CONFIG REQUIRED)
find_package(glm CONFIG REQUIRED)

# ---- ImGui (to ensure VK_NO_PROTOTYPES + Volk without linking Vulkan) --

add_library(imgui_thirdparty STATIC
  "${PROJECT_SOURCE_DIR}/external/imgui/imgui.cpp"
  "${PROJECT_SOURCE_DIR}/external/imgui/imgui_draw.cpp"
  "${PROJECT_SOURCE_DIR}/external/imgui/imgui_tables.cpp"
  "${PROJECT_SOURCE_DIR}/external/imgui/imgui_widgets.cpp"
  "${PROJECT_SOURCE_DIR}/external/imgui/imgui_demo.cpp"

  "${PROJECT_SOURCE_DIR}/external/imgui/backends/imgui_impl_sdl3.cpp"
  "${PROJECT_SOURCE_DIR}/external/imgui/backends/imgui_impl_vulkan.cpp"
)

add_library(imgui::imgui ALIAS imgui_thirdparty)

target_include_directories(imgui_thirdparty SYSTEM PUBLIC
  "${PROJECT_SOURCE_DIR}/external/imgui"
  "${PROJECT_SOURCE_DIR}/external/imgui/backends"
)

target_compile_definitions(imgui_thirdparty PUBLIC
  VK_NO_PROTOTYPES
  IMGUI_IMPL_VULKAN_USE_VOLK
  IMGUI_IMPL_VULKAN_NO_PROTOTYPES
)

target_link_libraries(imgui_thirdparty PUBLIC
  SDL3::SDL3
  volk::volk
)

# ---- Shader compilation (Slang -> SPIR-V) ------------------------------------

set(SHADERS_SRC_DIR "${PROJECT_SOURCE_DIR}/shaders")
set(SHADERS_BIN_DIR "${PROJECT_BINARY_DIR}/shaders")
set(SHADER_MAIN_SLANG "${SHADERS_SRC_DIR}/main.slang")
set(SHADER_TASK_SPV "${SHADERS_BIN_DIR}/main.task.spv")
set(SHADER_MESH_SPV "${SHADERS_BIN_DIR}/main.mesh.spv")
set(SHADER_FRAG_SPV "${SHADERS_BIN_DIR}/main.frag.spv")

set(_slangc_hints "")
if(DEFINED VCPKG_INSTALLED_DIR AND DEFINED VCPKG_TARGET_TRIPLET)
  list(APPEND _slangc_hints
    "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/tools/shader-slang"
    "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/tools/shader-slang/bin"
    "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/bin"
  )
endif()

find_program(SLANGC_EXECUTABLE NAMES slangc slangc.exe HINTS ${_slangc_hints})
if(NOT SLANGC_EXECUTABLE)
  message(FATAL_ERROR "slangc not found. Ensure vcpkg dependency 'shader-slang' is installed and try again.")
endif()

add_custom_command(
  OUTPUT "${SHADER_TASK_SPV}"
  COMMAND "${CMAKE_COMMAND}" -E make_directory "${SHADERS_BIN_DIR}"
  COMMAND "${SLANGC_EXECUTABLE}"
          "${SHADER_MAIN_SLANG}"
          -target spirv
          -profile sm_6_6
          -entry taskMain
          -I "${CMAKE_SOURCE_DIR}/external/openvdb/nanovdb"
          -D PNANOVDB_HLSL=1
          -D PNANOVDB_HDDA=1
          -o "${SHADER_TASK_SPV}"
  DEPENDS "${SHADER_MAIN_SLANG}"
  VERBATIM
)

add_custom_command(
  OUTPUT "${SHADER_MESH_SPV}"
  COMMAND "${CMAKE_COMMAND}" -E make_directory "${SHADERS_BIN_DIR}"
  COMMAND "${SLANGC_EXECUTABLE}"
          "${SHADER_MAIN_SLANG}"
          -target spirv
          -profile sm_6_6
          -entry meshMain
          -I "${CMAKE_SOURCE_DIR}/external/openvdb/nanovdb"
          -D PNANOVDB_HLSL=1
          -D PNANOVDB_HDDA=1
          -o "${SHADER_MESH_SPV}"
  DEPENDS "${SHADER_MAIN_SLANG}"
  VERBATIM
)

add_custom_command(
  OUTPUT "${SHADER_FRAG_SPV}"
  COMMAND "${CMAKE_COMMAND}" -E make_directory "${SHADERS_BIN_DIR}"
  COMMAND "${SLANGC_EXECUTABLE}"
          "${SHADER_MAIN_SLANG}"
          -target spirv
          -profile sm_6_6
          -entry fragmentMain
          -I "${CMAKE_SOURCE_DIR}/external/openvdb/nanovdb"
          -D PNANOVDB_HLSL=1
          -D PNANOVDB_HDDA=1
          -o "${SHADER_FRAG_SPV}"
  DEPENDS "${SHADER_MAIN_SLANG}"
  VERBATIM
)

add_custom_target(compile_shaders ALL DEPENDS
  "${SHADER_TASK_SPV}"
  "${SHADER_MESH_SPV}"
  "${SHADER_FRAG_SPV}"
)

# ---- Target -----------------------------------------------------------------

add_executable(nvvv)
target_sources(nvvv PRIVATE src/main.cpp)

target_include_directories(nvvv SYSTEM PRIVATE
  "${CMAKE_SOURCE_DIR}/external/openvdb/nanovdb"
)

target_compile_features(nvvv PRIVATE cxx_std_20)

target_compile_definitions(nvvv PRIVATE
  $<$<PLATFORM_ID:Windows>:NOMINMAX>
  $<$<PLATFORM_ID:Windows>:WIN32_LEAN_AND_MEAN>

  VK_NO_PROTOTYPES
  IMGUI_IMPL_VULKAN_USE_VOLK
  IMGUI_IMPL_VULKAN_NO_PROTOTYPES

  GLM_FORCE_RADIANS
  GLM_FORCE_DEPTH_ZERO_TO_ONE
)

target_link_libraries(nvvv PRIVATE
  SDL3::SDL3
  volk::volk
  imgui::imgui
  glm::glm
)

if(UNIX AND NOT APPLE)
  target_link_libraries(nvvv PRIVATE ${CMAKE_DL_LIBS})
endif()

add_dependencies(nvvv compile_shaders)

add_custom_command(
  TARGET nvvv POST_BUILD
  COMMAND "${CMAKE_COMMAND}" -E make_directory "$<TARGET_FILE_DIR:nvvv>/shaders"
  COMMAND "${CMAKE_COMMAND}" -E copy_if_different
          "${SHADER_TASK_SPV}"
          "$<TARGET_FILE_DIR:nvvv>/shaders/main.task.spv"
  COMMAND "${CMAKE_COMMAND}" -E copy_if_different
          "${SHADER_MESH_SPV}"
          "$<TARGET_FILE_DIR:nvvv>/shaders/main.mesh.spv"
  COMMAND "${CMAKE_COMMAND}" -E copy_if_different
          "${SHADER_FRAG_SPV}"
          "$<TARGET_FILE_DIR:nvvv>/shaders/main.frag.spv"
  COMMAND "${CMAKE_COMMAND}" -E copy_if_different
          "${SHADER_MAIN_SLANG}"
          "$<TARGET_FILE_DIR:nvvv>/shaders/main.slang"
  VERBATIM
)

# ---- Helpers ----------------------------------------------------------------

include(CheckCXXCompilerFlag)
include(CheckCXXSourceCompiles)
include(CheckLinkerFlag)
include(CheckIPOSupported)

function(project_add_cxx_flag_if_supported target flag)
  string(MAKE_C_IDENTIFIER "${flag}" flag_id)
  set(var "HAVE_CXX_FLAG_${flag_id}")
  check_cxx_compiler_flag("${flag}" "${var}")
  if(${var})
    target_compile_options("${target}" PRIVATE "${flag}")
  endif()
endfunction()

function(project_add_link_flag_if_supported target flag)
  string(MAKE_C_IDENTIFIER "${flag}" flag_id)
  set(var "HAVE_LINK_FLAG_${flag_id}")
  check_linker_flag(CXX "${flag}" "${var}")
  if(${var})
    target_link_options("${target}" PRIVATE "${flag}")
  endif()
endfunction()

function(project_mark_deps_includes_as_system consumer)
  foreach(dep IN LISTS ARGN)
    if(TARGET "${dep}")
      get_target_property(incs "${dep}" INTERFACE_INCLUDE_DIRECTORIES)
      if(incs AND NOT incs STREQUAL "incs-NOTFOUND")
        target_include_directories("${consumer}" SYSTEM BEFORE PRIVATE ${incs})
      endif()
    endif()
  endforeach()
endfunction()

function(project_enable_warnings target)
  if(NOT PROJECT_ENABLE_WARNINGS)
    return()
  endif()

  if(MSVC)
    target_compile_options("${target}" PRIVATE
      /W4
      /permissive-
      /Zc:__cplusplus
      /Zc:preprocessor
      /EHsc
      /utf-8
      /w14242
      /w14254
      /w14263
      /w14265
      /w14287
      /w14296
      /w14311
      /w14545
      /w14546
      /w14547
      /w14549
      /w14555
      /w14619
      /w14640
      /w14826
      /w14928
    )

    if(PROJECT_WARNINGS_AS_ERRORS)
      target_compile_options("${target}" PRIVATE /WX)
    endif()
  else()
    target_compile_options("${target}" PRIVATE
      -Wall
      -Wextra
      -Wpedantic
      -Wcast-align
      -Wcast-qual
      -Wconversion
      -Wsign-conversion
      -Wshadow
      -Wnon-virtual-dtor
      -Wold-style-cast
      -Woverloaded-virtual
      -Wdouble-promotion
      -Wformat=2
      -Wimplicit-fallthrough
      -Wnull-dereference
      -Wundef
      -Wextra-semi
    )

    if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
      target_compile_options("${target}" PRIVATE
        -Wduplicated-cond
        -Wduplicated-branches
        -Wlogical-op
        -Wmisleading-indentation
        -Wuseless-cast
      )
    endif()

    if(PROJECT_WARNINGS_AS_ERRORS)
      target_compile_options("${target}" PRIVATE -Werror)
    endif()
  endif()
endfunction()

project_enable_warnings(nvvv)

project_mark_deps_includes_as_system(nvvv SDL3::SDL3 volk::volk imgui_thirdparty glm::glm)

if(DEFINED VCPKG_INSTALLED_DIR AND DEFINED VCPKG_TARGET_TRIPLET)
  set(_vcpkg_inc "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/include")
  if(EXISTS "${_vcpkg_inc}")
    target_include_directories(nvvv SYSTEM BEFORE PRIVATE "${_vcpkg_inc}")
  endif()
endif()

if(PROJECT_ENABLE_FRAME_POINTERS)
  if(MSVC)
    project_add_cxx_flag_if_supported(nvvv "/Oy-")
  else()
    project_add_cxx_flag_if_supported(nvvv "-fno-omit-frame-pointer")
    project_add_cxx_flag_if_supported(nvvv "-fno-optimize-sibling-calls")
  endif()
endif()

if(PROJECT_ENABLE_STDLIB_HARDENING)
  check_cxx_source_compiles([=[
    #include <cstddef>
    #ifdef _LIBCPP_VERSION
    int main() { return 0; }
    #else
    #error not libc++
    #endif
  ]=] PROJECT_USING_LIBCXX)

  check_cxx_source_compiles([=[
    #include <cstddef>
    #ifdef __GLIBCXX__
    int main() { return 0; }
    #else
    #error not libstdc++
    #endif
  ]=] PROJECT_USING_LIBSTDCXX)

  if(PROJECT_USING_LIBCXX)
    check_cxx_source_compiles([=[
      #include <vector>
      #ifndef _LIBCPP_HARDENING_MODE_FAST
      #error no hardening mode macros
      #endif
      int main() { return 0; }
    ]=] PROJECT_LIBCXX_HAS_HARDENING_MODES)

    if(PROJECT_LIBCXX_HAS_HARDENING_MODES)
      set(_libcpp_mode "_LIBCPP_HARDENING_MODE_FAST")
      if(PROJECT_ENABLE_ASAN OR PROJECT_ENABLE_UBSAN OR PROJECT_ENABLE_TSAN)
        set(_libcpp_mode "_LIBCPP_HARDENING_MODE_EXTENSIVE")
      endif()

      target_compile_definitions(nvvv PRIVATE
        _LIBCPP_HARDENING_MODE=${_libcpp_mode}
      )
    endif()
  elseif(PROJECT_USING_LIBSTDCXX)
    target_compile_definitions(nvvv PRIVATE _GLIBCXX_ASSERTIONS)
  endif()
endif()

if(PROJECT_ENABLE_HARDENING)
  if(MSVC)
    project_add_cxx_flag_if_supported(nvvv "/sdl")
    project_add_cxx_flag_if_supported(nvvv "/GS")
    project_add_link_flag_if_supported(nvvv "/guard:cf")
  else()
    project_add_cxx_flag_if_supported(nvvv "-fstack-protector-strong")
    project_add_cxx_flag_if_supported(nvvv "-fstack-clash-protection")
    project_add_cxx_flag_if_supported(nvvv "-fcf-protection=full")

    target_compile_definitions(nvvv PRIVATE
      $<$<NOT:$<CONFIG:Debug>>:_FORTIFY_SOURCE=2>
    )

    project_add_link_flag_if_supported(nvvv "-Wl,-z,relro")
    project_add_link_flag_if_supported(nvvv "-Wl,-z,now")
    project_add_link_flag_if_supported(nvvv "-Wl,-z,noexecstack")
  endif()
endif()

if(WIN32 AND PROJECT_ENABLE_TSAN)
  message(STATUS "ThreadSanitizer requested, but it is disabled on Windows by this project (best-effort).")
  set(PROJECT_ENABLE_TSAN OFF CACHE BOOL "" FORCE)
endif()

if(PROJECT_ENABLE_TSAN AND (PROJECT_ENABLE_ASAN OR PROJECT_ENABLE_UBSAN))
  message(FATAL_ERROR "TSan cannot be combined with ASan/UBSan in this project.")
endif()

function(project_enable_sanitizers target)
  if(NOT (PROJECT_ENABLE_ASAN OR PROJECT_ENABLE_UBSAN OR PROJECT_ENABLE_TSAN))
    return()
  endif()

  if(MSVC)
    if(PROJECT_ENABLE_ASAN)
      project_add_cxx_flag_if_supported("${target}" "/fsanitize=address")
      project_add_link_flag_if_supported("${target}" "/fsanitize=address")
    endif()

    if(PROJECT_ENABLE_UBSAN)
      message(STATUS "UBSan requested, but not supported with MSVC-like toolchains; skipping UBSan.")
    endif()
    return()
  endif()

  set(_sani "")
  if(PROJECT_ENABLE_ASAN)
    list(APPEND _sani "address")
  endif()
  if(PROJECT_ENABLE_UBSAN)
    list(APPEND _sani "undefined")
  endif()
  if(PROJECT_ENABLE_TSAN)
    list(APPEND _sani "thread")
  endif()

  list(JOIN _sani "," _sani_csv)

  target_compile_options("${target}" PRIVATE
    "-fsanitize=${_sani_csv}"
  )
  target_link_options("${target}" PRIVATE
    "-fsanitize=${_sani_csv}"
  )

  project_add_cxx_flag_if_supported("${target}" "-fno-omit-frame-pointer")
  project_add_cxx_flag_if_supported("${target}" "-fno-optimize-sibling-calls")

  if(CMAKE_CXX_COMPILER_ID MATCHES "Clang" AND PROJECT_ENABLE_ASAN)
    project_add_cxx_flag_if_supported("${target}" "-fsanitize-address-use-after-scope")
  endif()
endfunction()

project_enable_sanitizers(nvvv)

if(PROJECT_ENABLE_TRIVIAL_AUTO_VAR_INIT)
  if(CMAKE_CXX_COMPILER_ID MATCHES "Clang" AND NOT MSVC)
    project_add_cxx_flag_if_supported(nvvv "-ftrivial-auto-var-init=pattern")
  else()
    message(STATUS "PROJECT_ENABLE_TRIVIAL_AUTO_VAR_INIT is ON, but this compiler frontend is not supported; skipping.")
  endif()
endif()

if(PROJECT_ENABLE_CLANG_TIDY)
  find_program(PROJECT_CLANG_TIDY_EXE NAMES clang-tidy-18 clang-tidy)

  if(PROJECT_CLANG_TIDY_EXE)
    set(_tidy_header_filter [[.*[/\\]src[/\\].*]])

    set(_clang_tidy_cmd
      "${PROJECT_CLANG_TIDY_EXE}"
      "--config-file=${PROJECT_SOURCE_DIR}/.clang-tidy"
      "--header-filter=${_tidy_header_filter}"
      "--extra-arg=-Wno-unknown-warning-option"
    )

    set_target_properties(nvvv PROPERTIES CXX_CLANG_TIDY "${_clang_tidy_cmd}")

    message(STATUS "clang-tidy enabled for target 'nvvv': ${PROJECT_CLANG_TIDY_EXE}")
  else()
    message(STATUS "PROJECT_ENABLE_CLANG_TIDY is ON, but clang-tidy was not found (clang-tidy-18/clang-tidy). Continuing without it.")
  endif()
endif()

if(PROJECT_ENABLE_IPO)
  check_ipo_supported(RESULT _ipo_ok OUTPUT _ipo_err)
  if(_ipo_ok)
    set_property(TARGET nvvv PROPERTY INTERPROCEDURAL_OPTIMIZATION TRUE)
  else()
    message(STATUS "IPO/LTO requested but not supported: ${_ipo_err}")
  endif()
endif()