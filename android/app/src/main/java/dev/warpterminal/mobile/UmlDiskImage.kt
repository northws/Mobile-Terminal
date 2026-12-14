package dev.warpterminal.mobile

import java.io.File
import java.io.IOException
import java.io.InputStream
import java.io.RandomAccessFile
import java.security.DigestInputStream
import java.security.MessageDigest
import java.util.zip.GZIPInputStream

internal object UmlDiskImage {
    fun inflate(source: InputStream, destination: File, expectedSha256: String, expectedBytes: Long,
        checkCancelled: () -> Unit = {}) {
        val digest = MessageDigest.getInstance("SHA-256")
        try {
            val compressed = DigestInputStream(source, digest)
            GZIPInputStream(compressed.buffered(), 128 * 1024).use { input ->
                RandomAccessFile(destination, "rw").use { target ->
                    target.setLength(0)
                    val buffer = ByteArray(64 * 1024)
                    var offset = 0L
                    while (true) {
                        checkCancelled()
                        val count = input.read(buffer)
                        if (count < 0) break
                        if (offset + count > expectedBytes) throw IOException("UML 磁盘解压后超过预期大小")
                        var nonZero = false
                        for (index in 0 until count) {
                            if (buffer[index].toInt() != 0) {
                                nonZero = true
                                break
                            }
                        }
                        if (nonZero) {
                            target.seek(offset)
                            target.write(buffer, 0, count)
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
