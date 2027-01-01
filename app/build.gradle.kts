import java.util.Properties
import javax.inject.Inject
import org.gradle.process.ExecOperations

plugins {
    alias(libs.plugins.android.application)
    alias(libs.plugins.kotlin.compose)
    alias(libs.plugins.ktlint)
}

ktlint {
    android.set(true)
    baseline.set(file("config/ktlint/baseline.xml"))
}


val thirdPartyDir = rootProject.file("third_party")

val shadercDir = thirdPartyDir.resolve("shaderc")
val spirvCrossDir = thirdPartyDir.resolve("spirv-cross")
val sdl3Prefix = thirdPartyDir.resolve("install-android-arm64/sdl3")
val sdl3ImagePrefix = thirdPartyDir.resolve("install-android-arm64/sdl3_image")
val sdl2Prefix = thirdPartyDir.resolve("SDL2")

val shadercCommit = "1d234d34d43cf5ade135803f7777484eaa48e27f"
val spirvCrossCommit = "bf6bb5ce3c9fb141127a7d3289ebaaef86d3b065"
val sdl3Commit = "48045fae0bb210f1828f1304022d5fb88986d736"
val sdl3ImageCommit = "d78dd65454f442bfdbc373201165f1ef579484ab"
val sdl2Commit = "5d249570393f7a37e037abf22cd6012a4cc56a71"
val rapidJsonCommit = "297637bc0a0f00dc504dbc1a47ebdaa577f8ae19"
// Headers for the OpenAL thunk. The matching libopenal.so (OpenAL Soft 1.13, OpenSL backend) is in
// assets/runtime/thunks/host.
val openAlDir = thirdPartyDir.resolve("openal-soft-android")
val openAlCommit = "60e7d26308c8535813b9dd18bb97902132e4a543"
val isWindowsHost = System.getProperty("os.name").lowercase().contains("windows")

fun localProperty(name: String): String? {
    val f = rootProject.file("local.properties")
    if (!f.exists()) return null
    val props = Properties()
    f.inputStream().use { props.load(it) }
    return props.getProperty(name)?.takeIf { it.isNotBlank() }
}

fun cmakePath(path: String): String = path.replace("\\", "/")

val sdkDirPath: String = localProperty("sdk.dir")
    ?: System.getenv("ANDROID_SDK_ROOT")
    ?: System.getenv("ANDROID_HOME")
    ?: ""

val fexRoot = providers.provider {
    val prop = (findProperty("FEX_ROOT") as? String)?.takeIf { it.isNotBlank() }
    val env = System.getenv("FEX_ROOT")?.takeIf { it.isNotBlank() }
    val linux = "/home/critical/FEX"
    val inside = rootProject.file("third_party/FEX").absolutePath
    when {
        prop != null -> prop
        env != null -> env
        file(linux).exists() -> linux
        else -> inside
    }
}
val fexBuildDir = providers.provider {
    val prop = (findProperty("FEX_BUILD") as? String)?.takeIf { it.isNotBlank() }
    val env = System.getenv("FEX_BUILD")?.takeIf { it.isNotBlank() }
    when {
        prop != null -> prop
        env != null -> env
        file("/home/critical/FEX").exists() -> "/home/critical/FEX/build-android-arm64-ninja"
        else -> File(fexRoot.get(), "build-android-arm64-ninja").absolutePath
    }
}
val ndkToolchain = providers.provider {
    // NDK 28 and below have libc++ std::atomic_ref disabled in headers.
    // FEX/LinuxEmulation paths include SHMStats.h, which relies on std::atomic_ref.
    // NDK 29 re-enables this, so it is required.
    val env = System.getenv("NDK_TOOLCHAIN")?.takeIf { it.isNotBlank() }
    val linux = "/home/critical/Android/Sdk/ndk/29.0.14206865/build/cmake/android.toolchain.cmake"
    val sdkNdk = if (sdkDirPath.isNotBlank()) {
        File(sdkDirPath, "ndk/29.0.14206865/build/cmake/android.toolchain.cmake").absolutePath
    } else {
        ""
    }
    when {
        env != null -> env
        file(linux).exists() -> linux
        sdkNdk.isNotBlank() && file(sdkNdk).exists() -> sdkNdk
        else -> linux
    }
}
val hostCmake = providers.provider {
    val name = if (isWindowsHost) "cmake.exe" else "cmake"
    val bundled = if (sdkDirPath.isNotBlank()) File(sdkDirPath, "cmake/3.22.1/bin/$name") else null
    if (bundled != null && bundled.exists()) bundled.absolutePath else "cmake"
}
val hostNinja = providers.provider {
    val name = if (isWindowsHost) "ninja.exe" else "ninja"
    val bundled = if (sdkDirPath.isNotBlank()) File(sdkDirPath, "cmake/3.22.1/bin/$name") else null
    if (bundled != null && bundled.exists()) bundled.absolutePath else "ninja"
}
val pythonExe: String =
    (findProperty("PYTHON") as? String)?.takeIf { it.isNotBlank() }
        ?: System.getenv("PYTHON")?.takeIf { it.isNotBlank() }
        ?: if (isWindowsHost) "python" else "python3"
