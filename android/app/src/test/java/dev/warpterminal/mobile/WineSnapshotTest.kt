package dev.warpterminal.mobile

import java.io.File
import java.nio.file.Files
import kotlinx.coroutines.runBlocking
import org.junit.Assert.*
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder

class WineSnapshotTest {
    @get:Rule val temp = TemporaryFolder()
    private val snapshots get() = WineSnapshots(temp.root)
    private val state = WineState(WineProfile(scale = WineScale.entries.last()), listOf("测试.exe", "other.msi"))
    private val live get() = File(temp.root, "containers/1")
    private val prefix get() = File(live, "home/.wine")
    private fun createPrefix() {
        File(prefix, "drive_c").mkdirs()
        File(prefix, "user.reg").writeText("before")
        File(live, "tmp").mkdir()
        File(live, "tmp/session").writeText("temporary")
        Files.createSymbolicLink(File(prefix, "d:").toPath(), temp.newFolder("exchange").toPath())
    }

    @Test fun roundTripPreservesLinksSettingsAndBackups() = runBlocking {
        createPrefix()
        val saved = snapshots.create(1, "中文 / 测试", state)
        assertEquals(6L, saved.bytes)
        assertEquals(listOf(saved), snapshots.list(1))
        assertTrue(snapshots.list(2).isEmpty())
        File(prefix, "user.reg").writeText("after")
        var restored: WineState? = null
        snapshots.restore(1, saved.key, state.copy(programs = emptyList())) { restored = it }
        assertEquals(state, restored)
        assertEquals("before", File(prefix, "user.reg").readText())
        assertTrue(Files.isSymbolicLink(File(prefix, "d:").toPath()))
        assertFalse(File(live, "tmp/session").exists())
        val backup = snapshots.list(1).single { it.key != saved.key }
        snapshots.restore(1, backup.key, state) { restored = it }
        assertEquals("after", File(prefix, "user.reg").readText())
        assertEquals(emptyList<String>(), restored?.programs)
        snapshots.delete(1, saved.key)
        assertEquals(2, snapshots.list(1).size)
    }

    @Test fun missingReparseMetadataInvalidatesSnapshotBeforeRestore() = runBlocking {
        createPrefix()
        val link = File(prefix, "drive_c/component.dll").apply { createNewFile() }
        val store = WineSnapshots(temp.root) { from, _ ->
            if (from == link) mapOf("user.WINEREPARSE" to byteArrayOf(12, 0, 0, -96)) else emptyMap()
        }
        val saved = store.create(1, "Office", state)
        File(prefix, "user.reg").writeText("new")
        assertTrue(runCatching { store.restore(1, saved.key, state) { fail() } }.isFailure)
        assertEquals("new", File(prefix, "user.reg").readText())
    }

    @Test fun rejectCorruptionAndInvalidIdentifiersWithoutPublishing() = runBlocking {
        createPrefix()
        val saved = snapshots.create(1, "safe", state)
        File(temp.root, "snapshots/1/${saved.key}/data/home/.wine/user.reg").writeText("broken")
        assertTrue(runCatching { snapshots.restore(1, saved.key, state) { fail() } }.isFailure)
        assertTrue(runCatching { snapshots.delete(1, "../1") }.isFailure)
        assertTrue(runCatching { snapshots.create(1, "  ", state) }.isFailure)
        assertEquals("before", File(prefix, "user.reg").readText())
        assertFalse(File(temp.root, "containers/1.restoring").exists())
    }

    @Test fun runnerChangeRestoresVersionAndRollsBackOnError() = runBlocking {
        createPrefix()
        val marker = File(live, ".runner")
        marker.writeText("WINE_1123")
        assertTrue(runCatching {
            snapshots.switchRunner(1, state) { stage ->
                File(stage, ".runner").writeText("GE_1120")
                error("interrupted")
            }
        }.isFailure)
        assertEquals("WINE_1123", marker.readText())
        snapshots.switchRunner(1, state) { File(it, ".runner").writeText("GE_1120") }
        assertEquals("GE_1120", marker.readText())
        assertTrue(Files.isSymbolicLink(File(prefix, "d:").toPath()))
        snapshots.restore(1, snapshots.list(1).first().key, state) { assertEquals(state, it) }
        assertEquals("WINE_1123", marker.readText())
        assertEquals("before", File(prefix, "user.reg").readText())
    }

    @Test fun recoveryHandlesBothSidesOfPrefixSwap() = runBlocking {
        createPrefix()
        val saved = snapshots.create(1, "stable", state)
        assertTrue(live.renameTo(File(temp.root, "containers/1.previous")))
        snapshots.recover(1) { fail() }
        assertEquals("before", File(prefix, "user.reg").readText())
        File(prefix, "user.reg").writeText("edited")
        assertTrue(runCatching { snapshots.restore(1, saved.key, state) { error("interrupted") } }.isFailure)
        var applied = 0
        snapshots.recover(1) { assertEquals(state, it); applied++ }
        snapshots.recover(1) { fail() }
        assertEquals(1, applied)
        assertFalse(File(temp.root, "containers/1.previous").exists())
    }
}
