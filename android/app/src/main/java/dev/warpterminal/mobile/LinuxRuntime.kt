package dev.warpterminal.mobile

import java.io.File

internal enum class LinuxBackendChoice(val label: String) {
    TAWCROOT("tawcroot Debian"), UML("UML Debian"),
}

internal interface LinuxRuntime {
    val home: File
    fun installed(): Boolean
    fun prepareRunner()
    suspend fun install(progress: (String, Float?) -> Unit)
    fun spawn(directory: String = DEBIAN_HOME): Process
}
