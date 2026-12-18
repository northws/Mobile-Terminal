package dev.warpterminal.mobile

import dev.warpterminal.mobile.UmlMediaSlot.Admission.*
import java.util.concurrent.CountDownLatch
import java.util.concurrent.FutureTask
import java.util.concurrent.TimeUnit.SECONDS
import org.junit.Assert.*
import org.junit.Test

class UmlMediaSlotTest {
    @Test fun delayedReleaseAndIndependentVa() {
        for (delay in listOf(0L, 50L, 500L)) {
            val va = UmlMediaSlot()
            assertEquals(READY, va.acquire())
            val slot = UmlMediaSlot()
            assertEquals(READY, slot.acquire())
            slot.retiring()
            val started = CountDownLatch(1)
            val next = FutureTask { started.countDown(); slot.acquire() }
            Thread(next).start()
            assertTrue(started.await(1, SECONDS))
            Thread.sleep(delay)
            assertFalse(next.isDone)
            slot.release()
            assertEquals(READY, next.get(1, SECONDS))
            assertEquals(BUSY, slot.acquire())
            slot.release()
            va.release()
        }
    }

    @Test fun longLeaseSpansTwoHandshakes() {
        val slot = UmlMediaSlot()
        assertEquals(READY, slot.acquire())
        slot.retiring()
        val pending = FutureTask {
            val result = slot.acquire()
            if (result == RETIRING) {
                Thread.sleep(30)
                result to slot.acquire()
            } else result to result
        }
        Thread(pending).start()
        Thread.sleep(4900)
        slot.release()
        assertEquals(RETIRING to READY, pending.get(2, SECONDS))
        slot.release()
    }

    @Test fun resetTimeoutRetryAndShutdown() {
        val slot = UmlMediaSlot(graceMs = 800, retireMs = 50)
        assertEquals(READY, slot.acquire())
        val next = FutureTask { slot.acquire() }
        Thread(next).start()
        Thread.sleep(20)
        slot.retiring()
        assertEquals(RETIRING, next.get(1, SECONDS))
        slot.release()
        assertEquals(READY, slot.acquire())
        slot.retiring()
        val pending = FutureTask { slot.acquire() }
        Thread(pending).start()
        slot.close()
        assertEquals(BUSY, pending.get(1, SECONDS))
        slot.release()
        assertEquals(BUSY, slot.acquire())
    }
}
