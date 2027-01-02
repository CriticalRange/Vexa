
# For more information about using CMake with Android Studio, read the
# documentation: https://d.android.com/studio/projects/add-native-code.html.
# For more examples on how to use CMake, see https://github.com/android/ndk-samples.

# Sets the minimum CMake version required for this project.
cmake_minimum_required(VERSION 3.22.1)

# Declares the project name. The project name can be accessed via ${ PROJECT_NAME},
# Since this is the top level CMakeLists.txt, the project name is also accessible
# with ${CMAKE_PROJECT_NAME} (both CMake variables are in-sync within the top level
# build script scope).
project("vexa")

# CMake 3.22 selects gold for Clang IPO, but modern Android NDKs ship lld.
if(ANDROID AND CMAKE_INTERPROCEDURAL_OPTIMIZATION)
    set(CMAKE_C_LINK_OPTIONS_IPO "-fuse-ld=lld")
    set(CMAKE_CXX_LINK_OPTIONS_IPO "-fuse-ld=lld")
endif()

# Host thunks are dlopened independently of Java's System.loadLibrary group.
# Export FEX's callback/guest-stack helpers into Android's global lookup group.
# Otherwise their weak imports resolve to null, notably for i386 guest malloc.

# Creates and names a library, sets it as either STATIC
# or SHARED, and provides the relative paths to its source code.
# You can define multiple libraries, and CMake builds them for you.
# Gradle automatically packages shared libraries with your APK.
#
# In this top level CMakeLists.txt, ${CMAKE_PROJECT_NAME} is used to define
# the target library name; in the sub-module's CMakeLists.txt, ${PROJECT_NAME}
# is preferred for the same purpose.
#
# In order to load a library into your app from Java/Kotlin, you must call
# System.loadLibrary() and pass the name of the library defined here;
# for GameActivity/NativeActivity derived applications, the same library name must be
# used in the AndroidManifest.xml file.
add_library(${CMAKE_PROJECT_NAME} SHARED
    # List C/C++ source files with relative paths to this CMakeLists.txt.
    common/path_checks.cpp
    logging/native_log.cpp
    logging/crash_signals.cpp
    runtime/init/allocator.cpp
    runtime/init/kernel.cpp
    runtime/init/client.cpp
    runtime/init/config.cpp
    runtime/init/preflight.cpp
    runtime/init/logging.cpp
    runtime/init/core.cpp
    runtime/init/thread.cpp
    runtime/init/thunk.cpp
    runtime/init/syscalls.cpp
    runtime/init/execute.cpp
    runtime/launch.cpp
    runtime/executable_format.cpp
    runtime/compat_launch.cpp
    runtime/loader_main.cpp
    runtime/surface_bridge.cpp
    runtime/frame_counter.cpp
    x11/x11_client.cpp
    x11/gl_present.cpp
    x11/vulkan_wsi.cpp
    x11/direct_present.cpp
    x11/quarter_turn.cpp
    wrapper/jni.cpp
    main.cpp)

set(FEX_ROOT "/home/critical/FEX" CACHE PATH "Path to FEX source")
set(FEX_BUILD "/home/critical/FEX/build-android-arm64-ninja" CACHE PATH "Path to FEX build")

if(NOT EXISTS "${FEX_ROOT}/FEXCore/include/FEXCore/Core/Context.h")
    message(FATAL_ERROR "Invalid FEX_ROOT: ${FEX_ROOT}")
endif()
if(NOT EXISTS "${FEX_BUILD}/FEXCore/Source/libFEXCore.a")
    message(FATAL_ERROR "Invalid FEX_BUILD: ${FEX_BUILD}")
endif()

# The weak PE/standalone-exit hooks must also be present in libLinuxEmulation.
# Apply explicitly so configuration never silently mutates an external checkout.
file(READ "${FEX_ROOT}/Source/Tools/LinuxEmulation/LinuxSyscalls/Syscalls.cpp" VEXA_FEX_SYSCALLS)
string(FIND "${VEXA_FEX_SYSCALLS}" "Vexa_IsPortableExecutable" VEXA_FEX_COMPAT_MARKER)
if(VEXA_FEX_COMPAT_MARKER EQUAL -1)
    message(FATAL_ERROR "Apply scripts/apply_fex_compat.py --fex-root ${FEX_ROOT}, then rebuild FEX")
endif()

