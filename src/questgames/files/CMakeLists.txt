# The engine of Encore (docs/quest-games.md): what a Quest 1 needs of Venture, and no more.
# SPDX-License-Identifier: GPL-3.0-or-later
#
# This file takes the place of Venture's own CMake files. It names every source that is compiled, so what is not here is not
# in the program: no translator for 64-bit games (they run on the CPU itself), no Steam API, no launcher, no window on a desktop, no
# Windows, no Android host. The Java half (jars, JRE), ANGLE and FFmpeg are not built: they come from Venture's own release of
# the same version (build.sh).
cmake_minimum_required(VERSION 3.25)
project(EncoreEngine LANGUAGES C CXX ASM)
if(NOT CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64)$")
  message(FATAL_ERROR "The engine runs a game's arm64 code on the CPU itself: build for arm64")
endif()
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(CMAKE_C_FLAGS_RELEASE "-O2 -DNDEBUG")
set(CMAKE_CXX_FLAGS_RELEASE "-O2 -DNDEBUG")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
include(CheckPIESupported)
check_pie_supported(LANGUAGES C CXX)
# The headset's own CPU, not more: the Kryo 280 is ARMv8.0 with CRC and crypto. Atomics are the exclusive pairs, without the
# call that would look for ARMv8.1's (they would trap into our kernel's emulation, kernel/lse_emul.c).
add_compile_options("$<$<COMPILE_LANGUAGE:C,CXX>:-mcpu=cortex-a73;-mno-outline-atomics;-ffunction-sections;-fdata-sections>"
  "$<$<COMPILE_LANGUAGE:C,CXX,ASM>:-ffile-prefix-map=${PROJECT_SOURCE_DIR}=.;-ffile-prefix-map=${CMAKE_BINARY_DIR}=build>")
add_link_options(-Wl,--gc-sections -Wl,--icf=safe)
find_package(Python3 COMPONENTS Interpreter REQUIRED)
find_program(GLSLANG NAMES glslang glslangValidator REQUIRED)
set(ENCORE_JDK "" CACHE PATH "A JDK 21: its JNI headers only")
set(ENCORE_FFMPEG_INCLUDE "" CACHE PATH "The headers of FFmpeg 8, whose libraries are loaded at run time")

include(FetchContent)
set(FETCHCONTENT_QUIET ON)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(BUILD_TESTING OFF CACHE BOOL "" FORCE)
set(CMAKE_POLICY_VERSION_MINIMUM 3.5)

# --- libraries: the versions and hashes of Venture's cmake/Dependencies.cmake
macro(from_github name path sha)
  FetchContent_Declare(${name} URL "https://github.com/${path}" URL_HASH SHA256=${sha} ${ARGN})
endmacro()
set(JSON_BuildTests OFF CACHE INTERNAL "")
from_github(nlohmann_json nlohmann/json/archive/55f93686c01528224f448c19128836e7df245f72.tar.gz
  67f4cdd9ca930c9c1e130af4a437c7fc98fab77a2846fc2d2a14b4943831f8ef)
foreach(off BUILD_CURL_EXE BUILD_LIBCURL_DOCS BUILD_MISC_DOCS CURL_USE_LIBPSL CURL_USE_LIBSSH2 CURL_USE_LIBSSH CURL_USE_GSSAPI
    USE_LIBIDN2 CURL_ZLIB CURL_BROTLI CURL_ZSTD USE_NGHTTP2)
  set(${off} OFF CACHE BOOL "" FORCE)
endforeach()
foreach(on BUILD_STATIC_LIBS HTTP_ONLY CURL_DISABLE_WEBSOCKETS CURL_DISABLE_INSTALL CURL_DISABLE_LDAP CURL_DISABLE_LDAPS CURL_USE_OPENSSL)
  set(${on} ON CACHE BOOL "" FORCE)
