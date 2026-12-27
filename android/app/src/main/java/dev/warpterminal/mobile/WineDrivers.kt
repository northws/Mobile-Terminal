package dev.warpterminal.mobile

import java.io.File
import java.io.InputStream
import java.net.URL
import java.nio.file.Files
import java.nio.file.StandardCopyOption.ATOMIC_MOVE
import java.security.MessageDigest
import javax.net.ssl.HttpsURLConnection
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock

internal enum class WineDriver(val label: String, val library: String, val mount: String) {
    TURNIP("Turnip", "libvulkan_freedreno.so", "/opt/mt-turnip"),
    GL("Mesa Xlib", "libGL.so.1", "/opt/mt-gl");

    val required get() = when (this) {
        TURNIP -> listOf("vk_icdGetInstanceProcAddr", "/dev/kgsl-3d0", "VK_KHR_wayland_surface", "VK_KHR_xlib_surface")
        GL -> listOf("glXCreateContext", "glXGetProcAddress", "glXSwapBuffers", "freedreno", "zink", "softpipe")
    }
}

internal data class WineDriverBuild(val key: String, val version: String) {
    val label get() = "$version · ${key.take(8)}"
}

internal class WineDrivers(private val base: File) {
    private val lock = Mutex()
    private val sha = Regex("[a-f0-9]{64}")
    private val mesa = Regex("Mesa ([0-9]{1,3}\\.[0-9]{1,3}\\.[0-9]{1,3})\\u0000")
    private fun directory(type: WineDriver) = File(base, "drivers/${type.name}")
    private fun identify(type: WineDriver, dir: File): WineDriverBuild? {
        if (!sha.matches(dir.name) || !File(dir, type.library).isFile) return null
        val version = File(dir, "version").takeIf { it.isFile && it.length() in 1..20 }?.readText() ?: return null
        return WineDriverBuild(dir.name, version)
    }
    fun list(type: WineDriver) = directory(type).listFiles().orEmpty().mapNotNull { identify(type, it) }.sortedBy { it.version }
    fun resolve(type: WineDriver, key: String): File {
        require(sha.matches(key))
        return File(directory(type), key).also { check(identify(type, it) != null) { "驱动缺失，请重新导入或切回内置版本" } }
    }

    // A driver runs native code. Require a separately supplied digest and never auto-enable downloads.
    suspend fun install(type: WineDriver, expected: String, source: () -> InputStream): WineDriverBuild = lock.withLock {
        require(sha.matches(expected)) { "请输入 64 位 SHA-256" }
        val parent = directory(type)
        val target = File(parent, expected)
        val stage = File(parent, ".install")
        cleanWineTree(stage)
        check(stage.mkdirs())
        try {
            val digest = MessageDigest.getInstance("SHA-256")
            val lib = File(stage, type.library)
            val missing = (type.required + "libc.so.6").toMutableSet()
            var version: String? = null
            source().buffered().use { input ->
                lib.outputStream().buffered().use { output ->
                    val buffer = ByteArray(128 * 1024)
                    var total = 0
                    var last = ""
                    while (true) {
                        currentCoroutineContext().ensureActive()
                        val n = input.read(buffer)
                        if (n < 0) break
                        total += n
                        require(total <= 64 * 1024 * 1024) { "驱动超过 64 MiB" }
                        output.write(buffer, 0, n)
                        digest.update(buffer, 0, n)
                        val block = last + String(buffer, 0, n, Charsets.ISO_8859_1)
                        if (version == null) version = mesa.find(block)?.groupValues?.get(1)
                        missing.removeAll { "$it\u0000" in block }
                        last = block.takeLast(96)
                    }
                }
            }
            require(digest.digest().joinToString("") { "%02x".format(it) } == expected) { "驱动 SHA-256 校验失败" }
            val elf = ByteArray(20)
            lib.inputStream().use { java.io.DataInputStream(it).readFully(elf) }
            require(elf.take(6) == byteArrayOf(127, 69, 76, 70, 2, 1).toList() &&
                elf.sliceArray(16..19).contentEquals(byteArrayOf(3, 0, -73, 0)) && missing.isEmpty()) {
                "需要 ARM64 glibc ${type.label} 驱动，不能使用 Android 驱动 ZIP"
            }
            val build = WineDriverBuild(expected, requireNotNull(version) { "未识别到 Mesa 版本" })
            if (type == WineDriver.TURNIP) File(stage, "turnip.json").writeText(
                """{"file_format_version":"1.0.0","ICD":{"library_path":"${type.mount}/${type.library}","api_version":"1.4.363"}}""")
            File(stage, "version").writeText(build.version)
            currentCoroutineContext().ensureActive()
            if (target.isDirectory) check(identify(type, target) == build) { "已有版本文件损坏" }
            else Files.move(stage.toPath(), target.toPath(), ATOMIC_MOVE)
            build
        } finally { cleanWineTree(stage) }
    }

    suspend fun download(type: WineDriver, expected: String, url: String): WineDriverBuild {
        val address = URL(url)
        require(address.protocol == "https" && address.host.isNotEmpty() && address.userInfo == null) { "需要 HTTPS 直链" }
        val conn = address.openConnection() as HttpsURLConnection
        try {
            conn.connectTimeout = 20000
            conn.readTimeout = 60000
            check(conn.responseCode == 200 && conn.url.protocol == "https") { "驱动下载失败（HTTP ${conn.responseCode}）" }
            return install(type, expected) { conn.inputStream }
        } finally { conn.disconnect() }
    }
}
