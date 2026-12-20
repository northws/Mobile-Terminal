package dev.warpterminal.mobile

import java.io.File

internal data class UmlHostCpu(val online: Int, val ceiling: Int, val active: Int?) {
    companion object {
        fun read(): UmlHostCpu? = probe { name ->
            runCatching { File("/sys/devices/system/cpu", name).readText().trim() }.getOrNull()
        }

        internal fun probe(read: (String) -> String?): UmlHostCpu? {
            val online = mutableSetOf<Int>()
            for (part in read("online")?.split(',') ?: return null) {
                val range = part.split('-', limit = 2)
                val first = range.first().toIntOrNull() ?: return null
                val last = range.last().toIntOrNull() ?: return null
                if (first !in 0..255 || last !in first..255) return null
                online.addAll(first..last)
            }
            val state = read("cpu0/core_ctl/global_state") ?: return UmlHostCpu(online.size, online.size, null)
            val clusters = mutableMapOf<Int, Int>()
            val paused = mutableSetOf<Int>()
            var cpu: Int? = null
            for (line in state.lineSequence().map(String::trim)) {
                val number = line.substringAfter(": ", "").substringBefore(' ').toIntOrNull() ?: continue
                if (line.startsWith("CPU: ")) cpu = number
                val id = cpu ?: continue
                if (id !in online) continue
                if (line.startsWith("Paused: ") && number == 1) paused.add(id)
                if (line.startsWith("First CPU: ") && number in 0..id) clusters[id] = number
            }
            if (clusters.keys != online) return UmlHostCpu(online.size, online.size, null)
            val limit = clusters.values.groupingBy { it }.eachCount().entries.sumOf { (first, count) ->
                val path = "cpu$first/core_ctl"
                val max = if (read("$path/enable") == "1") read("$path/max_cpus")?.toIntOrNull() else null
                max?.takeIf { it in 0..count } ?: count
            }
            return UmlHostCpu(online.size, limit.takeIf { it > 0 } ?: online.size, online.size - paused.size)
        }
    }
}
