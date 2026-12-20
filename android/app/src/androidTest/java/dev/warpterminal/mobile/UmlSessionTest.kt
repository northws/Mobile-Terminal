package dev.warpterminal.mobile

import android.content.ContextWrapper
import android.os.Bundle
import androidx.test.ext.junit.runners.AndroidJUnit4
import androidx.test.platform.app.InstrumentationRegistry
import java.io.DataOutputStream
import java.io.File
import java.nio.file.Files
import java.util.concurrent.Executors
import java.util.concurrent.TimeUnit
import kotlinx.coroutines.runBlocking
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Assume.assumeTrue
import org.junit.Test
import org.junit.runner.RunWith

@RunWith(AndroidJUnit4::class)
class UmlSessionTest {
    // Opt in to downloading APT indexes and hello-world. Never use an installed user's disk.
    @Test fun offlineInstallBootAndVerify() = runBlocking {
        assumeTrue(InstrumentationRegistry.getArguments().getString("uml") == "true")
        assertTrue("UML needs ARM64 Android 11+ and a 4 or 16 KiB page size", umlSupported())
        val instrumentation = InstrumentationRegistry.getInstrumentation()
        val context = instrumentation.targetContext
        val gpu = InstrumentationRegistry.getArguments().getString("gpu") == "true"
        val media = InstrumentationRegistry.getArguments().getString("media") == "true"
        require(!media || gpu)
        val vulkan = InstrumentationRegistry.getArguments().getString("vulkan") == "true"
        val turnip = InstrumentationRegistry.getArguments().getString("turnip") == "true"
        val dockerHello = InstrumentationRegistry.getArguments().getString("dockerHello") == "true"
        require(!dockerHello || !gpu)
        require(!turnip || vulkan)
        require(!vulkan || gpu)
        // ADB reverse terminates on Android loopback, exposed by umnetx over TCP at 10.0.2.3.
        // Scope the opt-in relay to this fresh test disk. Debian HTTPS and APT stay direct.
        val proxy = InstrumentationRegistry.getArguments().getString("dockerRelayPort")?.let {
            val port = it.toInt()
            require(port in 1024..65535)
            "HTTPS_PROXY=http://10.0.2.3:$port NO_PROXY=deb.debian.org "
        }.orEmpty()
        val stages = listOf("kernel", "files", "dns", "https", "apt", "daemon", "pull", "run")
        var stage = "boot"
        fun record(label: String) {
            stage = label
            instrumentation.sendStatus(2, Bundle().apply { putString("umlStage", label) })
        }
        val temp = Files.createTempDirectory(context.filesDir.toPath(), "vm").toFile()
        val args = InstrumentationRegistry.getArguments()
        val config = UmlResources(
            args.getString("umlCpus")?.toInt() ?: 1,
            args.getString("umlMemoryMiB")?.toInt() ?: 2048,
            args.getString("umlDiskGiB")?.toInt() ?: 16,
            args.getString("umlParallel") == "true",
        )
        val benchmark = args.containsKey("umlParallel") && config.cpus in parallelCpuRange
        val isolated = object : ContextWrapper(context) {
            override fun getSharedPreferences(name: String, mode: Int) =
                context.getSharedPreferences(temp.name, mode)
            override fun getFilesDir(): File = temp
            override fun getCacheDir(): File = temp
        }
        val runtime = UmlEnvironment(isolated)
        val reader = Executors.newSingleThreadExecutor()
        try {
            require(runtime.limits.accepts(config))
            runtime.setResourcesWhileStopped(config)
            assertEquals(config, UmlEnvironment(isolated).resources)
            record("install")
            runtime.install { _, _ -> }
            assertTrue(runtime.installed())
            val downloads = File(runtime.home, "Downloads").apply { mkdirs() }
            File(downloads, "host").writeText("exchange")
            instrumentation.context.assets.open("flatpak-smoke.sh").use { input ->
                File(downloads, "flatpak-smoke.sh").outputStream().use { input.copyTo(it) }
            }
            if (benchmark) instrumentation.context.assets.open("uml-compress.py").use { input ->
                File(downloads, "uml-compress.py").outputStream().use { input.copyTo(it) }
            }
            // Force multiple 4 KiB host batches and multiple guest readdir calls.
            val entries = File(downloads, "entries").apply { mkdir() }
            repeat(512) { File(entries, "鏂囦欢 $it-" + "x".repeat(96)).createNewFile() }
            record("boot")
            runtime.beginSession()
            runtime.setResourcesWhileStopped(UmlResources(1, 1024))
            assertEquals(config, runtime.resources)
            val process = runtime.spawn()
            try {
                if (gpu) {
                    record("virgl")
                    runtime.startVirgl(enableIcd = vulkan)
                }
                val verified = reader.submit<Boolean> {
                    val sink = DataOutputStream(process.outputStream)
                    var sent = false
                    var outputChecked = false
                    var mediaChecked = !media
                    var computeChecked = !vulkan
                    var icdDevice = !vulkan
                    var capabilityChecks = 0
                    var dispatchChecked = !vulkan
                    var turnipDevice = false
                    var turnipChecked = !turnip
                    var cpuChecked = false
                    var compressionChecked = !benchmark
                    var passed = false
                    process.inputStream.bufferedReader().useLines { lines ->
                        for (line in lines) {
                            if (!sent && line.contains("Mobile Terminal UML Debian.")) {
                                sent = true
                                record("exchange")
                                // Separate the marker from the prompt and any partial progress line.
                                // Echoing the command itself must never look like a completed test.
                                val check = if (gpu) {
                                    record("guest-shader")
                                    "EGL_PLATFORM=surfaceless timeout 60 uml-gpu /usr/local/bin/uml-gpu-probe" +
                                        (if (vulkan) " && uml-gpu --vulkan-check && timeout 60 uml-gpu --vulkan uml-vk-dispatch" else "") +
                                        (if (turnip) " && timeout 60 uml-gpu --turnip uml-vk-dispatch" else "") +
                                        (if (media) " && timeout 90 uml-media --check" else "")
                                } else if (dockerHello) {
                                    record("pull")
                                    "uml-docker-hello --allow-mirror"
                                } else "sudo -n ${proxy}mobile-terminal-verify"
                                // Repeated directory opens on SMP used to panic in Bionic closedir.
                                val directoryCheck = "python3 -I -c 'import os; " +
                                    "expected={f\"鏂囦欢 {i}-\"+\"x\"*96 for i in range(512)}; " +
                                    "names=os.listdir(\"/host/Downloads/entries\"); " +
                                    "assert len(names)==512 and set(names)==expected; " +
                                    "assert all(\"Downloads\" in os.listdir(\"/host\") for _ in range(25000))'"
                                val cpuCheck = if (benchmark) {
                                    val active = if (config.parallelStub) "" else "! "
                                    "timeout 120 python3 -I ~/Downloads/uml-compress.py && " +
                                        "${active}sudo -n dmesg | grep -F 'UML parallel stub: worker pool active' >/dev/null && "
                                } else ""
                                val command = ("printf '\\nUML-RESOURCES %s %s\\n' \"\$(getconf _NPROCESSORS_ONLN)\" " +
                                    "\"\$(awk '/^MemTotal:/ {print \$2}' /proc/meminfo)\"; " +
                                    "test \$(uml-jobs) -ge 1 && test \$(uml-jobs) -le \$(nproc) && " +
                                    "test \$(uml-jobs --interactive) -ge 1 && test \$(UML_JOB_MIB=999999 uml-jobs) = 1 && " +
                                    "test \$(cat /proc/1/comm) = systemd && systemctl is-active --quiet dbus && " +
                                    "systemctl --user is-active --quiet dbus.socket && bash ~/Downloads/flatpak-smoke.sh && " +
                                    "test \$(id -u) = 1000 && test \$(sudo -n id -u) = 0 && " +
                                    "test ! -r /mnt/mobile-terminal-control && test \$HOME = /home/desktop && " +
                                    // Read the mounted ext4 superblock, not just the backing device size.
                                    "sudo -n python3 -I -c 'import struct; f=open(\"/dev/ubda\",\"rb\"); " +
                                    "f.seek(1024); s=f.read(1024); word=lambda i:struct.unpack_from(\"<I\",s,i)[0]; " +
                                    "assert word(4)*(1024<<word(24))==${config.diskGiB * GIB}' && " +
                                    "$cpuCheck$directoryCheck && cp ~/Downloads/host /host/guest && $check " +
                                    "&& result=OK || result=FAIL; printf '\\nUML-TEST-%s\\n' \"\$result\"\r").toByteArray()
                                sink.writeInt(command.size)
                                sink.write(command)
                                sink.flush()
                            }
                            if (line.startsWith("UML-RESOURCES ")) {
                                val fields = line.split(' ')
                                val online = fields.getOrNull(1)?.toIntOrNull()
                                val totalKiB = fields.getOrNull(2)?.toLongOrNull()
                                instrumentation.sendStatus(2, Bundle().apply {
                                    putString("guestResources", "online=$online totalKiB=$totalKiB requested=$config")
                                })
                                // Linux reserves some of mem= for the kernel and allocator metadata.
                                val requested = config.memoryMiB * 1024L
                                cpuChecked = online == config.cpus && totalKiB != null &&
                                    totalKiB in (requested * 2 / 3)..requested
                            }
                            if (line.startsWith("UML-CHECK ")) {
                                val name = line.removePrefix("UML-CHECK ")
                                if (name in stages) record(name)
                            }
                            if (line.startsWith("UML-COMPRESS ")) {
                                val status = runBlocking { runtime.cpuStatus() }
                                compressionChecked = status == UmlCpuStatus(config.cpus, "SECCOMP", config.parallelStub, false)
                                instrumentation.sendStatus(2, Bundle().apply {
                                    putString("guestCPU", line.take(240))
                                    putString("hostCPU", status.toString())
                                })
                            }
                            if (gpu && (line.startsWith("Guest GPU:") || line.startsWith("Frame ") ||
                                    line.startsWith("GPU check failed:"))) {
                                instrumentation.sendStatus(2, Bundle().apply { putString("guestGL", line.take(180)) })
                            }
                            if (gpu && line == "UML GPU shader readback passed.") {
                                outputChecked = true
                                record("shader-readback")
                            }
                            if (media && line.startsWith("MediaCodec ")) {
                                instrumentation.sendStatus(2, Bundle().apply { putString("guestMedia", line.take(160)) })
                                if (line == "MediaCodec AVC: 12 I420 frames verified.") mediaChecked = true
                            }
                            if (vulkan && line.startsWith("Android Vulkan ")) {
                                instrumentation.sendStatus(2, Bundle().apply { putString("hostVulkan", line.take(320)) })
                                computeChecked = line.endsWith("256 compute results verified.")
                                if (computeChecked) record("vulkan-compute")
                            }
                            if (vulkan && line.startsWith("Vulkan 1.1 GPU ")) {
                                val adreno = "Adreno" in line && "vendor 0x5143" in line
                                if ("Turnip" in line) turnipDevice = adreno else icdDevice = adreno
                                instrumentation.sendStatus(2, Bundle().apply { putString("guestVulkan", line.take(320)) })
                            }
                            if (vulkan && line.startsWith("Instance 1.1 subgroup=") && line.endsWith("dedicated=ok")) {
                                instrumentation.sendStatus(2, Bundle().apply { putString("guestVulkanFeatures", line.take(120)) })
                                capabilityChecks++
                            }
                            if (vulkan && line.startsWith("maintenance3=ok ")) {
                                instrumentation.sendStatus(2, Bundle().apply { putString("guestShaderFeatures", line.take(100)) })
                            }
                            if (vulkan && line == "Guest SPIR-V: 1024 results verified.") {
                                if (turnipDevice) {
                                    turnipChecked = true
                                    record("turnip-spirv")
                                } else if (icdDevice) {
                                    dispatchChecked = true
                                    record("guest-spirv")
                                }
                            }
                            if (!gpu && line.contains("Hello from Docker!")) {
                                outputChecked = true
                                record("container-output")
                            }
                            if (line == "UML-TEST-OK" || line == "UML-TEST-FAIL") {
                                passed = line == "UML-TEST-OK" && cpuChecked && compressionChecked && outputChecked && computeChecked &&
                                    icdDevice && dispatchChecked && turnipChecked && mediaChecked &&
                                    (!vulkan || capabilityChecks == if (turnip) 2 else 1)
                                if (passed) record("shutdown")
                                runtime.request(UmlAction.SHUTDOWN)
                            }
                        }
                    }
                    passed
                }
                val success = verified.get(20, TimeUnit.MINUTES)
                assertTrue("UML verification failed during $stage", success)
                assertTrue(process.waitFor(30, TimeUnit.SECONDS))
                assertEquals(0, process.exitValue())
                // systemd and standalone init have different shutdown logs.
                // Read the ext4 valid-state and journal recovery flags after exit.
                java.io.RandomAccessFile(File(temp, "uml/debian.ext4"), "r").use { disk ->
                    disk.seek(1024L + 56)
                    assertEquals(0x53, disk.readUnsignedByte())
                    assertEquals(0xef, disk.readUnsignedByte())
                    assertEquals(1, disk.readUnsignedByte() and 3)
                    disk.seek(1024L + 96)
                    assertEquals(0, disk.readUnsignedByte() and 4)
                }
                assertEquals("exchange", File(runtime.home, "guest").readText())
                if (gpu) {
                    val driver = runtime.gpuDriver.orEmpty()
                    instrumentation.sendStatus(2, Bundle().apply { putString("hostGL", driver) })
                    assertTrue(driver, "Qualcomm" in driver && "Adreno" in driver)
                }
                record("verified")
            } finally {
                if (process.isAlive) {
                    runtime.request(UmlAction.SHUTDOWN)
                    if (!process.waitFor(90, TimeUnit.SECONDS)) process.destroy()
                }
                runtime.guestExited(process)
            }
        } finally {
            reader.shutdownNow()
            context.deleteSharedPreferences(temp.name)
            temp.deleteRecursively()
        }
    }
}