val buildThunks =
    providers.environmentVariable("BUILD_THUNKS").orElse("ON")
val build32BitThunks =
    providers.environmentVariable("VEXA_BUILD_32BIT_THUNKS").orElse("ON")
val enableRuntimeShaderTranslator =
    providers.environmentVariable("VEXA_ENABLE_RUNTIME_SHADER_TRANSLATOR").orElse("OFF")

// FEX build switches: Gradle property (-PNAME=ON) or environment variable, ON/OFF.
fun fexSwitch(name: String, default: String): String {
    val prop = (findProperty(name) as? String)?.takeIf { it.isNotBlank() }
    val env = System.getenv(name)?.takeIf { it.isNotBlank() }
    val value = (prop ?: env ?: default).uppercase()
    require(value == "ON" || value == "OFF") { "$name must be ON or OFF, got '$value'" }
    return value
}
// Assertions add an IR validation pass to every compiled block and full ELF
// header/relocation parsing to every library mmap, which shows up as JIT and
// load-time stutter. Enable them for debugging only; libvexa follows the FEX
// build's setting automatically (see src/main/cpp/CMakeLists.txt).
val fexAssertions = fexSwitch("VEXA_FEX_ASSERTIONS", "OFF")
// Link-time optimization of FEXCore/LinuxEmulation (upstream FEX default).
val fexLto = fexSwitch("VEXA_FEX_LTO", "ON")
// FEX's rpmalloc allocator. Stays OFF by default until the app-process
// validation tracked in TODO.md establishes the allocator policy.
val fexAllocator = fexSwitch("VEXA_FEX_ALLOCATOR", "OFF")
// Release builds must use exactly the pinned, committed FEX tree.
val strictFexPin: Boolean =
    fexSwitch("VEXA_STRICT_FEX_PIN", "OFF") == "ON" ||
        gradle.startParameter.taskNames.any { it.contains("Release", ignoreCase = true) }

fun hostToolPath(): String {
    val extras = mutableListOf<String>()
    val hostTools = File(fexRoot.get(), ".hosttools")
    if (hostTools.exists()) extras += hostTools.absolutePath
    val gitUsr = File("C:/Program Files/Git/usr/bin")
    if (gitUsr.exists()) extras += gitUsr.absolutePath
    val current = System.getenv("Path") ?: System.getenv("PATH") ?: ""
    return (extras + current).filter { it.isNotBlank() }.joinToString(File.pathSeparator)
}

