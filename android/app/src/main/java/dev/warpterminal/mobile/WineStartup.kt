package dev.warpterminal.mobile

import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.withContext

internal data class WineHelper(val pid: Int, val start: Long)

private val bootPrograms = setOf("wineboot.exe", "services.exe", "winedevice.exe", "plugplay.exe",
    "svchost.exe", "rpcss.exe", "winemenubuilder.exe")

internal enum class WineBootstrap { PROTON, OFFICE, ODT }

internal fun isStoppedWineHelper(args: List<String>, status: String, mode: WineBootstrap = WineBootstrap.PROTON): Boolean {
    if (args.firstOrNull() != "/usr/local/bin/box64") return false
    val index = if (mode != WineBootstrap.PROTON) {
        if (args.getOrNull(1) != "/opt/wine/lib/wine/x86_64-unix/wine-preloader" ||
            args.getOrNull(2) != "/opt/wine/lib/wine/x86_64-unix/wine") return false
        3
    } else {
        if (args.getOrNull(1) != "/opt/wine/lib/wine/i386-unix/wine64") return false
        2
    }
    val path = args.getOrNull(index)?.lowercase() ?: return false
    val system = "c:\\windows\\system32\\"
    // During registration Click-to-Run invokes this helper by basename. Only
    // accept the exact task cleanup command observed during deployment.
    val name = when {
        path.startsWith(system) -> path.removePrefix(system)
        path == "schtasks.exe" -> path
        else -> return false
    }
    if (name !in bootPrograms) {
        if (mode != WineBootstrap.ODT) return false
        when (name) {
            "schtasks.exe" -> {
                if (args.drop(4).dropLastWhile { it.isEmpty() } !=
                    listOf("/Delete", "/F", "/tn", "Microsoft\\Office\\Office Automatic Updates 2.0")) return false
            }
            // Click-to-Run starts an MSI embedding server during component registration.
            "msiexec.exe" -> {
                if (args.getOrNull(4) != "-Embedding" || args.drop(6).any { it.isNotEmpty() }) return false
                val server = args.getOrNull(5) ?: return false
                if (server.toUIntOrNull()?.toString() != server || server == "0") return false
            }
            // A console client can also block while its headless host is stopped.
            "conhost.exe" -> {
                if (args.getOrNull(4) != "--server" || args.getOrNull(6) != "--headless" ||
                    args.drop(7).any { it.isNotEmpty() }) return false
                val handle = args[5]
                val value = handle.removePrefix("0x").toUIntOrNull(16) ?: return false
                if (value == 0u || handle != "0x${value.toString(16)}") return false
            }
            "powershell.exe" -> {
                // ODT checks for the Store edition from a short-lived PowerShell child.
                if (args.getOrNull(4) != "-NoProfile") return false
                val script = args.getOrNull(5) ?: return false
                if (!script.startsWith("\$App = Get-AppxProvisionedPackage -ONLINE ") ||
                    "Microsoft.Office.Desktop" !in script || "Office.DeprovisionResult.scratch" !in script) return false
            }
            else -> return false
        }
    }
    val fields = status.lineSequence().associate { it.substringBefore(':') to it.substringAfter(':').trim() }
    return fields["State"] == "T (stopped)" && fields["TracerPid"] == "0" && fields["Threads"] == "1" &&
        fields["SigBlk"] == "fffffffe3ffbfa17"
}

// Stop polling at the first window. Never resume user applications, a traced
// process, a different prefix, or a PID reused between observations.
internal suspend fun WineRuntime.recoverWineStartup(id: Int, mode: WineBootstrap, waiting: () -> Boolean) {
    var previous = emptySet<WineHelper>()
    val resumed = mutableSetOf<WineHelper>()
    repeat(30) {
        delay(650)
        if (!waiting()) return
        val current = withContext(Dispatchers.IO) { stoppedHelpers(id, mode) }
        for (helper in current.intersect(previous)) {
            if (!waiting()) return
            if (resumed.add(helper)) withContext(Dispatchers.IO) { resumeHelper(id, helper, mode) }
        }
        previous = current
    }
}
