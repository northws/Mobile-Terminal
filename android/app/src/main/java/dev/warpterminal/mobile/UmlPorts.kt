package dev.warpterminal.mobile

internal data class UmlPort(val host: Int, val guest: Int, val enabled: Boolean = true) {
    init {
        require(host in HOST_RANGE && guest in GUEST_RANGE)
    }

    companion object {
        val HOST_RANGE = 1024..65535
        val GUEST_RANGE = 1..65535
        const val LIMIT = 16 // umnetx parses up to 16 entries per --forward argument.
        const val GUEST_IP = "10.0.2.15"
        const val LOOPBACK = "127.0.0.1"

        fun valid(ports: List<UmlPort>) = ports.size <= LIMIT && ports.distinctBy { it.host }.size == ports.size

        fun encode(ports: List<UmlPort>): String {
            require(valid(ports))
            return ports.joinToString(",") { "${it.host}:${it.guest}:${if (it.enabled) 1 else 0}" }
        }

        // Reject damaged settings as a whole so no ambiguous listener is enabled.
        fun restore(value: String?): List<UmlPort> {
            if (value.isNullOrEmpty() || value.length > LIMIT * 14) return emptyList()
            val ports = value.split(',').map { row ->
                val fields = row.split(':')
                if (fields.size != 3 || fields[2] !in listOf("0", "1")) return emptyList()
                val host = fields[0].toIntOrNull() ?: return emptyList()
                val guest = fields[1].toIntOrNull() ?: return emptyList()
                if (host !in HOST_RANGE || guest !in GUEST_RANGE) return emptyList()
                UmlPort(host, guest, fields[2] == "1")
            }
            return ports.takeIf { valid(it) && encode(it) == value }.orEmpty()
        }

        fun arguments(ports: List<UmlPort>): List<String> {
            require(valid(ports))
            val spec = ports.filter { it.enabled }.joinToString(",") { "${it.host}:$GUEST_IP:${it.guest}" }
            return if (spec.isEmpty()) emptyList() else listOf("--forward-bind", LOOPBACK, "--forward", spec)
        }
    }
}
