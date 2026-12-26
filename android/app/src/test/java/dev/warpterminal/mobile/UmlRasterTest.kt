package dev.warpterminal.mobile

import org.junit.Assert.assertEquals
import org.junit.Test

class UmlRasterTest {
    @Test fun freeformUsesAnIntegerRasterWithoutChangingTheLayout() {
        assertEquals(2, umlRasterScale(2.625f, true, 2876, 1804, 3200, 2136))
        assertEquals(2, umlRasterScale(2.625f, true, 1793, 1122, 3200, 2136))
        assertEquals(3, umlRasterScale(3.5f, true, 1804, 2876, 2136, 3200))
    }

    @Test fun fullscreenSplitAndUnknownMetricsKeepClientDefaults() {
        assertEquals(0, umlRasterScale(2.625f, false, 2876, 1804, 3200, 2136))
        for ((width, height) in listOf(3200 to 2136, 1580 to 2136, 3199 to 1080, 0 to 1500)) {
            assertEquals(0, umlRasterScale(2.625f, true, width, height, 3200, 2136))
        }
        for (density in listOf(Float.NaN, Float.POSITIVE_INFINITY, 1.5f, 2f)) {
            assertEquals(0, umlRasterScale(density, true, 1800, 1100, 3200, 2136))
        }
    }
}
