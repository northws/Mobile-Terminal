package dev.warpterminal.mobile

import java.io.File

internal enum class LinuxBackendChoice(val label: String) {
    TAWCROOT("tawcroot Debian"), UML("UML Debian"), WINE("Wine"),
}

internal interface RuntimeEnvironment {
    val home: File
    fun installed(): Boolean
    suspend fun install(progress: (String, Float?) -> Unit)
}

internal interface LinuxRuntime : RuntimeEnvironment {
    fun prepareRunner()
    fun spawn(directory: String = DEBIAN_HOME): Process
}
