package dev.warpterminal.mobile

import org.junit.Assert.*
import org.junit.Test

class UmlResourcesTest {
    private val limits = UmlLimits(8, 11438)

    @Test fun detectsLateWorkersAcrossShortReadsWithoutReadingTheWholeLog() {
        val boot = "Userspace mode: SECCOMP\nUML RAM backing: file\nUML CPUs online: 4\n"
        val log = boot + "warning\n".repeat(3000) + "UML workers: active\n" +
            "warning\n".repeat(6000) + "UML workers: serial fallback\n"
        val stream = object : java.io.ByteArrayInputStream(log.toByteArray()) {
            override fun read(buffer: ByteArray, offset: Int, length: Int) =
                super.read(buffer, offset, minOf(length, 37))
        }
        assertEquals(UmlBootStatus(UmlCpuStatus(4, "SECCOMP", true, false), "file"), UmlBootStatus.read(stream))
        assertEquals(log.length - 65536, stream.available())
    }

    @Test fun reportsBootedCpusAndOnlyObservedWorkerPools() {
        val boot = "Userspace mode: SECCOMP\nUML CPUs online: 4\n"
        assertNull(UmlCpuStatus.parse("Userspace mode: SECCOMP\nncpus=4\nparallel_stub=1"))
        assertNull(UmlCpuStatus.parse("Userspace mode: ptrace\nUML CPUs online: 0"))
        assertEquals(UmlCpuStatus(1, "ptrace", false, false),
            UmlCpuStatus.parse("Userspace mode: ptrace\nUML CPUs online: 1\n"))
        assertEquals(UmlCpuStatus(4, "SECCOMP", false, false), UmlCpuStatus.parse(boot))
        assertEquals(UmlCpuStatus(4, "SECCOMP", true, true),
            UmlCpuStatus.parse(boot + "UML workers: active\nUML workers: serial fallback\n"))
    }

    @Test fun parallelStubRequiresExplicitOptInAndSupportedCoreCount() {
        val wide = UmlLimits(16, 11438)
        assertFalse(wide.restore(4, 2048, null).parallelStub)
        for (count in listOf(1, 2, 4, 8, 9, 16)) {
            val enabled = count in 2..8
            val request = UmlResources(count, 3072, 25, true)
            assertEquals(enabled, wide.accepts(request))
            val restored = wide.restore(count, 3072, null, 25, true)
            assertEquals(request.copy(parallelStub = enabled), restored)
            val expected = listOf("ncpus=$count", "mem=3072M")
            assertEquals(if (enabled) expected + "parallel_stub=1" else expected, restored.kernelArgs)
            assertEquals(expected, request.copy(parallelStub = false).kernelArgs)
        }
        assertFalse(UmlLimits(1, 4096).restore(4, 2048, null, parallelStub = true).parallelStub)
    }

    @Test fun diskLimitsAndRestorationAreIndependentOfCpuAndMemory() {
        assertEquals(16, limits.restore(null, null, "TWO").diskGiB)
        assertEquals(39, limits.restore(4, 3073, null, 39).diskGiB)
        assertEquals(16, limits.restore(4, 3073, null, 300).diskGiB)
        assertFalse(limits.accepts(UmlResources(4, 3073, 15)))
        assertFalse(limits.accepts(UmlResources(4, 3073, 257)))
        assertTrue(limits.accepts(UmlResources(4, 3073, 256)))
    }

    @Test fun selectsBackingAtBootAndAllowsCompatibilityMode() {
        val restored = limits.restore(4, 4096, null, 16, true)
        assertTrue(restored.preferSharedRam)
        assertEquals(listOf("ncpus=4", "mem=4096M", "parallel_stub=1"), restored.kernelArgs)
        val file = limits.restore(4, 4096, null, 16, true, preferSharedRam = false)
        assertEquals(listOf("ncpus=4", "mem=4096M", "uml_ram=file", "parallel_stub=1"), file.kernelArgs)
        val boot = "Userspace mode: SECCOMP\nUML CPUs online: 4\n"
        assertNull(UmlBootStatus.parse(boot)?.ram)
        assertNull(UmlBootStatus.parse("UML RAM backing: memfd\n"))
        assertNull(UmlBootStatus.parse(boot + "UML RAM backing: mem")?.ram)
        assertEquals("memfd", UmlBootStatus.parse(boot + "UML RAM backing: memfd\r\n")?.ram)
        assertEquals("file", UmlBootStatus.parse(boot + "UML memfd unavailable: errno=13\nUML RAM backing: file\n")?.ram)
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
