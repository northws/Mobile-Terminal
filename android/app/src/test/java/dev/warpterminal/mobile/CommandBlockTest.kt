package dev.warpterminal.mobile

import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

class CommandBlockTest {
    @Test fun progressReplacesOnlyTheLiveLineAcrossFrames() {
        val block = CommandBlock(1, "apt")
        block.append(Output("前一行\nReading 0%", null, false))
        val revision = block.outputRevision
        block.editLine("column", 0)
        block.editLine("clear_right", 0)
        block.append(Output("Reading ", null, false))
        block.append(Output("100%", 0x102030, true))
        block.editLine("column", 0)
        block.append(Output("\n", null, false))
        assertEquals("前一行\nReading 100%\n", block.lines.joinToString("") { it.text })
        assertTrue(block.lines.contains(Output("100%", 0x102030, true)))
        assertTrue(block.outputRevision > revision)
    }

    @Test fun shorterOverwriteKeepsTheSuffixUntilErased() {
        val block = CommandBlock(1, "printf")
        block.append(Output("abcdef", null, false))
        block.editLine("column", 0)
        block.append(Output("XY", null, false))
        assertEquals("XYcdef", block.lines.joinToString("") { it.text })
        block.editLine("backspace", 0)
        block.editLine("clear_right", 0)
        block.append(Output("😀", null, false))
        assertEquals("X😀", block.lines.joinToString("") { it.text })
    }

    @Test fun fragmentedPtyLinesShareBoundedRuns() {
        val expected = (1..10000).joinToString("") { "$it\n" }
        for (chunk in listOf(64, 512, 4096, 8192)) {
            val block = CommandBlock(1, "seq")
            for (fragment in expected.replace("\n", "\r\n").chunked(chunk)) {
                var start = 0
                for ((index, ch) in fragment.withIndex()) if (ch == '\r') {
                    block.append(Output(fragment.substring(start, index), null, false))
                    block.editLine("column", 0)
                    start = index + 1
                }
                block.append(Output(fragment.substring(start), null, false))
            }
            block.code = 0
            assertEquals(48894, expected.length)
            assertEquals(expected, block.lines.joinToString("") { it.text })
            assertEquals(48, block.lines.size)
            assertTrue(!block.truncated)
        }
    }

    @Test fun tailChangesAndUnicodeEditingSurviveExceptionalSeal() {
        val block = CommandBlock(1, "editing")
        block.append(Output("😀".repeat(1022) + "\n中文😀", null, false))
        val before = block.outputRevision
        block.editLine("column", 1)
        block.append(Output("😀", 12, true))
        assertTrue(block.outputRevision > before)
        block.editLine("backspace", 0)
        block.editLine("clear_left", 0)
        block.editLine("column", 4)
        block.append(Output("尾", null, false))
        block.seal()
        assertEquals("😀".repeat(1022) + "\n  😀 尾", block.lines.joinToString("") { it.text })
    }

    @Test fun capsAreIndependent() {
        val block = CommandBlock(1, "runs")
        repeat(8193) { block.append(Output("x", it % 2, false)) }
        assertTrue(block.truncated)
        assertEquals(8192, block.lines.size)
        val line = CommandBlock(2, "long")
        repeat(1024) { line.append(Output("x".repeat(64), null, false)) }
        assertTrue(!line.truncated)
        line.append(Output("\n", null, false))
        assertTrue(line.truncated)
        line.editLine("column", 0)
        line.editLine("clear_right", 0)
        line.append(Output("next", null, false))
        line.code = 0
        assertEquals("x".repeat(65536), line.lines.joinToString("") { it.text })
    }
}
