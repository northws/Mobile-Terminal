package dev.warpterminal.mobile

import org.junit.Assert.*
import org.junit.Test

class WineInputTest {
    @Test fun onlyOfficeHelpersWithANamedWindowFromTheSameProcessDeferFocus() {
        fun window(id: Int, title: String, pid: Int = 45, container: Int? = 5) =
            GraphicsTab(id, "host-$id", title, false).apply { processId = pid; wineContainer = container }
        val dialog = window(1, "登录以设置 Office")
        for (title in listOf("winword.exe", "EXCEL.EXE", "powerpnt.exe")) {
            val helper = window(2, title)
            val tabs = listOf(dialog, helper)
            assertTrue(helper.deferOfficeFocus(tabs))
            assertFalse(dialog.deferOfficeFocus(tabs))
            assertFalse(helper.deferOfficeFocus(listOf(helper, window(3, "Linux 窗口"))))
            assertFalse(helper.deferOfficeFocus(listOf(window(3, "登录", pid = 46))))
            assertFalse(helper.deferOfficeFocus(listOf(window(3, "登录", container = 6))))
            assertFalse(helper.deferOfficeFocus(listOf(window(3, "登录").apply { error = "closed" })))
            assertFalse(helper.deferOfficeFocus(listOf(window(3, "登录").apply { pending = true })))
            helper.title = "另存为"
            assertFalse(helper.deferOfficeFocus(tabs))
        }
        assertFalse(window(2, "notepad.exe").deferOfficeFocus(listOf(dialog)))
        assertFalse(window(2, "winword.exe", container = null).deferOfficeFocus(listOf(window(3, "登录", container = null))))
        assertFalse(window(2, "winword.exe", pid = 0).deferOfficeFocus(listOf(window(3, "登录", pid = 0))))
    }

    @Test fun fractionsDoNotLeakAcrossAxesGesturesOrWindows() {
        val a = WineWheel()
        val b = WineWheel()
        val events = mutableListOf<Pair<Float, Float>>()
        val emit: (Float, Float) -> Unit = { v, h -> events.add(v to h) }
        repeat(3) { a.move(-.25f, .5f, emit) }
        b.move(-.25f, 0f, emit)
        a.move(-.25f, -.5f, emit)
        a.reset()
        a.move(.75f, -.5f, emit)
        a.move(Float.NaN, Float.POSITIVE_INFINITY, emit)
        a.move(1.25f, 0f, emit)
        assertEquals(listOf(0f to 1f, -1f to 0f, 2f to 0f), events)
    }

    @Test fun resumesOnlyStoppedMsiEmbeddingServersDuringOfficeDeployment() {
        val loader = listOf("/usr/local/bin/box64", "/opt/wine/lib/wine/x86_64-unix/wine-preloader",
            "/opt/wine/lib/wine/x86_64-unix/wine")
        val msi = loader + "C:\\windows\\system32\\msiexec.exe"
        val status = "State:\tT (stopped)\nTracerPid:\t0\nThreads:\t1\nSigBlk:\tfffffffe3ffbfa17\n"
        val server = msi + listOf("-Embedding", "1096", "")
        assertTrue(isStoppedWineHelper(server, status, WineBootstrap.ODT))
        assertFalse(isStoppedWineHelper(server, status, WineBootstrap.OFFICE))
        assertFalse(isStoppedWineHelper(server, status, WineBootstrap.PROTON))
        assertFalse(isStoppedWineHelper(server, status.replace("Pid:\t0", "Pid:\t1"), WineBootstrap.ODT))
        assertFalse(isStoppedWineHelper(server, status.replace("Threads:\t1", "Threads:\t2"), WineBootstrap.ODT))
        assertFalse(isStoppedWineHelper(loader + "D:\\msiexec.exe" + server.drop(4), status, WineBootstrap.ODT))
        for (args in listOf(listOf("/i", "demo.msi"), listOf("-Embedding"), listOf("-Embedding", "0"),
            listOf("-Embedding", "1096", "/i"), listOf("-Embedding", "demo.msi"))) {
            assertFalse(isStoppedWineHelper(msi + args, status, WineBootstrap.ODT))
        }
    }