val ensureThirdPartySources by tasks.registering {
    group = "build setup"
    description = "Ensures required third-party sources are present."

    doLast {
        fun run(
            vararg args: String,
            cwd: File = rootProject.rootDir,
            ignoreExit: Boolean = false
        ): Int {
            return providers.exec {
                workingDir = cwd
                commandLine(*args)
                isIgnoreExitValue = ignoreExit
            }.result.get().exitValue
        }

        fun gitStatusPorcelain(dir: File): String {
            val out = providers.exec {
                workingDir = dir
                commandLine(
                    "git",
                    "status",
                    "--porcelain"
                )
            }
            var rc = out.result.get().exitValue

            if (rc != 0) {
                throw GradleException("git status failed in ${dir.absolutePath}")
            }
            return out.standardOutput.asText.get().trim()
        }

        fun isDirtyRepo(dir: File): Boolean {
            if (!dir.exists()) return false
            return try {
                gitStatusPorcelain(dir).isNotEmpty()
            } catch (e: Exception) {
                false
            }
        }

        fun gitHead(dir: File): String {
            val out = providers.exec {
                workingDir = dir
                commandLine("git", "rev-parse", "--verify", "--quiet", "HEAD")
                isIgnoreExitValue = true
            }
            return if (out.result.get().exitValue == 0) out.standardOutput.asText.get().trim() else ""
        }

        fun ensureRepo(
            name: String,
            url: String,
            commit: String,
            updateSubmodules: Boolean = false
        ) {
            val dir = thirdPartyDir.resolve(name)
            if (!dir.resolve(".git").exists()) {
                dir.mkdirs()
                run("git", "init", "--quiet", cwd = dir)
                run("git", "remote", "add", "origin", url, cwd = dir)
            }

            if (gitStatusPorcelain(dir).isNotEmpty()) {
                throw GradleException("dirty repo: ${dir.absolutePath}")
            }

            // Only go to the network when the pin moved: this task runs in every build.
            if (gitHead(dir) != commit) {
                // A failed fetch is fine when the pinned commit is already in the local clone.
                run("git", "fetch", "--force", "--depth", "1", "origin", commit, cwd = dir, ignoreExit = true)
                run("git", "checkout", "--detach", commit, cwd = dir)
            }

            if (updateSubmodules && dir.resolve(".gitmodules").exists()) {
                run("git", "submodule", "update", "--init", "--recursive", cwd = dir)
            }
        }

        if (!thirdPartyDir.exists()) {
            thirdPartyDir.mkdirs()
        }

        ensureRepo("rapidjson", "https://github.com/Tencent/rapidjson.git", rapidJsonCommit)
        ensureRepo("openal-soft-android", "https://github.com/AerialX/openal-soft-android.git", openAlCommit)

        // shaderc is only required when the GL host translates desktop GLSL at runtime.
        if (buildThunks.get() == "ON" && enableRuntimeShaderTranslator.get() == "ON") {
            if (isDirtyRepo(shadercDir)) {
                throw GradleException("dirt repo: ${shadercDir.absolutePath}")
            }

            if (isDirtyRepo(spirvCrossDir)) {
                throw GradleException("dirt repo: ${spirvCrossDir.absolutePath}")
            }

            ensureRepo(
                "shaderc",
                "https://github.com/google/shaderc.git",
                shadercCommit,
                updateSubmodules = true
            )
            run(
                pythonExe,
                shadercDir.resolve("utils/git-sync-deps").absolutePath,
                cwd = rootProject.rootDir
            )
            ensureRepo(
                "spirv-cross",
                "https://github.com/KhronosGroup/SPIRV-Cross.git",
                spirvCrossCommit
            )
        }

        if (buildThunks.get() == "ON") {
            ensureRepo(
                "SDL",
                "https://github.com/libsdl-org/SDL.git",
                sdl3Commit
            )
            ensureRepo(
                "SDL2",
                "https://github.com/libsdl-org/SDL.git",
                sdl2Commit
            )
            ensureRepo(
                "SDL_image",
                "https://github.com/libsdl-org/SDL_image.git",
                sdl3ImageCommit
            )
        }
    }
}

fun hostBuildPath(): String {
    val cmakeDir = File(hostCmake.get()).parentFile?.absolutePath.orEmpty()
    return listOf(cmakeDir, hostToolPath())
        .filter { it.isNotBlank() }
        .joinToString(File.pathSeparator)
}

val buildAndroidSDL3 by tasks.registering(org.gradle.api.tasks.Exec::class) {
    group = "build setup"
    description = "Builds the Android SDL3 runtime used by the SDL3 host thunk."
    onlyIf { buildThunks.get() == "ON" }
    dependsOn(ensureThirdPartySources)
    inputs.property("commit", sdl3Commit)
    inputs.property("ndk", ndkToolchain)
    inputs.file(rootProject.file("scripts/build_android_sdl3.sh"))
    outputs.dir(sdl3Prefix)
    workingDir = rootProject.rootDir
    environment("Path", hostBuildPath())
    environment("PATH", hostBuildPath())
    environment("NDK_TOOLCHAIN", cmakePath(ndkToolchain.get()))
    commandLine(
        if (isWindowsHost) "C:/Program Files/Git/bin/bash.exe" else "bash",
        rootProject.file("scripts/build_android_sdl3.sh").absolutePath
    )
}

val buildAndroidSDL3Image by tasks.registering(org.gradle.api.tasks.Exec::class) {
    group = "build setup"
    description = "Builds SDL3_image for the Android SDL3 host thunk."
    onlyIf { buildThunks.get() == "ON" }
    dependsOn(buildAndroidSDL3)
    inputs.property("commits", listOf(sdl3Commit, sdl3ImageCommit))
    inputs.property("ndk", ndkToolchain)
    inputs.file(rootProject.file("scripts/build_android_sdl3_image.sh"))
    outputs.dir(sdl3ImagePrefix)
    workingDir = rootProject.rootDir
    environment("Path", hostBuildPath())
    environment("PATH", hostBuildPath())
    environment("NDK_TOOLCHAIN", cmakePath(ndkToolchain.get()))
    environment("SDL3_PREFIX", cmakePath(sdl3Prefix.absolutePath))
    commandLine(
        if (isWindowsHost) "C:/Program Files/Git/bin/bash.exe" else "bash",
        rootProject.file("scripts/build_android_sdl3_image.sh").absolutePath
    )
}

