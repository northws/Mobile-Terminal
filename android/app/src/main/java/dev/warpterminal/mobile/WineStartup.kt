package dev.warpterminal.mobile

import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.withContext

internal data class WineHelper(val pid: Int, val start: Long)

private val bootPrograms = setOf("wineboot.exe", "services.exe", "winedevice.exe", "plugplay.exe",
    "svchost.exe", "rpcss.exe", "winemenubuilder.exe")

internal fun isStoppedWineHelper(args: List<String>, status: String): Boolean {
    if (args.size < 3 || args[0] != "/usr/local/bin/box64" ||
        args[1] != "/opt/wine/lib/wine/i386-unix/wine64") return false
    val path = args[2].lowercase()
    if (!path.startsWith("c:\\windows\\system32\\") || path.removePrefix("c:\\windows\\system32\\") !in bootPrograms) return false
    val fields = status.lineSequence().associate { it.substringBefore(':') to it.substringAfter(':').trim() }
    return fields["State"] == "T (stopped)" && fields["TracerPid"] == "0" && fields["Threads"] == "1" &&
        fields["SigBlk"] == "fffffffe3ffbfa17"
}

// Stop polling at the first window. Never resume user applications, a traced
// process, a different prefix, or a PID reused between observations.
internal suspend fun WineRuntime.recoverProtonStartup(id: Int, waiting: () -> Boolean) {
    var previous = emptySet<WineHelper>()
    val resumed = mutableSetOf<WineHelper>()
    repeat(30) {
        delay(650)
        if (!waiting()) return
        val current = withContext(Dispatchers.IO) { stoppedHelpers(id) }
        for (helper in current.intersect(previous)) {
            if (!waiting()) return
            if (resumed.add(helper)) withContext(Dispatchers.IO) { resumeHelper(id, helper) }
        }
        previous = current
    }
}
