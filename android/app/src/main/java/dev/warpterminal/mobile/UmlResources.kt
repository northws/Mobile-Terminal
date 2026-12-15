package dev.warpterminal.mobile

internal data class UmlResources(val cpus: Int = 1, val memoryMiB: Int = 2048) {
    val kernelArgs get() = listOf("ncpus=$cpus", "mem=${memoryMiB}M")
}

internal class UmlLimits(processors: Int, physicalMiB: Int) {
    // Keep the ceiling in sync with CONFIG_NR_CPUS in scripts/build-uml.
    val cpuRange = 1..processors.coerceIn(1, 64)
    val memoryRange = 256..physicalMiB.coerceAtLeast(256)

    fun accepts(resources: UmlResources) =
        resources.cpus in cpuRange && resources.memoryMiB in memoryRange

    fun restore(cpus: Int?, memoryMiB: Int?, legacy: String?): UmlResources {
        val previous = when (legacy) {
            "ONE" -> 1024
            "FOUR" -> 4096
            else -> 2048
        }
        return UmlResources((cpus ?: 1).coerceIn(cpuRange), (memoryMiB ?: previous).coerceIn(memoryRange))
    }

    fun number(text: String, range: IntRange): Int? =
        text.takeIf { value -> value.all { it in '0'..'9' } }?.toIntOrNull()?.takeIf { it in range }
}
