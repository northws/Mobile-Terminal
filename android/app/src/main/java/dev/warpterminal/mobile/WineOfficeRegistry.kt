package dev.warpterminal.mobile

import java.io.File
import java.nio.file.Files
import java.nio.file.LinkOption.NOFOLLOW_LINKS
import java.nio.file.StandardCopyOption.ATOMIC_MOVE
import java.nio.file.StandardCopyOption.REPLACE_EXISTING

internal object WineOfficeRegistry {
    // Wine 11.14's DirectWrite uses the neutral JP mapping for zh-cn, even
    // when the application selects Segoe UI. Missing families can be supplied
    // by the regional faces in the bundled Source Han Sans collection.
    val fallbackAliases = listOf(
        "Noto Sans CJK JP\tSource Han Sans",
        "Noto Sans CJK SC\tSource Han Sans SC",
        "Noto Sans CJK TC\tSource Han Sans TC",
        "Noto Sans CJK KR\tSource Han Sans K",
    )

    // Click-to-Run can list several products (e.g. Project alongside Office).
    // Only report recognized suite IDs from this prefix's configuration.
    private const val configuration = """[Software\\Microsoft\\Office\\ClickToRun\\Configuration]"""
    fun editions(container: File): List<OfficeEdition> {
        val registry = File(container.canonicalFile, "home/.wine/system.reg")
        if (!registry.isFile || registry.canonicalFile != registry) return emptyList()
        return registry.useLines { lines ->
            var active = false
            for (line in lines) {
                if (line.startsWith('[')) active = line.startsWith(configuration, ignoreCase = true)
                if (!active || !line.startsWith("\"ProductReleaseIds\"=\"", ignoreCase = true) || !line.endsWith('"')) continue
                val ids = line.substringAfter('=').trim('"').split(',').map { it.trim() }
                return@useLines OfficeEdition.entries.filter { edition -> ids.any { it.equals(edition.product, true) } }
            }
            emptyList()
        }
    }

    // DirectWrite enumerates HKLM's font registrations. The template lacks
    // these entries even though the files already exist under windows/Fonts.
    private const val fontsKey = """[Software\\Microsoft\\Windows NT\\CurrentVersion\\Fonts]"""
    private val faces = buildMap {
        fun family(name: String, stem: String, bold: String = "bd", italic: String = "i", both: String = "bi") {
            put("$stem.ttf", name)
            put("$stem$bold.ttf", "$name Bold")
            put("$stem$italic.ttf", "$name Italic")
            put("$stem$both.ttf", "$name Bold Italic")
        }
        family("Arial", "arial")
        family("Times New Roman", "times")
        family("Courier New", "cour")
        family("Verdana", "verdana", bold = "b", both = "z")
        family("Georgia", "georgia", bold = "b", both = "z")
        family("Trebuchet MS", "trebuc", italic = "it")
    }

    // The prefix template predates these Wine4Office activation factories.
    // Keep the mappings in sync with the corresponding Wine4Office classes.idl files.
    private val factories = mapOf(
        "Windows.ApplicationModel.Core.CoreApplication" to "twinapi.appcore.dll",
        "Windows.ApplicationModel.DataTransfer.DataTransferManager" to "twinapi.appcore.dll",
        "Windows.System.Profile.RetailInfo" to "twinapi.appcore.dll",
        "Windows.UI.ViewManagement.ApplicationView" to "twinapi.appcore.dll",
        "Windows.Foundation.Collections.PropertySet" to "wintypes.dll",
        "Windows.Security.Authentication.Web.Core.WebAuthenticationCoreManager" to "windows.security.authentication.onlineid.dll",
        "Windows.Security.Authentication.Web.Core.WebTokenRequest" to "windows.security.authentication.onlineid.dll",
    )

    private fun available(directory: File, filename: String): Boolean {
        val file = File(directory, filename)
        return Files.isRegularFile(file.toPath(), NOFOLLOW_LINKS) && file.length() > 0
    }

    private fun additions(lines: Sequence<String>, windows: File): String = buildString {
        val existing = mutableSetOf<String>()
        val registered = mutableSetOf<String>()
        var section: String? = null
        for (line in lines) {
            if (line.startsWith('[')) {
                section = when {
                    line.startsWith(fontsKey, ignoreCase = true) -> fontsKey
                    line.contains("ActivatableClassId", ignoreCase = true) -> line.substringBefore(']') + "]"
                    else -> null
                }
            }
            val key = section ?: continue
            if (!line.startsWith('"')) continue
            val name = line.substringBefore('=').trimEnd().lowercase()
            if (key == fontsKey) existing.add(name)
            else if (name == "\"dllpath\"") registered.add(key.lowercase())
        }
        val fonts = File(windows, "Fonts")
        if (fonts.canonicalFile == fonts) {
            for ((filename, face) in faces) {
                val name = "\"$face (TrueType)\""
                if (name.lowercase() in existing || !available(fonts, filename)) continue
                if (isEmpty()) append("\n$fontsKey\n")
                append("$name=\"$filename\"\n")
            }
        }
        for ((folder, root) in listOf("system32" to "Software", "syswow64" to """Software\\Wow6432Node""")) {
            val directory = File(windows, folder)
            if (directory.canonicalFile != directory) continue
            for ((name, dll) in factories) {
                val key = """[$root\\Microsoft\\WindowsRuntime\\ActivatableClassId\\$name]"""
                if (key.lowercase() in registered || !available(directory, dll)) continue
                append("\n$key\n")
                appendLine(""""DllPath"="C:\\windows\\system32\\$dll"""")
            }
        }
    }

    // Called only while the Office container has no live processes.
    // Preserve the rest of system.reg byte-for-byte, including App-V registrations.
    fun register(container: File) {
        val prefix = File(container.canonicalFile, "home/.wine")
        val registry = File(prefix, "system.reg")
        val windows = File(prefix, "drive_c/windows")
        if (!registry.isFile || registry.canonicalFile != registry || windows.canonicalFile != windows || !windows.isDirectory) return
        val extra = registry.useLines { additions(it, windows) }
        if (extra.isEmpty()) return
        val temp = File.createTempFile("office-registry-", ".new", prefix)
        try {
            registry.inputStream().use { input ->
                temp.outputStream().use { out ->
                    input.copyTo(out, 128 * 1024)
                    out.write(extra.toByteArray())
                    out.fd.sync()
                }
            }
            Files.move(temp.toPath(), registry.toPath(), ATOMIC_MOVE, REPLACE_EXISTING)
        } finally { temp.delete() }
    }
}
