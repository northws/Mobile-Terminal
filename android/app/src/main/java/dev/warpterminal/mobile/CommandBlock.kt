package dev.warpterminal.mobile

import com.termux.terminal.WcWidth
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue

internal data class Output(val text: String, val foreground: Int?, val bold: Boolean) : BackendEvent

internal class CommandBlock(val id: Int, val command: String, private val batched: Boolean = false,
                            private val onTruncated: () -> Unit = {}) {
    private data class Style(val foreground: Int?, val bold: Boolean)
    private class Glyph(val start: Int, val width: Int, val cp: Int, val style: Style) {
        var marks: MutableList<Pair<Int, Style>>? = null
    }

    // Only the current line is editable. Cache rendered runs by code point,
    // including the live prefix, and invalidate only the suffix an edit touches.
    private data class Run(val start: Int, val output: Output)
    private val runs = ArrayList<Run>()
    private var tail: StringBuilder? = null
    private var tailStart = 0
    private var tailStyle = Style(null, false)
    // A null row is the append-only fast path. Each occupied display column
    // in an edited line references its lead glyph, including HT and wide tails.
    private var row: ArrayList<Glyph?>? = null
    // When each code point spans one column we can invalidate by column.
    private var simpleRow = true
    private var marks = 0
    private var completedLength = 0
    private var rendered = 0
    private var column = -1
    private var sealed = false
    private var dirtyFrom = Int.MAX_VALUE
    private fun materialize() {
        if (dirtyFrom == Int.MAX_VALUE) return
        render(checkNotNull(row), dirtyFrom)
        dirtyFrom = Int.MAX_VALUE
    }
    val lines: List<Output> get() {
        materialize()
        return buildList {
            runs.forEach { add(it.output) }
            tail?.let { add(Output(it.toString(), tailStyle.foreground, tailStyle.bold)) }
        }
    }
    class Section(val runs: List<Output>) {
        var annotated: androidx.compose.ui.text.AnnotatedString? = null
    }
    private val history = ArrayList<Section>()
    private var frozen = 0

    // Freeze at real line boundaries only. The last run may be reopened by
    // prepareTail, so locate the first live code point on every snapshot.
    fun sections(): List<Section> {
        materialize()
        val live = ArrayList<Output>()
        var length = 0
        fun add(start: Int, value: Output) {
            val text = value.text
            var at = text.offsetByCodePoints(0, (frozen - start).coerceAtLeast(0))
            if (at == text.length) return
            val lf = if (length + text.length - at >= 2048 || live.size >= 256) text.lastIndexOf('\n') else -1
            if (lf >= at) {
                live.add(value.copy(text = text.substring(at, lf + 1)))
                history.add(Section(live.toList()))
                frozen = start + text.codePointCount(0, lf + 1)
                live.clear()
                length = 0
                at = lf + 1
            }
            if (at < text.length) {
                live.add(if (at == 0) value else value.copy(text = text.substring(at)))
                length += text.length - at
            }
        }
        val index = runs.binarySearchBy(frozen) { it.start }
        val first = if (index >= 0) index else (-index - 2).coerceAtLeast(0)
        for (i in first..runs.lastIndex) {
            if (i == runs.lastIndex && tail != null && tailStart <= frozen) break
            add(runs[i].start, runs[i].output)
        }
        tail?.let { add(tailStart, Output(it.toString(), tailStyle.foreground, tailStyle.bold)) }
        return if (live.isEmpty()) history.toList() else history + Section(live)
    }

    var outputRevision by mutableIntStateOf(0)
        private set
    private var pendingRevision = false
    private fun changed() {
        pendingRevision = true
        if (!batched) publish()
    }

    fun publish() {
        if (!pendingRevision) return
        pendingRevision = false
        outputRevision++
    }

    var truncated by mutableStateOf(false)
        private set
    private var exitCode by mutableStateOf<Int?>(null)
    var code: Int?
        get() = exitCode
        set(value) {
            if (value != null) seal()
            exitCode = value
        }

    fun seal() {
        if (sealed) return
        materialize()
        commitTail()
        completedLength = rendered
        row = null
        column = 0
        sealed = true
        publish()
        if (truncated) onTruncated()
    }

    fun append(output: Output) {
        if (output.text.isEmpty() || sealed) return
        val style = Style(output.foreground, output.bold)
        val value = output.text
        if (value[0] == '\n' || column < 0 || (column == row?.size && !truncated &&
                WcWidth.width(value.codePointAt(0)) > 0)) {
            materialize()
            row = null
            marks = 0
            appendRuns(value, style)
        } else {
            val end = value.indexOf('\n').let { if (it < 0) value.length else it }
            val cells = expandRow()
            val from = minOf(column, cells.size)
            var offset = 0
            while (offset < end) {
                val cp = value.codePointAt(offset)
                offset += Character.charCount(cp)
                if (cp == 9) {
                    // HT moves the cursor. Only materialize the gap when text follows.
                    column = minOf(MAX_COLUMNS, column + 8 - column % 8)
                } else put(cells, cp, style)
            }
            dirtyFrom = minOf(dirtyFrom, from)
            if (end < value.length) {
                materialize()
                row = null
                marks = 0
                appendRuns(value.substring(end), style)
            }
        }
        changed()
    }

    fun editLine(operation: String, targetColumn: Int) {
        if (sealed) return
        when (operation) {
            "column" -> column = targetColumn.coerceIn(0, MAX_COLUMNS)
            "backspace" -> {
                if (column < 0) expandRow()
                column = (column - 1).coerceAtLeast(0)
            }
            "clear_right", "clear_left", "clear_all" -> {
                val cells = expandRow()
                when (operation) {
                    "clear_right" -> if (column < cells.size) {
                        for (i in column until cells.size) erase(cells, i)
                        cells.subList(column, cells.size).clear()
                    }
                    "clear_left" -> for (i in 0 until minOf(cells.size, column + 1)) erase(cells, i)
                    else -> { cells.clear(); marks = 0 }
                }
                dirtyFrom = minOf(dirtyFrom, if (operation == "clear_right") minOf(column, cells.size) else 0)
                changed()
            }
        }
    }

    private fun invalidate(from: Int) {
        val end = completedLength + from
        if (rendered <= end) return
        commitTail()
        while (runs.isNotEmpty() && runs.last().start >= end) runs.removeAt(runs.lastIndex)
        if (runs.isNotEmpty()) {
            val last = runs.last()
            val text = last.output.text
            val keep = text.offsetByCodePoints(0, end - last.start)
            runs[runs.lastIndex] = last.copy(output = last.output.copy(text = text.substring(0, keep)))
        }
        rendered = end
    }

    private fun commitTail() {
        val text = tail ?: return
        runs.add(Run(tailStart, Output(text.toString(), tailStyle.foreground, tailStyle.bold)))
        tail = null
    }

    private fun prepareTail(style: Style): Boolean {
        if (tailStyle != style || rendered - tailStart >= RUN_LENGTH) commitTail()
        if (tail == null) {
            val last = runs.lastOrNull()
            tailStyle = style
            if (last != null && rendered - last.start < RUN_LENGTH &&
                last.output.foreground == style.foreground && last.output.bold == style.bold) {
                tailStart = last.start
                tail = StringBuilder(RUN_LENGTH).append(last.output.text)
                runs.removeAt(runs.lastIndex)
            } else {
                if (runs.size >= MAX_RUNS) {
                    truncated = true
                    return false
                }
                tailStart = rendered
                tail = StringBuilder(RUN_LENGTH)
            }
        }
        return true
    }

    // Pure output needs no per-code-point editing objects. A carriage return
    // followed by a newline also appends at the end, regardless of the cursor.
    private fun appendRuns(value: String, style: Style) {
        var offset = 0
        var remaining = value.codePointCount(0, value.length)
        val singleUnits = remaining == value.length
        while (remaining > 0 && rendered < MAX_CHARACTERS && prepareTail(style)) {
            val count = minOf(remaining, RUN_LENGTH - (rendered - tailStart), MAX_CHARACTERS - rendered)
            val end = if (singleUnits) offset + count else if (count == remaining) value.length else value.offsetByCodePoints(offset, count)
            checkNotNull(tail).append(value, offset, end)
            rendered += count
            remaining -= count
            offset = end
        }
        if (remaining > 0) {
            if (!truncated) pendingRevision = true
            truncated = true
            // A discarded LF still ends the visible line. Later CR/erase
            // events belong to a different line and must not edit history.
            if (value.indexOf('\n', offset) >= 0) {
                seal()
                return
            }
        }
        val newline = value.lastIndexOf('\n', offset - 1)
        if (newline >= 0) completedLength = rendered - value.codePointCount(newline + 1, offset)
        column = -1
    }

    // Materialize only the live line, and only on an actual destructive edit.
    private fun expandRow(): ArrayList<Glyph?> {
        row?.let { return it }
        val cells = ArrayList<Glyph?>()
        row = cells
        simpleRow = true
        val cursor = column
        column = 0
        commitTail()
        var first = runs.lastIndex
        while (first > 0 && runs[first].start > completedLength) first--
        for (i in first.coerceAtLeast(0)..runs.lastIndex) {
            val run = runs[i]
            val text = run.output.text
            val style = Style(run.output.foreground, run.output.bold)
            var offset = text.offsetByCodePoints(0, maxOf(0, completedLength - run.start))
            while (offset < text.length) {
                val cp = text.codePointAt(offset)
                put(cells, cp, style)
                offset += Character.charCount(cp)
            }
        }
        if (cursor >= 0) column = cursor
        return cells
    }

    private fun erase(cells: ArrayList<Glyph?>, index: Int) {
        val glyph = cells[index] ?: return
        marks -= glyph.marks?.size ?: 0
        for (i in glyph.start until glyph.start + glyph.width) cells[i] = null
    }

    private fun put(cells: ArrayList<Glyph?>, cp: Int, style: Style) {
        val width = if (cp == 9) 8 - column % 8 else WcWidth.width(cp).coerceAtLeast(0)
        if (width != 1 || cp == 9) simpleRow = false
        if (width == 0) {
            if (column == 0 || column > cells.size) return
            if (marks >= MAX_CHARACTERS) { truncated = true; return }
            val glyph = cells[column - 1] ?: Glyph(column - 1, 1, 32, plain).also { cells[column - 1] = it }
            (glyph.marks ?: ArrayList<Pair<Int, Style>>().also { glyph.marks = it }).add(cp to style)
            marks++
            return
        }
        if (column + width > MAX_COLUMNS) { truncated = true; return }
        while (cells.size < column + width) cells.add(null)
        val glyph = Glyph(column, width, cp, style)
        repeat(width) {
            erase(cells, column)
            cells[column++] = glyph
        }
    }

    private fun render(cells: ArrayList<Glyph?>, from: Int) {
        val first = if (simpleRow && !truncated) from else 0
        invalidate(first)
        fun emit(cp: Int, style: Style): Boolean {
            if (rendered >= MAX_CHARACTERS || !prepareTail(style)) { truncated = true; return false }
            checkNotNull(tail).appendCodePoint(cp)
            rendered++
            return true
        }
        for (i in first until cells.size) {
            val glyph = cells[i]
            if (glyph == null) {
                if (!emit(32, plain)) return
            } else if (glyph.start == i) {
                if (!emit(glyph.cp, glyph.style)) return
                glyph.marks?.forEach { (cp, style) -> if (!emit(cp, style)) return }
            }
        }
    }

    private companion object {
        const val MAX_CHARACTERS = 64 * 1024
        const val RUN_LENGTH = 1024
        const val MAX_RUNS = 8_192
        const val MAX_COLUMNS = MAX_CHARACTERS * 8
        val plain = Style(null, false)
    }
}
