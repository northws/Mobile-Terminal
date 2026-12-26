package dev.warpterminal.mobile

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

class UmlRefreshTest {
    @Test fun prefers120WithoutForcingTheFastestPanelMode() {
        val modes = listOf(165f, 144.00002f, 120.00001f, 90f, 60.000004f, 48f, 30f)
        assertEquals(120.00001f, umlRefreshTarget(modes), 0f)
        assertEquals(119.88f, umlRefreshTarget(listOf(60f, 119.88f)), 0f)
        assertEquals(90f, umlRefreshTarget(listOf(144f, 90f, 60f)), 0f)
        assertEquals(0f, umlRefreshTarget(listOf(60.000004f, 48f, Float.NaN)), 0f)
        assertEquals(0f, umlRefreshTarget(emptyList()), 0f)
    }

    @Test fun reportsTheActualAppRateEvenWhenAndroidCapsTheVote() {
        assertEquals(60_000, umlRefreshMhz(60.000004f))
        assertEquals(120_000, umlRefreshMhz(120.00001f))
        assertEquals(59_940, umlRefreshMhz(59.94f))
        assertEquals(90_000, umlRefreshMhz(90f))
        assertEquals(240_000, umlRefreshMhz(240.00002f))
        for (value in listOf(0f, -1f, Float.NaN, Float.POSITIVE_INFINITY, 999f)) {
            assertNull(umlRefreshMhz(value))
        }
    }
}
