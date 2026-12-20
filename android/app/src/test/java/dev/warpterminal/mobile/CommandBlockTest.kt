package dev.warpterminal.mobile

import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

class CommandBlockTest {
    @Test fun flushesRevisionsOncePerBatch() {
        val block = CommandBlock(1, "batch", batched = true)
        repeat(64) { block.append(Output("x", null, false)) }
        assertEquals(0, block.outputRevision)
        block.publish()
        block.publish()
        assertEquals(1, block.outputRevision)
        block.editLine("clear_all", 0)
        block.code = 0
        assertEquals(2, block.outputRevision)
        assertTrue(block.lines.isEmpty())
    }

    @Test fun tabsMoveAcrossWrittenCellsAndKeepColorAndWideCharacters() {
        for (prefix in listOf("abcdefghi", "中cdefghi", "a\u0301bcdefghi")) {
            for (after in listOf("\t", "\tX", "ab\tX")) {
                val b = CommandBlock(1, "tab")
                b.append(Output(prefix, 42, true))
                b.editLine("column", 0)
                after.forEach { b.append(Output(it.toString(), 9, false)) }
                val expected = (if (after.startsWith("ab")) "abcdefgh" else prefix.dropLast(1)) +
                    if (after.endsWith('X')) "X" else "i"
                assertEquals(expected, b.lines.joinToString("") { it.text })
                assertEquals(expected, b.sections().flatMap { it.runs }.joinToString("") { it.text })
                if (!after.startsWith("ab")) assertEquals(42, b.lines.first().foreground)
                b.editLine("column", 0)
                b.append(Output("\t", null, false))
                b.editLine("clear_right", 0)
                assertEquals(expected.dropLast(1), b.lines.joinToString("") { it.text })
            }
        }
        val b = CommandBlock(2, "tab")
        b.append(Output("a\tb\nabc", null, false))
        b.editLine("column", 0)
        b.append(Output("\t", null, false))
        assertEquals("a\tb\nabc", b.lines.joinToString("") { it.text })
        b.append(Output("z", null, false))
        assertEquals("a\tb\nabc     z", b.lines.joinToString("") { it.text })
    }

    @Test fun repeatedLongLineOverwritesPreserveHistoryAndSuffix() {
        for (n in listOf(80, 256, 8192, 32768, 65536)) {
            val line = "a".repeat(n)
            val times = List(12) {
                val b = CommandBlock(1, "long row")
                b.append(Output(line, null, false))
                val cost = kotlin.system.measureNanoTime {
                    repeat(128) { i ->
                        b.editLine("column", n - 1)
                        b.append(Output(if (i % 2 == 0) "b" else "c", null, false))
                    }
                }
                b.editLine("column", 0)
                b.append(Output("X", 2, true))
                assertEquals("X" + line.drop(2) + "c", b.lines.joinToString("") { it.text })
                cost
            }
            println("columns=$n median_us=${times.drop(5).sorted()[3] / 1000}")
        }
    }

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
        assertEquals("😀".repeat(1022) + "\n    尾", block.lines.joinToString("") { it.text })
    }

    @Test fun displayCellsAndCombiningMarks() {
        fun edit(initial: String, col: Int): String {
            val block = CommandBlock(1, "printf")
            initial.forEach { block.append(Output(it.toString(), null, false)) }
            block.editLine("column", col)
            block.append(Output("X", 12, true))
            return block.lines.joinToString("") { it.text }
        }
        assertEquals("中XB", edit("中AB", 2))
        assertEquals(" XB", edit("中B", 1))
        assertEquals("e\u0301X", edit("e\u0301B", 1))
        assertEquals("XB", edit("e\u0301B", 0))
        assertEquals("中\tXB", edit("中\tAB", 8))
        val block = CommandBlock(1, "erase")
        block.append(Output("ab中", null, false))
        block.editLine("backspace", 0)
        block.editLine("clear_right", 0)
        assertEquals("ab ", block.lines.joinToString("") { it.text })
    }

    @Test fun frozenHistorySurvivesLiveEditsAndEveryCrlfBoundary() {
        val block = CommandBlock(1, "seq")
        val history = "中AB\n".repeat(4200)
        history.chunked(215).forEachIndexed { i, part ->
            block.append(Output(part, i % 2, false))
            block.sections()
        }
        val first = block.sections().first()
        repeat(100) {
            block.editLine("column", 0)
            block.editLine("clear_right", 0)
            block.append(Output("$it%", null, true))
            val parts = block.sections()
            assertTrue(parts.first() === first)
            assertEquals("$history$it%", parts.flatMap { it.runs }.joinToString("") { it.text })
        }
        val raw = "中\r\nA\r\nB\r\n"
        for (i in 0..raw.length) {
            val line = CommandBlock(1, "seq")
            for (chunk in listOf(raw.take(i), raw.drop(i))) {
                val text = chunk.replace("\r\n", "\n")
                line.append(Output(text.removeSuffix("\r"), 12, true))
                if (text.endsWith('\r')) line.editLine("column", 0)
            }
            assertEquals("中\nA\nB\n", line.lines.joinToString("") { it.text })
        }
    }

    @Test fun capsAreIndependent() {
        val block = CommandBlock(1, "runs")
        repeat(8193) { block.append(Output("x", it % 2, false)) }
        assertTrue(block.truncated)
        assertEquals(8192, block.lines.size)
        val line = CommandBlock(2, "long")
        repeat(1024) { line.append(Output("x".repeat(64), null, false)) }
        assertTrue(!line.truncated)
        val beforeSeal = line.outputRevision
        line.append(Output("\n", null, false))
        assertTrue(line.truncated)
        assertTrue(line.outputRevision > beforeSeal)
        line.editLine("column", 0)
        line.editLine("clear_right", 0)
        line.append(Output("next", null, false))
        line.code = 0
        assertEquals("x".repeat(65536), line.lines.joinToString("") { it.text })
    }
}