    @Test fun onlyResumeOfficeUpdateTaskCleanupDuringDeployment() {
        val loader = listOf("/usr/local/bin/box64", "/opt/wine/lib/wine/x86_64-unix/wine-preloader",
            "/opt/wine/lib/wine/x86_64-unix/wine")
        val status = "State:\tT (stopped)\nTracerPid:\t0\nThreads:\t1\nSigBlk:\tfffffffe3ffbfa17\n"
        val task = listOf("/Delete", "/F", "/tn", "Microsoft\\Office\\Office Automatic Updates 2.0")
        val args = loader + "schtasks.exe" + task
        assertTrue(isStoppedWineHelper(args + "", status, WineBootstrap.ODT))
        assertFalse(isStoppedWineHelper(args, status, WineBootstrap.OFFICE))
        assertFalse(isStoppedWineHelper(args, status, WineBootstrap.PROTON))
        assertFalse(isStoppedWineHelper(args, status.replace("T (stopped)", "S (sleeping)"), WineBootstrap.ODT))
        assertFalse(isStoppedWineHelper(loader + "D:\\schtasks.exe" + task, status, WineBootstrap.ODT))
        assertFalse(isStoppedWineHelper(loader + "msiexec.exe" + task, status, WineBootstrap.ODT))
        assertFalse(isStoppedWineHelper(args.dropLast(1) + "Other", status, WineBootstrap.ODT))
        assertFalse(isStoppedWineHelper(args + "/S", status, WineBootstrap.ODT))
    }

    @Test fun onlyDeploymentCanResumeAHeadlessConsoleServer() {
        val host = listOf("/usr/local/bin/box64", "/opt/wine/lib/wine/x86_64-unix/wine-preloader",
            "/opt/wine/lib/wine/x86_64-unix/wine", "C:\\windows\\system32\\conhost.exe")
        val status = "State:\tT (stopped)\nTracerPid:\t0\nThreads:\t1\nSigBlk:\tfffffffe3ffbfa17\n"
        val args = host + listOf("--server", "0x30", "--headless")
        assertTrue(isStoppedWineHelper(args + "", status, WineBootstrap.ODT))
        assertFalse(isStoppedWineHelper(args, status, WineBootstrap.OFFICE))
        assertFalse(isStoppedWineHelper(args, status, WineBootstrap.PROTON))
        assertFalse(isStoppedWineHelper(args.dropLast(1), status, WineBootstrap.ODT))
        assertFalse(isStoppedWineHelper(args + "cmd.exe", status, WineBootstrap.ODT))
        assertFalse(isStoppedWineHelper(args, status.replace("T (stopped)", "S (sleeping)"), WineBootstrap.ODT))
        for (handle in listOf("0x0", "0x", "0x-1", "48", "0x100000000", "0x30 cmd.exe")) {
            assertFalse(isStoppedWineHelper(host + listOf("--server", handle, "--headless"), status, WineBootstrap.ODT))
        }
    }

    @Test fun onlyStoppedUntracedBootstrapHelpersAreEligible() {
        val loader = listOf("/usr/local/bin/box64", "/opt/wine/lib/wine/i386-unix/wine64")
        val helper = loader + "C:\\windows\\system32\\plugplay.exe"
        val status = "State:\tT (stopped)\nTracerPid:\t0\nThreads:\t1\nSigBlk:\tfffffffe3ffbfa17\n"
        assertTrue(isStoppedWineHelper(helper, status))
        val office = listOf("/usr/local/bin/box64", "/opt/wine/lib/wine/x86_64-unix/wine-preloader",
            "/opt/wine/lib/wine/x86_64-unix/wine", "C:\\windows\\system32\\powershell.exe", "-NoProfile")
        val check = office + "\$App = Get-AppxProvisionedPackage -ONLINE Microsoft.Office.Desktop Office.DeprovisionResult.scratch"
        assertTrue(isStoppedWineHelper(check, status, WineBootstrap.ODT))
        assertFalse(isStoppedWineHelper(check, status))
        assertFalse(isStoppedWineHelper(check, status, WineBootstrap.OFFICE))
        assertTrue(isStoppedWineHelper(office.take(3) + helper.last(), status, WineBootstrap.OFFICE))
        assertFalse(isStoppedWineHelper(office + "Get-Date", status, WineBootstrap.ODT))
        assertFalse(isStoppedWineHelper(check, status.replace("Pid:\t0", "Pid:\t1"), WineBootstrap.ODT))
        assertFalse(isStoppedWineHelper(loader + "D:\\plugplay.exe", status))
        assertFalse(isStoppedWineHelper(loader + "C:\\windows\\system32\\notepad.exe", status))
        assertFalse(isStoppedWineHelper(helper, status.replace("T (stopped)", "S (sleeping)")))
        assertFalse(isStoppedWineHelper(helper, status.replace("Pid:\t0", "Pid:\t10")))
        assertFalse(isStoppedWineHelper(helper, status.replace("Threads:\t1", "Threads:\t2")))
        assertFalse(isStoppedWineHelper(helper, status.substringBefore("SigBlk")))
    }
}