endforeach()
from_github(curl curl/curl/archive/fdb8a789d2b446b77bd7cdd2eff95f6cbc814cf4.tar.gz
  64205466b2b9c1fd6fc44a8b765842edd67ed1a3a7df554d68efcf117eca8925)
# SDL: the sound, and the gamepads an Android game may ask for. No window.
set(SDL_SHARED OFF CACHE BOOL "" FORCE)
set(SDL_STATIC ON CACHE BOOL "" FORCE)
set(SDL_UNIX_CONSOLE_BUILD ON CACHE BOOL "" FORCE)
foreach(option TEST_LIBRARY TESTS EXAMPLES INSTALL GPU RENDER_GPU RENDER CAMERA DUMMYCAMERA HAPTIC POWER OPENVR OFFSCREEN DISKAUDIO KMSDRM X11
    WAYLAND VIVANTE OPENGL OPENGLES VULKAN DIALOG TRAY)
  set(SDL_${option} OFF CACHE BOOL "" FORCE)
endforeach()
from_github(SDL3 libsdl-org/SDL/archive/7f3ae3d57459e59943a4ecfefc8f6277ec6bf540.tar.gz
  7a8347c770b90b33daac2352858ca03f9c9a2ccc8ce711054870361d1a6b32e5)
set(ZLIB_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
from_github(zlib madler/zlib/releases/download/v1.3.1/zlib-1.3.1.tar.gz
  9a93b2b7dfdac77ceba5a558a580e74667dd6fede4585b91eefb60f03b72df23)
set(BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
from_github(miniz richgel999/miniz/archive/293d4db1b7d0ffee9756d035b9ac6f7431ef8492.tar.gz
  27d99216e9127d1678085639f3059f6907a02c044e8a38392a39f96163ddbbf0)
FetchContent_Declare(miniaudio URL https://codeload.github.com/mackron/miniaudio/tar.gz/refs/tags/0.11.23
  URL_HASH SHA256=1062155cc5882b55c48cb37f57a4dc783669e83ae0838535c62b206eeb1587a6 SOURCE_SUBDIR none)
# The game's malloc. For arm64 its CMake file turns on ARMv8.1's atomics by itself, which this CPU does not have: each one
# was a trap into the kernel, in Venture's own build too.
foreach(off MI_BUILD_SHARED MI_BUILD_TESTS MI_BUILD_OBJECT MI_OVERRIDE)
  set(${off} OFF CACHE BOOL "" FORCE)
endforeach()
set(MI_NO_OPT_ARCH ON CACHE BOOL "" FORCE)
# A game that writes into memory it has freed goes on (docs/quest-games.md). The patch's hash is in the archive's name: another one unpacks it anew
file(SHA256 "${PROJECT_SOURCE_DIR}/cmake/mimalloc.patch" mimalloc_patch)
from_github(mimalloc microsoft/mimalloc/archive/fbd8b99c2b828428947d70fdc046bb55609be93e.tar.gz
  083ea3a867ce85d0f552b2333f3629c10f86e29edfdaa944c35e3e0051375b99
  DOWNLOAD_NAME "mimalloc-${mimalloc_patch}.tar.gz" PATCH_COMMAND patch -p1 -i "${PROJECT_SOURCE_DIR}/cmake/mimalloc.patch")
set(UTF8PROC_INSTALL OFF CACHE BOOL "" FORCE)
set(UTF8PROC_ENABLE_TESTING OFF CACHE BOOL "" FORCE)
from_github(utf8proc JuliaStrings/utf8proc/archive/a1b99daa2a3393884220264c927a48ba1251a9c6.tar.gz
  43f09c9d0a2d3fcbb4eba77729dd603b0ac470ccace59a2961f82a8b6323445f)
foreach(off BUILD_API_LAYERS BUILD_TESTS BUILD_CONFORMANCE_TESTS DYNAMIC_LOADER BUILD_WITH_SYSTEM_JSONCPP)
  set(${off} OFF CACHE BOOL "" FORCE)
endforeach()
set(BUILD_LOADER ON CACHE BOOL "" FORCE)
from_github(openxr_sdk KhronosGroup/OpenXR-SDK/archive/f2448a8797c85814aa892efc1ab8707900fbcc78.tar.gz
  1681e0f6c9633c73117c2fc376d1fe71cbd6fdd2aeb896ed5854ff022aa82eaa)
FetchContent_Declare(venture_vma URL https://codeload.github.com/GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator/tar.gz/refs/tags/v3.4.0
  URL_HASH SHA256=822aa850c6ce77346ae96a8a1d351d52e77e85929f35363849a0a4e638e0a2a1)
FetchContent_MakeAvailable(nlohmann_json curl SDL3 zlib miniz miniaudio mimalloc utf8proc openxr_sdk venture_vma)
# 4 MB segments: every thread that allocates owns one (Venture's choice, for 32-bit games; here it saves memory)
target_compile_definitions(mimalloc-static PRIVATE MI_SEGMENT_SHIFT=22)
target_compile_definitions(zlibstatic PUBLIC _FILE_OFFSET_BITS=64 _LARGEFILE64_SOURCE=1)
target_include_directories(zlibstatic SYSTEM PUBLIC "${zlib_SOURCE_DIR}" "${zlib_BINARY_DIR}")
# zlib-ng beside zlib, by its own names (zng_): it unpacks what a game reads from its APK (android/asset_inflater.cpp, since 0.3.3)
block()
  foreach(off BUILD_SHARED_LIBS ZLIB_ALIASES ZLIB_COMPAT WITH_GZFILEOP WITH_NATIVE_INSTRUCTIONS)
    set(${off} OFF)
  endforeach()
  set(WITH_RUNTIME_CPU_DETECTION ON)
  from_github(venture_zlib_ng zlib-ng/zlib-ng/archive/refs/tags/2.3.3.tar.gz
    f9c65aa9c852eb8255b636fd9f07ce1c406f061ec19a2e7d508b318ca0c907d1 SYSTEM EXCLUDE_FROM_ALL)
  FetchContent_MakeAvailable(venture_zlib_ng)
endblock()
include(src/runtime/gfx/Dependencies.cmake)  # Khronos' registries and headers, the ASTC decoder

# --- the translator of a 32-bit game's code (src/jit): a 64-bit process cannot run it on the CPU, and the rest of the engine is 64-bit.
# Venture's own versions of its libraries, headers mostly
FetchContent_Declare(boost_headers URL https://archives.boost.io/release/1.87.0/source/boost_1_87_0.tar.gz
  URL_HASH SHA256=f55c340aa49763b1925ccf02b2e83f35fdcf634c9d5164a2acb87540173c741d SOURCE_SUBDIR none)
set(FMT_INSTALL OFF CACHE BOOL "" FORCE)
from_github(fmt fmtlib/fmt/archive/7b273fbb541c7c9058800bc613f4291274b2d26e.tar.gz
  4d5465ace5ee6aed8183b0954f9f22fffa5ca7dd550fbd5763a54e58ab958bca)
from_github(mcl merryhime/mcl/archive/5fc4beaf331037649b10625736b41365defb4f50.tar.gz
  36a2200e7940838112c9967388685a5178c2e9a110233193b914f54b2e2f51fd)
from_github(robin_map Tessil/robin-map/archive/054ec5ad67440fcd65e0497e5a27ef31f53fcc7f.tar.gz
  a73d3a6b98b7961244981bd89a42fcb4aef63a89d1ec135bbc90d3621b355d27)
from_github(oaknut merryhime/oaknut/archive/94c726ce0338b054eb8cb5ea91de8fe6c19f4392.tar.gz
  c404db82002f9a851a412b3d55ac9be8a42a2e319fd2fc8a73e63e6ef5d4f97b)
FetchContent_MakeAvailable(boost_headers fmt mcl robin_map oaknut)
file(GLOB_RECURSE jit CONFIGURE_DEPENDS src/jit/dynarmic/common/*.cpp src/jit/dynarmic/frontend/*.cpp src/jit/dynarmic/ir/*.cpp
  src/jit/dynarmic/backend/arm64/*.cpp)
list(FILTER jit EXCLUDE REGEX "spin_lock_(x64|riscv64|loongarch64)\\.cpp$|/frontend/A64/translate/impl/.*\\.cpp$")
add_library(dynarmic STATIC ${jit} src/jit/dynarmic/backend/block_range_information.cpp src/jit/dynarmic/backend/perf_map.cpp
  src/jit/dynarmic/backend/code_stats.cpp src/jit/dynarmic/backend/exception_handler_posix.cpp src/jit/compat/common/assert.cpp)
target_include_directories(dynarmic SYSTEM PUBLIC src/jit src/jit/compat "${boost_headers_SOURCE_DIR}")
target_include_directories(dynarmic PRIVATE src)
target_link_libraries(dynarmic PUBLIC fmt::fmt merry::oaknut merry::mcl)
target_compile_definitions(dynarmic PRIVATE DYNARMIC_ENABLE_CPU_FEATURE_DETECTION=1 DYNARMIC_ENABLE_NO_EXECUTE_SUPPORT=1
  FMT_USE_USER_DEFINED_LITERALS=1 ARCHITECTURE_arm64=1 ICL_USE_BOOST_MOVE_IMPLEMENTATION)
target_compile_options(dynarmic PRIVATE -fbracket-depth=1024)
target_compile_options(fmt PUBLIC "$<$<COMPILE_LANGUAGE:C,CXX>:SHELL:-include stdlib.h>")

# --- generated sources
set(gen "${CMAKE_BINARY_DIR}/generated")
file(MAKE_DIRECTORY "${gen}")
file(READ src/runtime/java/hosted_java.js VENTURE_HOSTED_JAVA_SOURCE)
configure_file(src/runtime/java/hosted_java_source.h.in "${gen}/hosted_java_source.h" @ONLY)
set(VENTURE_EYE_SCALE_TITLES "{}")  # Venture's list of eye sizes per game, for PC headsets
configure_file(src/common/library/eye_scale_titles.h.in "${gen}/eye_scale_titles.h" @ONLY)
set(gl "${venture_gl_registry_SOURCE_DIR}")
set(egl "${venture_egl_registry_SOURCE_DIR}")
set(vkh "${venture_vulkan_headers_SOURCE_DIR}")
set(tools "${PROJECT_SOURCE_DIR}/tools/codegen")
add_custom_command(OUTPUT "${gen}/gl_dispatch.cpp" "${gen}/egl_dispatch.inc" "${gen}/egl_a32_adapters.inc"
  COMMAND Python3::Interpreter "${tools}/gl_thunks.py" --gl "${gl}/xml/gl.xml" --egl "${egl}/api/egl.xml" --output "${gen}"
  DEPENDS "${tools}/gl_thunks.py" VERBATIM)
set(vk_outputs)
foreach(name commands structs members borrow_traits borrow_members plain_members plain_borrow structure_extensions)
  list(APPEND vk_outputs "${gen}/vk_${name}.inc")
endforeach()
add_custom_command(OUTPUT ${vk_outputs}
  COMMAND Python3::Interpreter "${tools}/vk_generate.py" --registry "${vkh}/registry/vk.xml" --out "${gen}"
  DEPENDS "${tools}/vk_generate.py" VERBATIM)
# a 32-bit game's own copies of what it asks most, assembled for its kind of ARM (docs/quest-games.md, "32-bit games")
set(guest_a32 "${PROJECT_SOURCE_DIR}/src/runtime/hle/libc/guest_a32.S")
set(guest_a32_sort "${PROJECT_SOURCE_DIR}/src/runtime/hle/libc/guest_a32_sort.c")
add_custom_command(OUTPUT "${gen}/guest_a32.inc"
  COMMAND "${CMAKE_C_COMPILER}" --target=armv7a-none-linux-gnueabi -c "${guest_a32}" -o "${gen}/guest_a32.o"
  COMMAND "${CMAKE_C_COMPILER}" --target=armv8a-none-linux-gnueabi -marm -mfloat-abi=soft -Os -ffreestanding -fno-builtin -fno-jump-tables
    -fno-unwind-tables -fomit-frame-pointer -c "${guest_a32_sort}" -o "${gen}/guest_a32_sort.o"
  COMMAND Python3::Interpreter "${tools}/a32_routines.py" "${gen}/guest_a32.inc" "${gen}/guest_a32.o" "${gen}/guest_a32_sort.o"
  DEPENDS "${guest_a32}" "${guest_a32_sort}" "${tools}/a32_routines.py" VERBATIM)
# and a 64-bit game's
set(guest_a64 "${PROJECT_SOURCE_DIR}/src/runtime/hle/libc/guest_a64.S")
set(guest_a64_math "${PROJECT_SOURCE_DIR}/src/runtime/hle/libc/guest_a64_math.c")
set(guest_a64_ld "${PROJECT_SOURCE_DIR}/src/runtime/hle/libc/guest_a64.ld")
add_custom_command(OUTPUT "${gen}/guest_a64.inc"
  COMMAND "${CMAKE_C_COMPILER}" --target=aarch64-none-linux-gnu -c "${guest_a64}" -o "${gen}/guest_a64.o"
  COMMAND "${CMAKE_C_COMPILER}" --target=aarch64-none-linux-gnu -O2 -mcpu=cortex-a73 -mcmodel=tiny -ffixed-x18 -ffreestanding -fno-math-errno -ffp-contract=on
    -fno-pic -fno-stack-protector -fno-unwind-tables -fno-asynchronous-unwind-tables -nostdlib -static -fuse-ld=lld "-Wl,-T,${guest_a64_ld}" -Wl,--build-id=none
    -Wl,-e,0 "${guest_a64_math}" -o "${gen}/guest_a64_math.elf"
  COMMAND Python3::Interpreter "${tools}/a32_routines.py" "${gen}/guest_a64.inc" "${gen}/guest_a64.o" "--whole=${gen}/guest_a64_math.elf"
  DEPENDS "${guest_a64}" "${guest_a64_math}" "${guest_a64_ld}" "${tools}/a32_routines.py" VERBATIM)
set(shader_outputs)
function(shader source name)  # source name [glslang arguments...]
  cmake_path(GET source PARENT_PATH dir)
  add_custom_command(OUTPUT "${gen}/${name}.inc"
    COMMAND "${GLSLANG}" -V ${ARGN} "-I${PROJECT_SOURCE_DIR}/${dir}" "${PROJECT_SOURCE_DIR}/${source}" -o "${gen}/${name}.spv"
    COMMAND Python3::Interpreter "${tools}/vk_spirv.py" "${gen}/${name}.spv" "${gen}/${name}.inc"
    DEPENDS "${PROJECT_SOURCE_DIR}/${source}" VERBATIM)
  set(shader_outputs ${shader_outputs} "${gen}/${name}.inc" PARENT_SCOPE)
endfunction()
set(v10 --target-env vulkan1.0)
set(xr src/runtime/xr/shaders)
shader(${xr}/color.vert color_vert ${v10})
shader(${xr}/color.frag color_frag ${v10})
shader(${xr}/color.frag color_ms_frag ${v10} -DMULTISAMPLE=1)
shader(${xr}/color.frag color_passthrough_frag ${v10} -DPASSTHROUGH_ALPHA=1)
shader(${xr}/color.frag color_passthrough_ms_frag ${v10} -DMULTISAMPLE=1 -DPASSTHROUGH_ALPHA=1)
shader(${xr}/layer.frag color_layer_frag ${v10})
set(vks src/runtime/hle/vulkan/shaders)
shader(${vks}/decode.comp texture_decode ${v10})
shader(${vks}/decode.comp texture_decode_address ${v10} -DTEXTURE_ADDRESS)
shader(${vks}/etc2_decode.comp etc2_decode ${v10})
shader(${vks}/etc2_decode.comp etc2_decode_address ${v10} -DTEXTURE_ADDRESS)
shader(${vks}/depth_convert.comp texture_depth ${v10})
shader(${vks}/bc7_encode.comp texture_bc7 ${v10})
shader(${vks}/bc7_encode.comp texture_bc7_address ${v10} -DTEXTURE_ADDRESS)
shader(${vks}/subpass_probe.vert subpass_probe_vert ${v10})
shader(${vks}/subpass_probe_write.frag subpass_probe_write_frag ${v10})
shader(${vks}/subpass_probe_read.frag subpass_probe_read_frag ${v10})
shader(${vks}/rate_probe.frag rate_probe_frag ${v10})
foreach(mode float_array srgb_array float_volume srgb_volume unorm_array unorm_volume)
  set(defines -DIMAGE_OUTPUT=1)
  if(mode MATCHES "srgb|unorm")
    list(APPEND defines -DIMAGE_OUTPUT_8BIT=1)
  else()
    list(APPEND defines -DIMAGE_FLOAT=1)
  endif()
  if(mode MATCHES "volume")
    list(APPEND defines -DIMAGE_VOLUME=1)
  endif()
  shader(${vks}/decode.comp texture_decode_${mode} ${v10} ${defines})
endforeach()
foreach(name yuv_rgba yuv_nv12 yuv_mapped)
  shader(src/runtime/media/shaders/${name}.comp ${name}_comp --target-env vulkan1.3)
endforeach()

# --- the engine
file(GLOB_RECURSE sources CONFIGURE_DEPENDS RELATIVE "${PROJECT_SOURCE_DIR}" src/runtime/*.cpp src/runtime/*.S src/runtime/*.c
  src/common/*.cpp)
# build.sh has deleted what cut.txt names; what follows is there but is another program, or not for this host
list(FILTER sources EXCLUDE REGEX "^src/jit/|/platform/(win32|android)/|src/runtime/(layoutlib|hle/steam|java/framework)/")
list(FILTER sources EXCLUDE REGEX "ovrplatform/probe\\.cpp|java/tool_main\\.cpp|tooling_agent\\.cpp|sha256_portable\\.cpp|low_memory_startup\\.cpp|guest_a32\\.S|guest_a64\\.S|guest_a32_sort\\.c|guest_a64_math\\.c")
# what the engine and encore-cli share: Meta's store and account, the downloads, the answers to the game's platform calls
set(shared ${sources})
list(FILTER shared INCLUDE REGEX "^src/(common|runtime/hle/ovrplatform)/|platform/posix/ovrplatform_locale\\.cpp")
list(REMOVE_ITEM shared src/runtime/hle/ovrplatform/microphone.cpp)
list(REMOVE_ITEM sources ${shared})
add_library(encore_shared STATIC ${shared})
# std::quoted, from a header of the list below, would take the place of its own function of that name
set_source_files_properties(src/common/stall_record.cpp PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
add_executable(encore-cli src/encore/cli.cpp)
add_executable(encore-engine ${sources} ${shader_outputs} ${vk_outputs} "${gen}/gl_dispatch.cpp" "${gen}/egl_dispatch.inc"
  "${gen}/egl_a32_adapters.inc" "${gen}/guest_a32.inc" "${gen}/guest_a64.inc")
find_package(OpenSSL REQUIRED)
find_package(Threads REQUIRED)
foreach(target encore_shared encore-cli encore-engine)
  target_include_directories(${target} PRIVATE src src/runtime "${gen}")
  target_include_directories(${target} SYSTEM PRIVATE src/jit "${vkh}/include" "${gl}/api" "${egl}/api")
  target_compile_definitions(${target} PRIVATE VK_NO_PROTOTYPES)
  target_compile_options(${target} PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-Wall -Wno-missing-field-initializers>)
  # the headers that nearly every file reads
  target_precompile_headers(${target} PRIVATE $<$<COMPILE_LANGUAGE:CXX>:<algorithm$<ANGLE-R>> $<$<COMPILE_LANGUAGE:CXX>:<chrono$<ANGLE-R>>
    $<$<COMPILE_LANGUAGE:CXX>:<filesystem$<ANGLE-R>> $<$<COMPILE_LANGUAGE:CXX>:<format$<ANGLE-R>> $<$<COMPILE_LANGUAGE:CXX>:<functional$<ANGLE-R>>
    $<$<COMPILE_LANGUAGE:CXX>:<map$<ANGLE-R>> $<$<COMPILE_LANGUAGE:CXX>:<memory$<ANGLE-R>> $<$<COMPILE_LANGUAGE:CXX>:<mutex$<ANGLE-R>>
    $<$<COMPILE_LANGUAGE:CXX>:<string$<ANGLE-R>> $<$<COMPILE_LANGUAGE:CXX>:<vector$<ANGLE-R>>)
endforeach()
target_precompile_headers(encore_shared PRIVATE $<$<COMPILE_LANGUAGE:CXX>:<nlohmann/json.hpp$<ANGLE-R>>)
# (errno.h comes with them, and these files give its names to Android's values)
file(GLOB own_errno CONFIGURE_DEPENDS src/runtime/android/*.cpp src/runtime/hle/libandroid/*.cpp src/runtime/hle/libcamera2ndk/*.cpp
  src/runtime/hle/libmediandk/*.cpp)
set_source_files_properties(${own_errno} src/runtime/audio/audio.cpp PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
target_link_libraries(encore_shared PUBLIC nlohmann_json::nlohmann_json CURL::libcurl zlibstatic zlib-ng::zlibstatic miniz OpenSSL::Crypto Threads::Threads
  OpenXR::headers ${CMAKE_DL_LIBS})
target_link_libraries(encore-cli PRIVATE encore_shared)
target_link_options(encore-cli PRIVATE -pie)
target_include_directories(encore-engine SYSTEM PRIVATE "${miniaudio_SOURCE_DIR}" "${venture_astcenc_SOURCE_DIR}/Source"
  "${ENCORE_JDK}/include" "${ENCORE_JDK}/include/linux" "${ENCORE_FFMPEG_INCLUDE}")
target_compile_definitions(encore-engine PRIVATE VENTURE_XR_HAS_ANGLE VENTURE_JAVA_PATH_SEPARATOR=58
  MA_NO_DECODING MA_NO_ENCODING MA_NO_RESOURCE_MANAGER MA_NO_NODE_GRAPH MA_NO_ENGINE MA_NO_GENERATION
  MA_ENABLE_ONLY_SPECIFIC_BACKENDS MA_ENABLE_CUSTOM MA_ENABLE_NULL)
target_link_libraries(encore-engine PRIVATE encore_shared dynarmic SDL3::SDL3-static mimalloc-static utf8proc OpenXR::openxr_loader
  GPUOpen::VulkanMemoryAllocator ${VENTURE_ASTCENC} m)
target_link_options(encore-engine PRIVATE -pie -Wl,-Map=${CMAKE_BINARY_DIR}/encore-engine.map)
# The host's signal handlers must not run on a game thread's thread pointer: every library of the process binds to these.
foreach(symbol sigaction signal bsd_signal sysv_signal __sysv_signal)
  target_link_options(encore-engine PRIVATE "LINKER:--export-dynamic-symbol=${symbol}")
endforeach()
