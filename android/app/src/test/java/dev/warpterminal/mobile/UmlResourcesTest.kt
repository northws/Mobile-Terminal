package dev.warpterminal.mobile

import org.junit.Assert.*
import org.junit.Test

class UmlResourcesTest {
    private val limits = UmlLimits(8, 11438)

    @Test fun diskLimitsAndRestorationAreIndependentOfCpuAndMemory() {
        assertEquals(16, limits.restore(null, null, "TWO").diskGiB)
        assertEquals(39, limits.restore(4, 3073, null, 39).diskGiB)
        assertEquals(16, limits.restore(4, 3073, null, 300).diskGiB)
        assertFalse(limits.accepts(UmlResources(4, 3073, 15)))
        assertFalse(limits.accepts(UmlResources(4, 3073, 257)))
        assertTrue(limits.accepts(UmlResources(4, 3073, 256)))
    }

    @Test fun migratesLegacySizesAndBoundsRestoredValues() {
        assertEquals(UmlResources(), limits.restore(null, null, null))
        assertEquals(1024, limits.restore(null, null, "ONE").memoryMiB)
        assertEquals(2048, limits.restore(null, null, "TWO").memoryMiB)
        assertEquals(4096, limits.restore(null, null, "FOUR").memoryMiB)
        assertEquals(UmlResources(5, 2789), limits.restore(5, 2789, "FOUR"))
        assertEquals(UmlResources(8, 11438), limits.restore(9, 16000, null))
        assertEquals(UmlResources(1, 256), limits.restore(0, -1, null))
    }

    @Test fun acceptsAllCoreCountsAndIntegerMiBOnly() {
        for (value in 1..8) assertEquals(value, limits.number("$value", limits.cpuRange))
        for (text in listOf("", "0", "9", "1.5", "-1", "+1", " 7", "8  ", "4294967297")) {
            assertNull(text, limits.number(text, limits.cpuRange))
        }
        assertNull(limits.number("255", limits.memoryRange))
        assertEquals(3073, limits.number("3073", limits.memoryRange))
        assertNull(limits.number("11439", limits.memoryRange))
        assertFalse(limits.accepts(UmlResources(9, 2048)))
        assertTrue(limits.accepts(UmlResources(8, 11438)))
        assertEquals(64, UmlLimits(128, 16000).cpuRange.last)
        assertEquals(1, UmlLimits(0, 1024).cpuRange.last)
        assertEquals(listOf("ncpus=3", "mem=3073M"), UmlResources(3, 3073).kernelArgs)
    }
}