val prepareOpenAL by tasks.registering {
    group = "build setup"
    description = "Copies the packaged libopenal.so into jniLibs, which is not tracked by git."
    val source = file("src/main/assets/runtime/thunks/host/libopenal.so")
    val target = file("src/main/jniLibs/arm64-v8a/libopenal.so")
    inputs.file(source)
    outputs.file(target)
    doLast {
        target.parentFile.mkdirs()
        source.copyTo(target, overwrite = true)
    }
}

val prepareAmd64Sysroot by tasks.registering(Exec::class) {
    group = "build setup"
    description = "Downloads the pinned-by-index Ubuntu x86-64 sysroot used to build the guest thunks."
    onlyIf { buildThunks.get() == "ON" }
    inputs.file(rootProject.file("guest-tests/graphics/stage_rootfs.py"))
    outputs.file(rootProject.file("guest-tests/graphics/rootfs/.vexa-rootfs-ready"))
    commandLine(pythonExe, rootProject.file("guest-tests/graphics/stage_rootfs.py").absolutePath)
}

val prepareI386Sysroot by tasks.registering(Exec::class) {
    group = "build setup"
    dependsOn(prepareAmd64Sysroot)
    onlyIf { buildThunks.get() == "ON" && build32BitThunks.get() == "ON" }
    inputs.file(rootProject.file("guest-tests/graphics/stage_i386_sysroot.py"))
    outputs.file(rootProject.file("guest-tests/graphics/rootfs/lib/ld-linux.so.2"))
    outputs.dir(rootProject.file("guest-tests/graphics/rootfs/usr/lib/i386-linux-gnu"))
    commandLine(pythonExe, rootProject.file("guest-tests/graphics/stage_i386_sysroot.py").absolutePath)
}

val buildAlsaBridge by tasks.registering(Exec::class) {
    group = "build setup"
    onlyIf { buildThunks.get() == "ON" }
    inputs.files(rootProject.fileTree("guest-tests/audio") { include("*.c", "*.version", "build_alsa_bridge.py") })
    outputs.file(rootProject.file("guest-tests/audio/libasound.so.2"))
    commandLine(pythonExe, rootProject.file("guest-tests/audio/build_alsa_bridge.py").absolutePath)
}

val buildAmd64X11Shim by tasks.registering(Exec::class) {
    group = "build setup"
    dependsOn(prepareAmd64Sysroot)
    onlyIf { buildThunks.get() == "ON" }
    inputs.files(rootProject.fileTree("guest-tests/x11-fake") { include("*.c", "*.h", "*.map") })
    inputs.file(rootProject.file("scripts/build_x11_fakes.sh"))
    outputs.files(rootProject.fileTree("guest-tests/x11-fake") { include("*.so", "*.so.*") })
    outputs.file(rootProject.file("guest-tests/x11-fake/libX11.so.6"))
    outputs.file(rootProject.file("guest-tests/x11-fake/libxkbcommon-x11.so.0"))
    environment("GUEST_ARCH", "x86_64")
    environment("NDK", cmakePath(File(sdkDirPath, "ndk/29.0.14206865").absolutePath))
    commandLine(if (isWindowsHost) "C:/Program Files/Git/bin/bash.exe" else "bash",
        rootProject.file("scripts/build_x11_fakes.sh").absolutePath)
}

val buildI386X11Shims by tasks.registering(Exec::class) {
    group = "build setup"
    dependsOn(prepareI386Sysroot)
    // The amd64 outputs live next to the sources this task reads.
    mustRunAfter(buildAmd64X11Shim)
    onlyIf { buildThunks.get() == "ON" && build32BitThunks.get() == "ON" }
    inputs.files(rootProject.fileTree("guest-tests/x11-fake") { include("*.c", "*.h") })
    inputs.file(rootProject.file("scripts/build_x11_fakes.sh"))
    outputs.dir(rootProject.file("guest-tests/x11-fake/i386"))
    environment("GUEST_ARCH", "i686")
    environment("NDK", cmakePath(File(sdkDirPath, "ndk/29.0.14206865").absolutePath))
    commandLine(if (isWindowsHost) "C:/Program Files/Git/bin/bash.exe" else "bash",
        rootProject.file("scripts/build_x11_fakes.sh").absolutePath)
}

