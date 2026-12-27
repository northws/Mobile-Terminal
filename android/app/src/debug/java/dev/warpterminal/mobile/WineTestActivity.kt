package dev.warpterminal.mobile

// Isolated instrumentation window. Never bind to the user's terminal or containers.
class WineTestActivity : android.app.Activity() {
    override fun onCreate(state: android.os.Bundle?) {
        super.onCreate(state)
        setShowWhenLocked(true)
        setTurnScreenOn(true)
        window.addFlags(android.view.WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        setContentView(android.widget.TextView(this).apply { text = "Mobile Terminal · Wine 测试" })
    }
}
