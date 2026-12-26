package dev.warpterminal.mobile

import java.io.File
import java.io.IOException
import kotlinx.coroutines.delay
import kotlinx.coroutines.withTimeoutOrNull

internal const val UML_CLOSE_WINDOWS = "请先保存文件并关闭所有图形窗口，再正常关机。"

internal enum class UmlShutdown(val message: String, val pending: Boolean = false) {
    IDLE(""),
    REQUESTING("正在等待 UML 接收关机请求…", true),
    STOPPING("UML 已接收请求，正在关机…", true),
    WINDOWS(UML_CLOSE_WINDOWS),
    UNAVAILABLE("无法发送关机请求，请检查 UML 控制台。"),
    NOT_RECEIVED("UML 未接收关机请求，已撤回。请检查控制台后重试。"),
    TIMEOUT("UML 尚未退出。请检查控制台，关闭占用文件的程序后重试。"),
}

internal suspend fun awaitShutdownRequest(marker: File, sessionLock: Any, timeoutMillis: Long = 45_000,
    live: () -> Boolean): Boolean {
    return withTimeoutOrNull(timeoutMillis) {
        while (live() && marker.exists()) delay(250)
        true
    } ?: synchronized(sessionLock) {
        when {
            !live() -> true
            marker.delete() -> false
            marker.exists() -> throw IOException("无法撤回关机请求")
            else -> true
        }
    }
}