val preparePc by tasks.registering(Exec::class) {
    group = "build setup"
    description = "Fetches or builds the host tools and names whatever only the user can install."
    workingDir = rootProject.rootDir
    commandLine(pythonExe, "scripts/prepare_pc.py", "--fex-root", fexRoot.get(), "--sdk", sdkDirPath)
}

val verifyFexCompat by tasks.registering(Exec::class) {
    group = "build setup"
    dependsOn(preparePc)
    description = "Checks the FEX checkout contains the pinned commit (scripts/fex.lock.json) and VEXA patches. " +
        "Release builds (or -PVEXA_STRICT_FEX_PIN=ON) require HEAD to equal the pin with a clean tree."
    workingDir = rootProject.rootDir
    val args = mutableListOf(pythonExe, rootProject.file("scripts/apply_fex_compat.py").absolutePath,
        "--fex-root", fexRoot.get(), "--check")
    if (strictFexPin) args += "--strict"
    commandLine(args)
}

val configureFexAndroid by
tasks.registering(org.gradle.api.tasks.Exec::class) {
    group = "build setup"
    description = "Configures FEX Android build."
    dependsOn(verifyFexCompat)
    dependsOn(buildAndroidSDL3Image)
    dependsOn(prepareI386Sysroot)
    dependsOn(prepareAmd64Sysroot)
    workingDir = rootProject.rootDir
    val pkgConfig = File(fexRoot.get(), ".hosttools/pkg-config.bat")
    val hostPath = hostToolPath()
    environment("Path", hostPath)
    environment("PATH", hostPath)
    val configureArgs = mutableListOf(
        hostCmake.get(),
        "-S", fexRoot.get(),
        "-B", fexBuildDir.get(),
        "-G", "Ninja",
        "-DCMAKE_MAKE_PROGRAM=${hostNinja.get()}",
        "-DCMAKE_TOOLCHAIN_FILE=${ndkToolchain.get()}",
        "-DCMAKE_BUILD_TYPE=RelWithDebInfo",
        "-DTUNE_CPU=none",
        "-DUSE_LINKER=lld",
        "-DPKG_CONFIG_EXECUTABLE=${pkgConfig.absolutePath}",
        "-DPython_EXECUTABLE=$pythonExe",
        "-DENABLE_ASSERTIONS=$fexAssertions",
        "-DANDROID_ABI=arm64-v8a",
        "-DANDROID_PLATFORM=android-30",
        "-DANDROID_STL=c++_shared",
        "-DBUILD_FEXCONFIG=OFF",
        "-DBUILD_FEX_LINUX_TESTS=OFF",
        "-DBUILD_TESTING=OFF",
        "-DBUILD_STEAM_SUPPORT=OFF",
        "-DBUILD_THUNKS=${buildThunks.get()}",
        "-DVEXA_BUILD_32BIT_THUNKS=${build32BitThunks.get()}",
        "-DENABLE_GDB_SYMBOLS=OFF",
        "-DENABLE_LTO=$fexLto",
        "-DENABLE_CCACHE=OFF",
        "-DENABLE_WERROR=OFF",
        "-DENABLE_FEX_ALLOCATOR=$fexAllocator",
        "-DENABLE_JEMALLOC=OFF",
        "-DENABLE_JEMALLOC_GLIBC_ALLOC=OFF"
    )
    if (buildThunks.get() == "ON") {
        val ndkPrebuilt = File(sdkDirPath, "ndk/29.0.14206865/toolchains/llvm/prebuilt/windows-x86_64")
        val guestRootfs = rootProject.file("guest-tests/graphics/rootfs").absolutePath
        configureArgs += listOf(
            "-DTHUNKGEN_EXECUTABLE=${cmakePath(File(fexRoot.get(), "build-thunkgen-host/thunkgen.exe").absolutePath)}",
            "-DX86_DEV_ROOTFS=${cmakePath(guestRootfs)}",
            "-DENABLE_CLANG_THUNKS=ON",
            "-DENABLE_DESKTOP_GL_THUNKS=ON",
            "-DENABLE_EGL_THUNKS=ON",
            "-DENABLE_VULKAN_THUNKS=ON",
            "-DENABLE_WAYLAND_THUNKS=OFF",
            // Guest vDSO: clock_gettime/gettimeofday/time/getcpu thunk to the host vDSO
            // instead of each being a full emulated syscall.
            "-DENABLE_VDSO_THUNKS=ON",
            "-DVEXA_ENABLE_RUNTIME_SHADER_TRANSLATOR=${enableRuntimeShaderTranslator.get()}",
            "-DVEXA_GUEST_CC=${cmakePath(File(ndkPrebuilt, "bin/clang.exe").absolutePath)}",
            "-DVEXA_GUEST_CXX=${cmakePath(File(ndkPrebuilt, "bin/clang++.exe").absolutePath)}",
            "-DANDROID_NDK_SYSROOT=${cmakePath(File(ndkPrebuilt, "sysroot").absolutePath)}",
            "-DVEXA_SDL3_PREFIX=${cmakePath(sdl3Prefix.absolutePath)}",
            "-DVEXA_SDL2_PREFIX=${cmakePath(sdl2Prefix.absolutePath)}",
            "-DVEXA_SDL3_IMAGE_PREFIX=${cmakePath(sdl3ImagePrefix.absolutePath)}",
            "-DVEXA_OPENAL_PREFIX=${cmakePath(openAlDir.absolutePath)}"
        )
    }
    commandLine(configureArgs)
}