target_include_directories(${CMAKE_PROJECT_NAME} PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../../../../third_party/rapidjson/include
    ${FEX_ROOT}/FEXCore/include
    ${FEX_ROOT}/FEXHeaderUtils
    ${FEX_ROOT}/Source
    ${FEX_ROOT}/Source/Tools/CommonTools
    ${FEX_ROOT}/Source/Tools/LinuxEmulation
    ${FEX_ROOT}/External/fmt/include
    ${FEX_ROOT}/External/robin-map/include
    ${FEX_ROOT}/External/unordered_dense/include
    ${FEX_BUILD}/include)

add_library(FEXJemallocLibs STATIC IMPORTED)
set_target_properties(FEXJemallocLibs PROPERTIES IMPORTED_LOCATION "${FEX_BUILD}/FEXCore/Source/libJemallocLibs.a")
option(VEXA_FEX_ALLOCATOR "Link FEX's rpmalloc-backed allocator" OFF)
if(EXISTS "${FEX_BUILD}/CMakeCache.txt")
    file(STRINGS "${FEX_BUILD}/CMakeCache.txt" FEX_ALLOCATOR_CONFIG
        REGEX "^ENABLE_FEX_ALLOCATOR:BOOL=")
    if(FEX_ALLOCATOR_CONFIG)
        if(VEXA_FEX_ALLOCATOR AND NOT FEX_ALLOCATOR_CONFIG STREQUAL "ENABLE_FEX_ALLOCATOR:BOOL=ON")
            message(FATAL_ERROR "VEXA requests rpmalloc but the selected FEX build has it disabled")
        elseif(NOT VEXA_FEX_ALLOCATOR AND FEX_ALLOCATOR_CONFIG STREQUAL "ENABLE_FEX_ALLOCATOR:BOOL=ON")
            message(FATAL_ERROR "The selected FEX build uses rpmalloc; set VEXA_FEX_ALLOCATOR=ON")
        endif()
    endif()
endif()
if(VEXA_FEX_ALLOCATOR)
    add_library(FEXRpmalloc STATIC IMPORTED)
    set_target_properties(FEXRpmalloc PROPERTIES IMPORTED_LOCATION "${FEX_BUILD}/External/rpmalloc/librpmalloc.a")
endif()
add_library(FEXFmt STATIC IMPORTED)
set_target_properties(FEXFmt PROPERTIES IMPORTED_LOCATION "${FEX_BUILD}/External/fmt/libfmt.a")
add_library(FEXXXHash STATIC IMPORTED)
set_target_properties(FEXXXHash PROPERTIES IMPORTED_LOCATION "${FEX_BUILD}/External/xxhash/cmake_unofficial/libxxhash.a")
add_library(FEXCephes STATIC IMPORTED)
set_target_properties(FEXCephes PROPERTIES IMPORTED_LOCATION "${FEX_BUILD}/External/cephes/libcephes_128bit.a")
add_library(FEXSoftFloat STATIC IMPORTED)
set_target_properties(FEXSoftFloat PROPERTIES IMPORTED_LOCATION "${FEX_BUILD}/External/SoftFloat-3e/libsoftfloat_3e.a")
add_library(FEXTinyJson STATIC IMPORTED)
set_target_properties(FEXTinyJson PROPERTIES IMPORTED_LOCATION "${FEX_BUILD}/External/tiny-json/libtiny-json.a")
add_library(FEXCommon STATIC IMPORTED)
set_target_properties(FEXCommon PROPERTIES IMPORTED_LOCATION "${FEX_BUILD}/Source/Common/libCommon.a")
add_library(FEXCommonTools STATIC IMPORTED)
set_target_properties(FEXCommonTools PROPERTIES IMPORTED_LOCATION "${FEX_BUILD}/Source/Tools/CommonTools/libCommonTools.a")
add_library(LinuxEmulation STATIC IMPORTED)
set_target_properties(LinuxEmulation PROPERTIES IMPORTED_LOCATION "${FEX_BUILD}/Source/Tools/LinuxEmulation/libLinuxEmulation.a")
add_library(FEXCoreBase STATIC IMPORTED)
set_target_properties(FEXCoreBase PROPERTIES IMPORTED_LOCATION "${FEX_BUILD}/FEXCore/Source/libFEXCore_Base.a")
add_library(FEXCoreStatic STATIC IMPORTED)
set_target_properties(FEXCoreStatic PROPERTIES IMPORTED_LOCATION "${FEX_BUILD}/FEXCore/Source/libFEXCore.a")

target_compile_features(${CMAKE_PROJECT_NAME} PRIVATE cxx_std_20)

# FEX headers change inline code and class layouts (FileManager, ThreadManager)
# with ASSERTIONS_ENABLED, so libvexa must match the FEX build it links.
file(STRINGS "${FEX_BUILD}/CMakeCache.txt" VEXA_FEX_ASSERTIONS_LINE REGEX "^ENABLE_ASSERTIONS:BOOL=")
if(VEXA_FEX_ASSERTIONS_LINE MATCHES "=(ON|TRUE|1)$")
    set(VEXA_FEX_ASSERTIONS 1)
