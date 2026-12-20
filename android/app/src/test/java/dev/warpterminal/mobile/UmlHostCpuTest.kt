package dev.warpterminal.mobile

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

class UmlHostCpuTest {
    @Test fun distinguishesPausedFromDisabled() {
        val files = mutableMapOf("online" to "0-3,6-7", "cpu6/core_ctl/enable" to "1",
            "cpu6/core_ctl/max_cpus" to "0", "cpu0/core_ctl/global_state" to
                listOf(0, 1, 2, 3, 6, 7).joinToString("\n") { cpu ->
                    "CPU: $cpu\nPaused: ${if (cpu == 0 || cpu >= 6) 1 else 0} Partial Paused: 0\nFirst CPU: ${if (cpu >= 6) 6 else 0}"
                })
        assertEquals(UmlHostCpu(6, 4, 3), UmlHostCpu.probe(files::get))
        files.remove("cpu6/core_ctl/max_cpus")
        assertEquals(UmlHostCpu(6, 6, 3), UmlHostCpu.probe(files::get))
        files.remove("cpu0/core_ctl/global_state")
        assertEquals(UmlHostCpu(6, 6, null), UmlHostCpu.probe(files::get))
        files["online"] = "0-999999999"
        assertNull(UmlHostCpu.probe(files::get))
    }
}