val buildFEXCore = tasks.register<org.gradle.api.tasks.Exec>("buildFEXCore") {
    group = "build setup"
    description = "Builds libFEXCore.so"
    dependsOn(configureFexAndroid)
    workingDir = rootProject.rootDir
    val hostPath = hostToolPath()
    environment("Path", hostPath)
    environment("PATH", hostPath)
    val buildPath = fexBuildDir.get()
    val buildArgs = mutableListOf(
        hostCmake.get(),
        "--build", buildPath,
        "--target", "FEXCore_shared",
        "--target", "FEXCore",
        "--target", "FEXCore_Base",
        "--target", "JemallocLibs",
        "--target", "Common",
        "--target", "CommonTools",
        "--target", "LinuxEmulation",
        "--target", "fmt",
        "--target", "xxhash",
        "--target", "cephes_128bit",
        "--target", "softfloat_3e",
        "--target", "tiny-json"
    )
    if (buildThunks.get() == "ON") {
        buildArgs += listOf(
            "--target", "GL-host-64",
            "--target", "EGL-host-64",
            "--target", "GLESv2-host-64",
            "--target", "vulkan-host-64",
            "--target", "openal-host-64",
            "--target", "SDL3-host-64",
            "--target", "SDL3_image-host-64",
            "--target", "SDL2-host-64",
            "--target", "guest-libs"
        )
        if (build32BitThunks.get() == "ON") {
            buildArgs += listOf("--target", "GL-host-32", "--target", "vulkan-host-32", "--target", "guest-libs-32")
        }
    }
    buildArgs += "-j"
    commandLine(buildArgs)
}

kotlin {
    jvmToolchain(21)
}

android {
    namespace = "com.critical.vexaemulator"
    compileSdk {
        version = release(36) {
            minorApiLevel = 1
        }
    }
    // Must match the toolchain used for FEX configure/build.
    // If AGP resolves NDK 28 here, native compile can fail with:
    // "no member named 'atomic_ref' in namespace 'std'".
    ndkVersion = "29.0.14206865"
    defaultConfig {
        applicationId = "com.critical.vexaemulator"
        minSdk = 30
        targetSdk = 36
        versionCode = 1
        versionName = "1.0"

        ndk {
            abiFilters += "arm64-v8a"
        }

        testInstrumentationRunner = "androidx.test.runner.AndroidJUnitRunner"
        externalNativeBuild {
            cmake {
                cppFlags += ""
                arguments += listOf(
                    // Host thunks and FEX are built against c++_shared; this also packages libc++_shared.so.
                    "-DANDROID_STL=c++_shared",
                    "-DFEX_ROOT=${cmakePath(fexRoot.get())}",
                    "-DFEX_BUILD=${cmakePath(fexBuildDir.get())}",
                    "-DVEXA_FEX_ALLOCATOR=$fexAllocator",
                    "-DCMAKE_INTERPROCEDURAL_OPTIMIZATION=${System.getenv("VEXA_LTO") ?: "OFF"}",
                )
            }
        }
    }

    packaging {
        jniLibs {
            keepDebugSymbols += "**/*.so"
            /* wrap.sh is only honored for a debuggable APK, and the preload
             * .so has to be a real file next to it. Debug builds extract libs. */
            useLegacyPackaging = true
        }
    }

    buildTypes {
        release {
            isMinifyEnabled = false
            proguardFiles(
                getDefaultProguardFile("proguard-android-optimize.txt"),
                "proguard-rules.pro"
            )
        }
    }
    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_21
        targetCompatibility = JavaVersion.VERSION_21
    }
    buildFeatures {
        compose = true
    }
    externalNativeBuild {
        cmake {
            path = file("src/main/cpp/CMakeLists.txt")
            version = "3.22.1"
        }
    }
}

