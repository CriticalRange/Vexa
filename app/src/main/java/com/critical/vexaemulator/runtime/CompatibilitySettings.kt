package com.critical.vexaemulator.runtime

import android.content.Context
import java.io.File

/** What every launch needs from this installation. A request cannot override it. */
object CompatibilitySettings {
    fun apply(context: Context, request: LaunchRequest): LaunchRequest {
        val controls = listOf(
            "VEXA_REEXEC=${context.applicationInfo.nativeLibraryDir}/libvexaloader.so",
            "VEXA_ROOTFS=${request.rootfsPath}",
            "VEXA_THUNK_HOST=${request.thunkHostPath}",
            "VEXA_THUNK_GUEST=${request.thunkGuestPath}",
            "VEXA_WORKDIR=${request.workingDirectory}",
            "VEXA_ARTIFACTS=${request.artifactDirectory}",
            // Artifacts are reset on each launch. The JIT cache must instead live
            // in Android's private cache directory and survive subsequent runs.
            "VEXA_FEX_CACHE_DIR=${File(context.cacheDir, "fex-jit").absolutePath}",
        )
        val controlKeys = controls.map { it.substringBefore('=') }.toSet()
        return request.copy(launchEnv = request.launchEnv.filterNot {
            it.substringBefore('=') in controlKeys
        } + controls)
    }
}
