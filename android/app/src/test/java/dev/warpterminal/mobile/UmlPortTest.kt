package dev.warpterminal.mobile

import org.junit.Assert.*
import org.junit.Test

class UmlPortTest {
    @Test fun persistsRulesButOnlyBindsEnabledLoopbackPorts() {
        val rules = listOf(UmlPort(1024, 1), UmlPort(2048, 443, false), UmlPort(65535, 65535))
        assertEquals(rules, UmlPort.restore(UmlPort.encode(rules)))
        assertEquals(listOf("--forward-bind", "127.0.0.1", "--forward", "1024:10.0.2.15:1,65535:10.0.2.15:65535"),
            UmlPort.arguments(rules))
        assertTrue(UmlPort.arguments(listOf(rules[1])).isEmpty())
        assertTrue(UmlPort.arguments(emptyList()).isEmpty())
    }

    @Test fun invalidRulesNeverOpenUnexpectedListeners() {
        for (raw in listOf(null, "", "1023:1:1", "65536:1:1", "1024:0:1", "1024:65536:1", "1024:1:x",
            "1024:1:1,1024:2:0", "1024:-1:1", "1024:1:1,", "8080:1:1 --listen", "0.0.0.0:80:1")) {
            assertTrue(UmlPort.restore(raw).isEmpty())
        }
        val full = List(16) { UmlPort(60000 + it, 65535) }
        assertEquals(full, UmlPort.restore(UmlPort.encode(full)))
        assertFalse(UmlPort.valid(full + UmlPort(50000, 80)))
        assertFalse(UmlPort.valid(listOf(UmlPort(1024, 80), UmlPort(1024, 81, false))))
    }
}
