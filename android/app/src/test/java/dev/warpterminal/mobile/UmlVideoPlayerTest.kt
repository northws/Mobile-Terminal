package dev.warpterminal.mobile

import org.junit.Assert.*
import org.junit.Test

class UmlVideoPlayerTest {
    @Test fun onlyOwnerCanEndPlaybackAndOldCleanupCannotStopNewStream() {
        val player = UmlVideoPlayer()
        val main = Any()
        val window = Any()
        var stops = 0
        val video = UmlVideo(1f) { stops++ }
        player.foreground(main)
        player.foreground(window)
        player.begin(video)
        player.foreground(main)
        assertNull(player.ownedBy(main))
        assertSame(video, player.ownedBy(window))
        player.destroy(main)
        assertEquals(0, stops)
        player.destroy(window)
        player.destroy(window)
        assertEquals(1, stops)
        player.end(video)
        player.foreground(main)
        val next = UmlVideo(1f) { stops++ }
        player.begin(next)
        player.end(video)
        assertSame(next, player.ownedBy(main))
    }
}