else()
    set(VEXA_FEX_ASSERTIONS 0)
endif()
message(STATUS "libvexa ASSERTIONS_ENABLED=${VEXA_FEX_ASSERTIONS} (from FEX build)")

target_compile_definitions(${CMAKE_PROJECT_NAME}
PRIVATE
ARCHITECTURE_arm64=1 # TODO: Implement 32bit if needed later with a check here
ASSERTIONS_ENABLED=${VEXA_FEX_ASSERTIONS}
)

# Specifies libraries CMake should link to your target library. You
# can link libraries from various origins, such as libraries defined in this
# build script, prebuilt third-party libraries, or Android system libraries.
target_link_options(${CMAKE_PROJECT_NAME} PRIVATE "-Wl,-z,global")
target_link_libraries(${CMAKE_PROJECT_NAME}
    # List libraries link to the target library
    android
          log
          FEXCoreStatic
          FEXCommon
          FEXJemallocLibs
          LinuxEmulation
          FEXCommonTools
          FEXTinyJson
          FEXCoreBase
          FEXFmt
          FEXXXHash
          FEXCephes
          FEXSoftFloat
          dl
          atomic
          m
    )
if(VEXA_FEX_ALLOCATOR)
    target_link_libraries(${CMAKE_PROJECT_NAME} FEXRpmalloc)
endif()

# Preloaded by wrap.sh before ART creates its heap. Reserves the low VA
# range Brotato's ET_EXEC image needs.
add_library(vexareserve SHARED reserve/vexa_reserve_low.c)
target_link_libraries(vexareserve log)

# Loads a user-supplied Steamworks androidarm64 library. The .so itself is not
# in the repo; this target only calls the documented SteamAPI exports.
add_library(vexasteam SHARED steam/steamworks_host.cpp)
target_link_libraries(vexasteam log dl)

# Re-exec trampoline for guest execve(). Packaged into jniLibs as
# libvexaloader.so (see POST_BUILD copy below) so it lands in the
# exec-permitted nativeLibraryDir. It links libvexa.so via $ORIGIN.
add_executable(vexaloader runtime/vexaloader_trampoline.c)
target_link_libraries(vexaloader dl log)
add_custom_command(TARGET vexaloader POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory
        ${CMAKE_CURRENT_SOURCE_DIR}/../jniLibs/arm64-v8a
    COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_FILE:vexaloader>
        ${CMAKE_CURRENT_SOURCE_DIR}/../jniLibs/arm64-v8a/libvexaloader.so)

# Vulkan capability dump for DXVK/driver checks (tools/vulkan_caps.py runs it
# via adb). Packaged as a .so name so it lands in the exec-permitted lib dir.
# FEX's Vulkan headers are newer than the NDK's (Vulkan 1.4, KHR_robustness2).
add_executable(vexavkcaps tools/vk_caps.cpp)
target_include_directories(vexavkcaps PRIVATE ${FEX_ROOT}/External/Vulkan-Headers/include)
target_compile_features(vexavkcaps PRIVATE cxx_std_20)
target_link_libraries(vexavkcaps dl)
add_custom_command(TARGET vexavkcaps POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory
        ${CMAKE_CURRENT_SOURCE_DIR}/../jniLibs/arm64-v8a
    COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_FILE:vexavkcaps>
        ${CMAKE_CURRENT_SOURCE_DIR}/../jniLibs/arm64-v8a/libvexavkcaps.so)

# The shaders of x11/quarter_turn.cpp, as lists of numbers it includes.
file(GLOB VEXA_GLSLC ${ANDROID_NDK}/shader-tools/*/glslc ${ANDROID_NDK}/shader-tools/*/glslc.exe)
foreach(VEXA_SHADER quarter_turn.vert quarter_turn.frag)
    add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/shaders/${VEXA_SHADER}.inc
        COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/shaders
        COMMAND ${VEXA_GLSLC} -O -mfmt=num -o ${CMAKE_CURRENT_BINARY_DIR}/shaders/${VEXA_SHADER}.inc ${CMAKE_CURRENT_SOURCE_DIR}/x11/${VEXA_SHADER}
        DEPENDS x11/${VEXA_SHADER})
    list(APPEND VEXA_SHADERS ${CMAKE_CURRENT_BINARY_DIR}/shaders/${VEXA_SHADER}.inc)
endforeach()
add_custom_target(vexashaders DEPENDS ${VEXA_SHADERS})

