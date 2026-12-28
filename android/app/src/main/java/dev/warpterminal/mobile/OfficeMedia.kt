package dev.warpterminal.mobile

import java.io.File
import java.nio.file.Files

internal enum class OfficeEdition(val label: String, val product: String, val channel: String) {
    PRO_2024("LTSC 2024 专业增强版", "ProPlus2024Volume", "PerpetualVL2024"),
    STANDARD_2024("LTSC 2024 标准版", "Standard2024Volume", "PerpetualVL2024"),
    PRO_2021("LTSC 2021 专业增强版", "ProPlus2021Volume", "PerpetualVL2021"),
    STANDARD_2021("LTSC 2021 标准版", "Standard2021Volume", "PerpetualVL2021"),
    FAMILY("Microsoft 365 家庭版或个人版", "O365HomePremRetail", "Current"),
    ENTERPRISE("Microsoft 365 企业应用版", "O365ProPlusRetail", "Current");

    val ltsc2024 get() = this == PRO_2024 || this == STANDARD_2024
}

// The version number alone does not identify an Office update channel.
// ODT remains authoritative for other channels and descriptor formats.
internal enum class OfficeChannel(val title: String, val id: String, private val root: String) {
    LTSC_2024("Office LTSC 2024", "PerpetualVL2024", "7983bac0-e531-40cf-be00-fd24fe66619c"),
    CURRENT("当前通道 (Current)", "Current", "492350f6-3a01-4f97-b9c0-c7c6ddf67d60");

    fun checkProduct(edition: OfficeEdition) {
        check(edition.channel == id) {
            "此离线源属于 $title，无法安装 ${edition.label}。请选择与许可和安装源匹配的产品，或导入 ${edition.channel} 通道的安装包。"
        }
    }

    companion object {
        private val delivery = Regex("""<DeliveryMechanism\s+FFNRoot="([a-fA-F0-9-]{36})"\s*/>""")
        private val build = Regex("""<Available\s+Build="([0-9.]+)"""")

        fun fromDescriptor(xml: String, version: String): OfficeChannel? {
            if (build.find(xml)?.groupValues?.get(1) != version) return null
            val root = delivery.findAll(xml).singleOrNull()?.groupValues?.get(1) ?: return null
            return entries.firstOrNull { it.root.equals(root, ignoreCase = true) }
        }
    }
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
    val versionCabinet get() = "$sourcePath\\Office\\Data\\v64_$version.cab"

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