tasks.named(
    "preBuild",
    org.gradle.api.DefaultTask::class
) {
    dependsOn(ensureThirdPartySources)
    dependsOn(configureFexAndroid)
}

tasks.matching {
    it.name.startsWith("configureCMake")
}.configureEach {
    dependsOn(configureFexAndroid)
}

tasks.matching {
    it.name.startsWith("buildCMake")
}.configureEach {
    dependsOn(buildFEXCore)
}

val stageGuestRuntime by tasks.registering(Exec::class) {
    group = "build setup"
    description = "Re-stages the full guest rootfs, graphics programs, and thunk libraries."
    dependsOn(buildFEXCore)
    dependsOn(buildI386X11Shims)
    environment("VEXA_BUILD_32BIT_THUNKS", if (buildThunks.get() == "ON") build32BitThunks.get() else "OFF")
    environment("FEX_BUILD_DIR", fexBuildDir.get())
    environment("REQUIRE_THUNKS", if (buildThunks.get() == "ON") "1" else "0")
    commandLine(
        pythonExe,
        rootProject.file("guest-tests/graphics/stage_runtime_assets.py").absolutePath,
    )
}

val stageSDL3Thunks by tasks.registering(Exec::class) {
    group = "build setup"
    description = "Stages paired GL/SDL thunk payloads and any guest library the APK still lacks."
    dependsOn(buildFEXCore)
    dependsOn(prepareAmd64Sysroot)
    dependsOn(buildAmd64X11Shim)
    dependsOn(buildAlsaBridge)
    dependsOn(buildI386X11Shims)
    environment("VEXA_BUILD_32BIT_THUNKS", build32BitThunks.get())
    environment("FEX_BUILD_DIR", fexBuildDir.get())
    val ndkRoot = File(ndkToolchain.get()).parentFile.parentFile.parentFile
    val llvmHost = if (isWindowsHost) "windows-x86_64" else "linux-x86_64"
    val nmName = if (isWindowsHost) "llvm-nm.exe" else "llvm-nm"
    environment("VEXA_GL_NM", ndkRoot.resolve("toolchains/llvm/prebuilt/$llvmHost/bin/$nmName").absolutePath)
    onlyIf { buildThunks.get() == "ON" }
    commandLine(
        pythonExe,
        rootProject.file("guest-tests/graphics/stage_sdl3_thunks.py").absolutePath,
    )
}

abstract class WriteBuildManifest : DefaultTask() {
    @get:OutputDirectory abstract val outputDir: DirectoryProperty
    @get:Internal abstract val command: ListProperty<String>
    @get:Inject abstract val execOps: ExecOperations

    @TaskAction
    fun write() {
        execOps.exec {
            commandLine(command.get() + listOf("--out", outputDir.get().file("build-manifest.json").asFile.absolutePath))
        }
    }
}

val writeBuildManifest by tasks.registering(WriteBuildManifest::class) {
    group = "build setup"
    description = "Records VEXA/FEX commits, patch set, FEX options and payload hashes into assets/build-manifest.json."
    dependsOn(stageSDL3Thunks)
    mustRunAfter(stageGuestRuntime)
    outputs.upToDateWhen { false }
    command.set(listOf(pythonExe, rootProject.file("scripts/build_manifest.py").absolutePath,
        "--fex-root", fexRoot.get(), "--fex-build", fexBuildDir.get()))
}

androidComponents {
    onVariants { variant ->
        variant.sources.assets?.addGeneratedSourceDirectory(writeBuildManifest, WriteBuildManifest::outputDir)
    }
}

tasks.matching {
    it.name == "mergeDebugAssets" || it.name == "mergeReleaseAssets"
}.configureEach {
    dependsOn(stageSDL3Thunks)
}

