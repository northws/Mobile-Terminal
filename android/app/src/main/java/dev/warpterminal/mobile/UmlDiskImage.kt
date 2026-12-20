package dev.warpterminal.mobile

import java.io.File
import java.io.IOException
import java.io.InputStream
import java.io.RandomAccessFile
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.nio.channels.FileChannel
import java.nio.file.LinkOption
import java.nio.file.StandardOpenOption
import java.security.DigestInputStream
import java.security.MessageDigest
import java.util.zip.GZIPInputStream

internal object UmlDiskImage {
    fun capacity(bytes: Long): Int? = (bytes / GIB).toInt().takeIf {
        it in diskRange && bytes == it * GIB
    }

    // Never write ext4 metadata from Android. The mounted guest grows its own
    // filesystem. Read the block count again on next boot to recover after interruption.
    fun prepareCapacity(disk: File, requested: Int): Boolean {
        require(requested in diskRange)
        return FileChannel.open(disk.toPath(), StandardOpenOption.READ, StandardOpenOption.WRITE,
            LinkOption.NOFOLLOW_LINKS).use { file ->
            val size = file.size()
            val existing = capacity(size) ?: throw IOException("虚拟磁盘大小异常")
            if (requested < existing) throw IOException("不支持缩小已安装的磁盘")
            if (existing == diskRange.first && requested == existing) return@use false
            val sb = ByteBuffer.allocate(1024).order(ByteOrder.LITTLE_ENDIAN)
            file.position(1024)
            while (sb.hasRemaining()) if (file.read(sb) < 0) throw IOException("无法读取 ext4 超级块")
            val shift = sb.getInt(24)
            if ((sb.getShort(56).toInt() and 65535) != 0xef53 || shift !in 0..6) {
                throw IOException("无法识别 ext4 磁盘")
            }
            val block = 1024L shl shift
            val blocks = sb.getInt(4).toLong() and 0xffffffffL
            if (blocks !in (diskRange.first * GIB / block)..(size / block) || sb.getInt(336) != 0) {
                throw IOException("ext4 容量异常，已保留原文件")
            }
            val target = requested * GIB
            if (size < target) {
                // A single byte beyond EOF extends the sparse file. Opening without
                // CREATE and never truncating also protects an existing image on retry.
                file.position(target - 1)
                if (file.write(ByteBuffer.wrap(byteArrayOf(0))) != 1) throw IOException("虚拟磁盘扩容失败")
                file.force(true)
            }
            blocks * block < target
        }
    }

    fun inflate(source: InputStream, destination: File, expectedSha256: String, expectedBytes: Long,
        checkCancelled: () -> Unit = {}) {
        val digest = MessageDigest.getInstance("SHA-256")
        try {
            val compressed = DigestInputStream(source, digest)
            GZIPInputStream(compressed.buffered(128 * 1024), 128 * 1024).use { input ->
                RandomAccessFile(destination, "rw").use { target ->
                    target.setLength(0)
                    val buffer = ByteArray(256 * 1024)
                    val sourceWords = ByteBuffer.wrap(buffer).order(ByteOrder.nativeOrder()).asLongBuffer()
                    val words = LongArray(buffer.size / 8)
                    var offset = 0L
                    var filePos = 0L
                    while (true) {
                        checkCancelled()
                        var count = 0
                        while (count < buffer.size) {
                            val n = input.read(buffer, count, buffer.size - count)
                            if (n < 0) break
                            count += n
                        }
                        if (count == 0) break
                        if (offset + count > expectedBytes) throw IOException("UML 磁盘解压后超过预期大小")
                        sourceWords.position(0)
                        sourceWords.get(words, 0, count / 8)
                        var start = -1
                        for (block in 0 until count step 4096) {
                            val end = minOf(count, block + 4096)
                            var i = block
                            while (i + 8 <= end && words[i / 8] == 0L) i += 8
                            while (i < end && buffer[i] == 0.toByte()) i++
                            if (i < end && start < 0) start = block
                            if (start >= 0 && (i == end || end == count)) {
                                val stop = if (i == end) block else end
                                if (filePos != offset + start) target.seek(offset + start)
                                target.write(buffer, start, stop - start)
                                filePos = offset + stop
                                start = -1
                            }
                        }
                        offset += count
                    }
                    if (offset != expectedBytes) throw IOException("UML 磁盘解压后大小不符")
                    target.setLength(offset)
                    target.fd.sync()
                }
            }
            val actual = digest.digest().joinToString("") { "%02x".format(it) }
            if (actual != expectedSha256) throw IOException("UML Debian Docker 磁盘校验失败")
        } catch (failure: Exception) {
            destination.delete()
            throw failure
        }
    }
}
