package dev.warpterminal.mobile

import java.util.concurrent.TimeUnit
import java.util.concurrent.locks.ReentrantLock
import kotlin.concurrent.withLock

/** Own the decoder until the codec and all texture leases have retired. */
internal class UmlMediaSlot(private val graceMs: Long = 80, private val retireMs: Long = 2700) {
    enum class Admission(val response: Int) { READY(0), BUSY(-1), RETIRING(-2) }
    private enum class State { IDLE, ACTIVE, CLOSING, STOPPED }
    private val lock = ReentrantLock(true)
    private val changed = lock.newCondition()
    private var state = State.IDLE

    fun acquire(): Admission = lock.withLock {
        // Reset closes the socket without EOS. Let the reader notice EOF first.
        var left = TimeUnit.MILLISECONDS.toNanos(graceMs)
        while (state == State.ACTIVE && left > 0) left = changed.awaitNanos(left)
        left = TimeUnit.MILLISECONDS.toNanos(retireMs)
        while (state == State.CLOSING && left > 0) left = changed.awaitNanos(left)
        when (state) {
            State.IDLE -> { state = State.ACTIVE; Admission.READY }
            State.CLOSING -> Admission.RETIRING
            else -> Admission.BUSY
        }
    }

    fun retiring() = transition(State.CLOSING)
    fun release() = transition(State.IDLE)
    fun close() = transition(State.STOPPED)
    private fun transition(next: State) = lock.withLock {
        if (state != State.STOPPED && state != next) {
            state = next
            changed.signalAll()
        }
    }
}
