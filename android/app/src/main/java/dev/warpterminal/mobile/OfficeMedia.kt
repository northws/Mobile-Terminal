package dev.warpterminal.mobile

import java.io.File
import java.nio.file.Files

internal enum class OfficeEdition(val label: String, val product: String, val channel: String) {
    PRO_2024("LTSC 2024 专业增强版", "ProPlus2024Volume", "PerpetualVL2024"),
    STANDARD_2024("LTSC 2024 标准版", "Standard2024Volume", "PerpetualVL2024"),
    PRO_2021("LTSC 2021 专业增强版", "ProPlus2021Volume", "PerpetualVL2021"),
    STANDARD_2021("LTSC 2021 标准版", "Standard2021Volume", "PerpetualVL2021"),
    FAMILY("Microsoft 365 家庭版或个人版", "O365HomePremRetail", "Current"),
    ENTERPRISE("Microsoft 365 企业应用版", "O365ProPlusRetail", "Current"),
}

internal data class OfficeSelection(
    val setupPath: String,
    val sourcePath: String,
    val version: String,
    val language: String,
    val edition: OfficeEdition,
)

/** Standard ODT layout: SourcePath is the parent of Office/Data, even when the
 * user unzipped Office.zip into another folder also named Office. */
internal class OfficeMedia private constructor(
    val setup: File,
    val setupPath: String,
    val sourcePath: String,
    val version: String,
    val languages: List<String>,
) {
    fun matches(selection: OfficeSelection) = setupPath == selection.setupPath && sourcePath == selection.sourcePath &&
        version == selection.version && selection.language in languages

    fun configuration(selection: OfficeSelection): String {
        require(matches(selection))
        val edition = selection.edition
        return """
            <Configuration>
              <Add OfficeClientEdition="64" Channel="${edition.channel}" Version="$version" SourcePath="$sourcePath" AllowCdnFallback="FALSE">
                <Product ID="${edition.product}"><Language ID="${selection.language}" /></Product>
              </Add>
              <Display Level="Full" />
            </Configuration>
        """.trimIndent()
    }

    companion object {
        private val build = Regex("16\\.0\\.[0-9]{4,6}\\.[0-9]{4,6}")
        private fun File.child(name: String) = listFiles().orEmpty().singleOrNull {
            it.name.equals(name, ignoreCase = true) && !Files.isSymbolicLink(it.toPath())
        }
        private fun File.has(name: String) = child(name)?.let { it.isFile && it.length() > 0 } == true

        fun find(home: File): List<OfficeMedia> = buildList {
            val downloads = home.child("Downloads")
            val outer = downloads?.child("Office")
            val imports = downloads?.listFiles().orEmpty().filter {
                it.name.matches(Regex("Office-ZIP-[0-9a-f-]{36}")) && !Files.isSymbolicLink(it.toPath())
            }.sortedByDescending { it.lastModified() }.mapNotNull { it.child("Office") }
            for (office in imports + listOfNotNull(outer, outer?.child("Office"))) {
                val source = checkNotNull(office.parentFile)
                val setup = office.child("setup.exe") ?: source.child("setup.exe") ?: continue
                if (!setup.isFile || setup.length() == 0L) continue
                val data = office.child("Data") ?: continue
                if (!data.has("v64.cab")) continue
                fun windows(file: File) = "D:\\" + file.relativeTo(home).path.replace('/', '\\')
                for (dir in data.listFiles().orEmpty().sortedByDescending { it.name }) {
                    if (!build.matches(dir.name) || Files.isSymbolicLink(dir.toPath()) || !dir.isDirectory) continue
                    if (!data.has("v64_${dir.name}.cab") || !dir.has("i640.cab") || !dir.has("s640.cab") ||
                        !dir.has("stream.x64.x-none.dat")) continue
                    val languages = listOf("zh-cn" to 2052, "en-us" to 1033).filter { (lang, lcid) ->
                        dir.has("stream.x64.$lang.dat") && dir.has("s64$lcid.cab")
                    }.map { it.first }
                    if (languages.isNotEmpty()) add(OfficeMedia(setup, windows(setup), windows(source), dir.name, languages))
                }
            }
        }
    }
}
