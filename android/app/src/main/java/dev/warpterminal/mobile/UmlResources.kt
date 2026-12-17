package dev.warpterminal.mobile

internal const val GIB = 1024L * 1024 * 1024
internal val diskRange = 16..256

internal data class UmlResources(val cpus: Int = 1, val memoryMiB: Int = 2048, val diskGiB: Int = 16) {
    val kernelArgs get() = listOf("ncpus=$cpus", "mem=${memoryMiB}M")
}

internal class UmlLimits(processors: Int, physicalMiB: Int) {
    // Keep the ceiling in sync with CONFIG_NR_CPUS in scripts/build-uml.
    val cpuRange = 1..processors.coerceIn(1, 64)
    val memoryRange = 256..physicalMiB.coerceAtLeast(256)

    fun accepts(resources: UmlResources) =
        resources.cpus in cpuRange && resources.memoryMiB in memoryRange && resources.diskGiB in diskRange

    fun restore(cpus: Int?, memoryMiB: Int?, legacy: String?, diskGiB: Int = 16): UmlResources {
        val previous = when (legacy) {
            "ONE" -> 1024
            "FOUR" -> 4096
            else -> 2048
        }
        return UmlResources((cpus ?: 1).coerceIn(cpuRange), (memoryMiB ?: previous).coerceIn(memoryRange),
            diskGiB.takeIf { it in diskRange } ?: diskRange.first)
    }

    fun number(text: String, range: IntRange): Int? =
        text.takeIf { value -> value.all { it in '0'..'9' } }?.toIntOrNull()?.takeIf { it in range }
}
