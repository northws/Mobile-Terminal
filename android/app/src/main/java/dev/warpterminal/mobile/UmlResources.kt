package dev.warpterminal.mobile

internal const val GIB = 1024L * 1024 * 1024
internal val diskRange = 16..256
internal val parallelCpuRange = 2..8

internal data class UmlCpuStatus(val online: Int, val mode: String, val workerStarted: Boolean, val fallback: Boolean) {
    companion object {
        fun parse(log: String): UmlCpuStatus? {
            val lines = log.lines()
            val mode = lines.firstOrNull { it == "Userspace mode: SECCOMP" || it == "Userspace mode: ptrace" }
                ?.substringAfter(": ") ?: return null
            val online = lines.firstOrNull { it.startsWith("UML CPUs online: ") }?.substringAfter(": ")
                ?.toIntOrNull()?.takeIf { it in 1..64 } ?: return null
            return UmlCpuStatus(online, mode, "UML workers: active" in lines, "UML workers: serial fallback" in lines)
        }
    }
}

internal data class UmlBootStatus(val cpu: UmlCpuStatus, val ram: String?) {
    companion object {
        fun read(input: java.io.InputStream): UmlBootStatus? {
            val buffer = ByteArray(64 * 1024)
            var length = 0
            while (length < buffer.size) {
                val count = input.read(buffer, length, buffer.size - length)
                if (count <= 0) break
                length += count
            }
            return if (length > 0) parse(buffer.decodeToString(0, length)) else null
        }

        fun parse(log: String): UmlBootStatus? {
            val cpu = UmlCpuStatus.parse(log) ?: return null
            val ram = log.lineSequence().firstOrNull { it.startsWith("UML RAM backing: ") }
                ?.substringAfter(": ")?.takeIf { it == "file" || it == "memfd" }
            return UmlBootStatus(cpu, ram)
        }
    }
}

internal data class UmlResources(
    val cpus: Int = 1, val memoryMiB: Int = 2048, val diskGiB: Int = 16, val parallelStub: Boolean = false,
    val preferSharedRam: Boolean = true,
) {
    val kernelArgs get() = buildList {
        add("ncpus=$cpus")
        add("mem=${memoryMiB}M")
        if (!preferSharedRam) add("uml_ram=file")
        if (parallelStub && cpus in parallelCpuRange) add("parallel_stub=1")
    }
}

internal class UmlLimits(processors: Int, physicalMiB: Int) {
    // Keep the ceiling in sync with CONFIG_NR_CPUS in scripts/build-uml.
    val cpuRange = 1..processors.coerceIn(1, 64)
    val memoryRange = 256..physicalMiB.coerceAtLeast(256)

    fun accepts(resources: UmlResources) =
        resources.cpus in cpuRange && resources.memoryMiB in memoryRange && resources.diskGiB in diskRange &&
            (!resources.parallelStub || resources.cpus in parallelCpuRange)

    fun restore(cpus: Int?, memoryMiB: Int?, legacy: String?, diskGiB: Int = 16,
        parallelStub: Boolean = false, preferSharedRam: Boolean = true): UmlResources {
        val previous = when (legacy) {
            "ONE" -> 1024
            "FOUR" -> 4096
            else -> 2048
        }
        val count = (cpus ?: 1).coerceIn(cpuRange)
        return UmlResources(count, (memoryMiB ?: previous).coerceIn(memoryRange),
            diskGiB.takeIf { it in diskRange } ?: diskRange.first, parallelStub && count in parallelCpuRange,
            preferSharedRam)
    }

    fun number(text: String, range: IntRange): Int? =
        text.takeIf { value -> value.all { it in '0'..'9' } }?.toIntOrNull()?.takeIf { it in range }
}