dependencies {
    implementation(libs.androidx.core.ktx)
    implementation(libs.androidx.lifecycle.runtime.ktx)
    implementation(libs.androidx.activity.compose)
    implementation(platform(libs.androidx.compose.bom))
    implementation("com.google.android.material:material:1.12.0")
    implementation(libs.androidx.compose.ui)
    implementation(libs.androidx.compose.ui.graphics)
    implementation(libs.androidx.compose.ui.tooling.preview)
    implementation(libs.androidx.compose.material3)
    // Java port of SteamKit. The Android RSA path needs BouncyCastle by name;
    // coroutines-jdk8 is what JavaSteam uses to bridge its callback futures.
    implementation("in.dragonbra:javasteam:1.8.0")
    implementation("com.squareup.okhttp3:okhttp:5.3.2")
    // JavaSteam's optional depot codecs are not pulled in transitively.
    implementation("org.tukaani:xz:1.12")
    implementation("com.github.luben:zstd-jni:1.5.7-6@aar")
    implementation("com.google.protobuf:protobuf-java:4.31.1")
    implementation("org.bouncycastle:bcprov-jdk18on:1.78.1")
    implementation("org.jetbrains.kotlinx:kotlinx-coroutines-jdk8:1.10.2")
    testImplementation(libs.junit)
    androidTestImplementation(libs.androidx.junit)
    androidTestImplementation(libs.androidx.espresso.core)
    androidTestImplementation(platform(libs.androidx.compose.bom))
    androidTestImplementation(libs.androidx.compose.ui.test.junit4)
    debugImplementation(libs.androidx.compose.ui.tooling)
    debugImplementation(libs.androidx.compose.ui.test.manifest)
}
// Capture/replay executables are generated from the pinned, patched source.
val prepareShaderTools by tasks.registering(Exec::class) {
    workingDir(rootProject.projectDir)
    commandLine(pythonExe, "scripts/build_shader_tools.py")
    inputs.files(rootProject.file("scripts/build_shader_tools.py"),
        rootProject.file("scripts/fossilize.lock.json"),
        rootProject.file("scripts/patches/fossilize-vexa-cache.patch"))
    outputs.files("src/main/jniLibs/arm64-v8a/libVkLayer_fossilize.so",
        "src/main/jniLibs/arm64-v8a/libvexashaderreplay.so",
        "src/main/jniLibs/arm64-v8a/libvexashadermerge.so")
}
// Valve's ARM64 Steam client: what starts it in the app and joins games to it.
val prepareSteamHost by tasks.registering(Exec::class) {
    workingDir(rootProject.projectDir)
    val ndk = androidComponents.sdkComponents.ndkDirectory
    inputs.files(rootProject.file("scripts/build_steam_host.py"), fileTree("src/main/cpp/steamhost"))
    outputs.files("src/main/jniLibs/arm64-v8a/libvexasteamld.so", "src/main/jniLibs/arm64-v8a/libvexasteamcompat.so",
        "src/main/assets/compat/steam_game/x86_64/libvexa_steam_game.so",
        "src/main/assets/compat/steam_game/i386/libvexa_steam_game.so")
    doFirst { commandLine(pythonExe, "scripts/build_steam_host.py", "--ndk", ndk.get().asFile.path) }
}
tasks.named("preBuild") { dependsOn(prepareShaderTools, prepareOpenAL, prepareSteamHost) }

// Native texture emulation must be packaged before any game queries Vulkan BC
// support. Track fork shader/runtime inputs as well as the pinned build recipe.
val prepareBcnLayer by tasks.registering(Exec::class) {
    workingDir(rootProject.projectDir)
    commandLine(pythonExe, "scripts/build_bcn_layer.py")
    inputs.files(rootProject.file("scripts/build_bcn_layer.py"), rootProject.file("scripts/bcn_layer.lock.json"))
    inputs.file(rootProject.file("scripts/patches/bcn-vexa.patch"))
    inputs.files(rootProject.fileTree("third_party/bcn_layer") {
        include("src/**", "scripts/**", "CMakeLists.txt", "libbcn_layer*.json.in", "LICENSE")
    })
    outputs.file("src/main/jniLibs/arm64-v8a/libVkLayer_VEXA_bcn.so")
    outputs.dir("src/main/assets/compat/bcn")
}
tasks.named("preBuild") { dependsOn(prepareBcnLayer, preparePc) }

// assembleDebug also installs the result on the attached phone and completes whatever
// is missing there. Without a phone it only builds. -PVEXA_DEPLOY=OFF skips this step.
val deployToPhone by tasks.registering(Exec::class) {
    group = "install"
    description = "Installs or updates VEXA on the attached phone and checks every part of it."
    workingDir = rootProject.rootDir
    commandLine(pythonExe, "scripts/deploy.py")
    val assemble = provider { tasks.named("assembleDebug").get() }
    onlyIf("the APK was built") { assemble.get().state.failure == null }
}
if (fexSwitch("VEXA_DEPLOY", "ON") == "ON") {
    tasks.matching { it.name == "assembleDebug" }.configureEach { finalizedBy(deployToPhone) }
}