# The activity's side of x11/direct_present.h.
add_library(vexadisplay SHARED x11/direct_display.cpp x11/x11_client.cpp)
target_compile_features(vexadisplay PRIVATE cxx_std_20)
target_compile_options(vexadisplay PRIVATE -O2 -g -Wall -Wextra)
target_link_options(vexadisplay PRIVATE -static-libstdc++ -Wl,--no-undefined)
target_link_libraries(vexadisplay android log dl)

# The screen for Wine's winevexa.drv, in the activity's process.
add_library(vexadesktop SHARED winedrv/compositor.cpp)
target_compile_features(vexadesktop PRIVATE cxx_std_20)
target_compile_options(vexadesktop PRIVATE -O2 -g -Wall -Wextra)
target_link_options(vexadesktop PRIVATE -static-libstdc++ -Wl,--no-undefined)
target_link_libraries(vexadesktop android log dl)

# Proton VEXA: native ARM64 Wine runs in processes of its own, which load these libraries. Wine looks
# them up by the names used on Linux; links in the runtime's lib directory lead there.
add_library(vexaexec SHARED protonvexa/exec_bridge.c)
target_link_libraries(vexaexec dl)
add_library(vexasysvshm SHARED protonvexa/sysvshm.c)
add_library(vexaalsa SHARED protonvexa/alsa.cpp)
target_link_libraries(vexaalsa aaudio)
add_library(vexasdl SHARED protonvexa/sdl_gamepad.cpp)
# The Vulkan library presents through the same X11 code as the x86 runtime.
add_library(vexavulkan SHARED
    runtime/frame_counter.cpp protonvexa/vulkan_loader.cpp winedrv/driver_wsi.cpp x11/vulkan_wsi.cpp x11/x11_client.cpp x11/direct_present.cpp x11/quarter_turn.cpp)
target_compile_definitions(vexavulkan PRIVATE VEXA_PACED_BY_LOADER)
foreach(VEXA_TURNING_TARGET vexa vexavulkan)
    add_dependencies(${VEXA_TURNING_TARGET} vexashaders)
    target_include_directories(${VEXA_TURNING_TARGET} PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/shaders)
endforeach()
target_include_directories(vexavulkan PRIVATE ${FEX_ROOT}/External/Vulkan-Headers/include)
target_link_libraries(vexavulkan android log dl)
# Desktop OpenGL: Wine's libEGL.so.1, and FEX's GL translator without the emulator. Its halves find each
# other by hashes, so this one comes from the same FEX build as libGL-host.so.
add_library(vexaegl SHARED
    runtime/frame_counter.cpp protonvexa/egl.cpp x11/gl_present.cpp x11/x11_client.cpp x11/direct_present.cpp)
target_link_libraries(vexaegl android log dl)
add_library(vexagl SHARED protonvexa/native_guest.cpp)
target_include_directories(vexagl PRIVATE
    ${FEX_ROOT}/ThunkLibs/libGL ${FEX_BUILD}/Guest/gen ${FEX_ROOT}/ThunkLibs/libGL/include ${FEX_ROOT}/ThunkLibs/include)
target_compile_definitions(vexagl PRIVATE BUILD_ANDROID=1 ARCHITECTURE_arm64=1 VEXA_NATIVE_GUEST=1)
target_link_libraries(vexagl log dl)
foreach(VEXA_WINE_TARGET vexaexec vexasysvshm vexaalsa vexasdl vexavulkan vexaegl vexagl)
    target_compile_features(${VEXA_WINE_TARGET} PRIVATE cxx_std_20)
    target_compile_options(${VEXA_WINE_TARGET} PRIVATE -O2 -g -fno-omit-frame-pointer -fvisibility=hidden -Wall -Wextra)
    # Wine's processes have no C++ runtime of ours on their library path.
    target_link_options(${VEXA_WINE_TARGET} PRIVATE -static-libstdc++ -Wl,--no-undefined)
endforeach()
# FEX's code, with the flags of its own build. It looks its entry points up by name.
target_compile_options(vexagl PRIVATE -fwrapv -w -fvisibility=default)
target_link_options(vexagl PRIVATE -Wl,-Bsymbolic)

# Optimize VEXA-owned bridge code in native Debug builds as well. Keep debug
# information and frame pointers for guest/native crash and CPU attribution.
# Imported FEX archives and independently built DXVK retain their own policies.
foreach(VEXA_NATIVE_TARGET vexa vexareserve vexasteam vexaloader vexavkcaps)
    target_compile_options(${VEXA_NATIVE_TARGET} PRIVATE -O2 -g -fno-omit-frame-pointer)
endforeach()
