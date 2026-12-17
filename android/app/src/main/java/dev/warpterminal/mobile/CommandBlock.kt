package dev.warpterminal.mobile

import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue

internal data class Output(val text: String, val foreground: Int?, val bold: Boolean)

internal class CommandBlock(val id: Int, val command: String) {
    private data class Style(val foreground: Int?, val bold: Boolean)
    private data class Cell(val character: Int, val style: Style)

    // Only the current line is editable. Cache rendered runs by code point,
    // including the live prefix, and invalidate only the suffix an edit touches.
    private data class Run(val start: Int, val output: Output)
    private val runs = ArrayList<Run>()
    private var tail: StringBuilder? = null
    private var tailStart = 0
    private var tailStyle = Style(null, false)
    private var row = ArrayList<Cell>()
    private var completedLength = 0
    private var rendered = 0
    private var column = 0
    private var sealed = false
    val lines: List<Output> get() {
        return buildList {
            runs.forEach { add(it.output) }
            tail?.let { add(Output(it.toString(), tailStyle.foreground, tailStyle.bold)) }
        }
    }
    var outputRevision by mutableIntStateOf(0)
        private set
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
        renderThroughRow()
        commitTail()
        completedLength = rendered
        row = ArrayList()
        column = 0
        sealed = true
    }

    fun append(output: Output) {
        if (output.text.isEmpty() || sealed) return
        val style = Style(output.foreground, output.bold)
        if (row.isEmpty() && rendered >= completedLength &&
            (column == rendered - completedLength || output.text[0] == '\n')) {
            appendRuns(output.text, style)
            outputRevision++
            return
        }
        expandRow()
        var offset = 0
        if (column < row.size && output.text[0] != '\n') invalidate(column)
        while (offset < output.text.length) {
            val character = output.text.codePointAt(offset)
            offset += Character.charCount(character)
            if (character == '\n'.code) {
                if (completedLength + row.size < MAX_CHARACTERS) row.add(Cell(character, style))
                else truncated = true
                renderThroughRow()
                completedLength += row.size
                row.clear()
                column = 0
            } else if (column < MAX_CHARACTERS - completedLength) {
                while (row.size <= column) row.add(blank)
                row[column++] = Cell(character, style)
            } else {
                truncated = true
            }
        }
        renderThroughRow()
        outputRevision++
    }

    fun editLine(operation: String, targetColumn: Int) {
        if (sealed) return
        if (operation.startsWith("clear_")) expandRow()
        when (operation) {
            "column" -> column = targetColumn.coerceIn(0, MAX_CHARACTERS)
            "backspace" -> column = (column - 1).coerceAtLeast(0)
            "clear_right" -> if (column < row.size) {
                invalidate(column)
                row.subList(column, row.size).clear()
                renderThroughRow()
                outputRevision++
            }
            "clear_left" -> {
                invalidate(0)
                for (index in 0 until minOf(row.size, column + 1)) row[index] = blank
                renderThroughRow()
                outputRevision++
            }
            "clear_all" -> {
                invalidate(0)
                row.clear()
                renderThroughRow()
                outputRevision++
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
                tail = StringBuilder(last.output.text)
                runs.removeAt(runs.lastIndex)
            } else {
                if (runs.size >= MAX_RUNS) {
                    truncated = true
                    return false
                }
                tailStart = rendered
                tail = StringBuilder()
            }
        }
        return true
    }

    // Pure output needs no per-code-point editing objects. A carriage return
    // followed by a newline also appends at the end, regardless of the cursor.
    private fun appendRuns(value: String, style: Style) {
        var offset = 0
        var remaining = value.codePointCount(0, value.length)
        while (remaining > 0 && rendered < MAX_CHARACTERS && prepareTail(style)) {
            val count = minOf(remaining, RUN_LENGTH - (rendered - tailStart), MAX_CHARACTERS - rendered)
            val end = if (count == remaining) value.length else value.offsetByCodePoints(offset, count)
            checkNotNull(tail).append(value, offset, end)
            rendered += count
            remaining -= count
            offset = end
        }
        if (remaining > 0) {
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
        column = rendered - completedLength
    }

    // Materialize only the live line, and only on an actual destructive edit.
    private fun expandRow() {
        if (row.isNotEmpty() || rendered <= completedLength) return
        commitTail()
        var first = runs.lastIndex
        while (first > 0 && runs[first].start > completedLength) first--
        for (i in first..runs.lastIndex) {
            val run = runs[i]
            val text = run.output.text
            val style = Style(run.output.foreground, run.output.bold)
            var offset = text.offsetByCodePoints(0, maxOf(0, completedLength - run.start))
            while (offset < text.length) {
                val cp = text.codePointAt(offset)
                row.add(Cell(cp, style))
                offset += Character.charCount(cp)
            }
        }
    }

    private fun renderThroughRow() {
        if (rendered < completedLength) return // a previous line reached the style cap
        while (rendered < completedLength + row.size) {
            val style = row[rendered - completedLength].style
            if (!prepareTail(style)) return
            val text = checkNotNull(tail)
            do {
                text.appendCodePoint(row[rendered++ - completedLength].character)
            } while (rendered < completedLength + row.size && rendered - tailStart < RUN_LENGTH &&
                row[rendered - completedLength].style == style)
        }
    }

    private companion object {
        const val MAX_CHARACTERS = 64 * 1024
        const val RUN_LENGTH = 1024
        const val MAX_RUNS = 8_192
        val blank = Cell(' '.code, Style(null, false))
    }
}
