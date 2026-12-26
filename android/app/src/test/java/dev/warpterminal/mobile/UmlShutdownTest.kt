package dev.warpterminal.mobile

import kotlinx.coroutines.runBlocking
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder

class UmlShutdownTest {
    @get:Rule val control = TemporaryFolder()

    @Test fun guestConsumesMarkerBeforeDeadline() = runBlocking {
        val marker = control.newFile(UmlAction.SHUTDOWN.launchMarker(null, DockRendering.DEFAULT))
        assertTrue(marker.delete())
        assertTrue(awaitShutdownRequest(marker, control) { true })
    }

    @Test fun timeoutWithdrawsUnconsumedRequest() = runBlocking {
        val marker = control.newFile("req-shutdown")
        assertFalse(awaitShutdownRequest(marker, control, 1) { true })
        assertFalse(marker.exists())
    }

    @Test fun expiredSessionCannotWithdrawAnotherBootsRequest() = runBlocking {
        val marker = control.newFile("req-shutdown")
        awaitShutdownRequest(marker, control, 0) { false }
        assertTrue(marker.exists())
    }
}
