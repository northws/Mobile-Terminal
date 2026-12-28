package dev.warpterminal.mobile

import java.io.File
import java.nio.file.Files
import java.nio.file.LinkOption.NOFOLLOW_LINKS
import java.nio.file.StandardCopyOption.ATOMIC_MOVE
import java.nio.file.StandardCopyOption.REPLACE_EXISTING

// GDI scans windows/Fonts, but DirectWrite enumerates HKLM's Windows NT font
// registrations. The Winlator template omits these entries for its core fonts.
internal object WineOfficeFonts {
    private const val key = """[Software\\Microsoft\\Windows NT\\CurrentVersion\\Fonts]"""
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

    fun additions(lines: Sequence<String>, fonts: File): String {
        val existing = mutableSetOf<String>()
        var inFonts = false
        for (line in lines) {
            if (line.startsWith('[')) inFonts = line.startsWith(key, ignoreCase = true)
            if (inFonts && line.startsWith('"')) existing.add(line.substringBefore('=').trimEnd().lowercase())
        }
        val entries = faces.mapNotNull { (filename, face) ->
            val name = "\"$face (TrueType)\""
            val file = File(fonts, filename)
            if (name.lowercase() in existing || !Files.isRegularFile(file.toPath(), NOFOLLOW_LINKS) || file.length() == 0L) null
            else "$name=\"$filename\""
        }
        return if (entries.isEmpty()) "" else entries.joinToString("\n", prefix = "\n$key\n", postfix = "\n")
    }

    // Called only while the Office container has no live processes.
    // Preserve the rest of system.reg byte-for-byte, including App-V registrations.
    fun register(container: File) {
        val prefix = File(container.canonicalFile, "home/.wine")
        val registry = File(prefix, "system.reg")
        val fonts = File(prefix, "drive_c/windows/Fonts")
        if (!registry.isFile || registry.canonicalFile != registry || fonts.canonicalFile != fonts || !fonts.isDirectory) return
        val extra = registry.useLines { additions(it, fonts) }
        if (extra.isEmpty()) return
        val temp = File.createTempFile("office-fonts-", ".new", prefix)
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
