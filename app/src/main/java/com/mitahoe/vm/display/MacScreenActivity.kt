package com.mitahoe.vm.display

import android.app.Activity
import android.content.ClipboardManager
import android.content.Context
import android.graphics.Color
import android.os.Build
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.os.SystemClock
import android.view.Gravity
import android.view.InputDevice
import android.view.KeyEvent
import android.view.MotionEvent
import android.view.Surface
import android.view.SurfaceHolder
import android.view.SurfaceView
import android.view.View
import android.view.WindowInsets
import android.view.WindowInsetsController
import android.view.WindowManager
import android.view.inputmethod.InputMethodManager
import android.widget.Button
import android.widget.FrameLayout
import android.widget.LinearLayout
import android.widget.TextView
import com.mitahoe.vm.data.AppSettings
import com.mitahoe.vm.data.HostLimits
import com.mitahoe.vm.data.VmConfig
import com.mitahoe.vm.data.VmRepository
import com.mitahoe.vm.engine.NativeBridge
import com.mitahoe.vm.service.VmService
import kotlin.math.abs
import kotlin.math.roundToInt

/**
 * The Mac's screen: a SurfaceView the native presenter draws into with a Vulkan swapchain,
 * and every input device of the tablet turned into the Mac's USB keyboard, mouse and trackpad.
 */
class MacScreenActivity : Activity(), SurfaceHolder.Callback {
    private lateinit var surfaceView: SurfaceView
    private lateinit var hud: TextView
    private lateinit var notice: TextView
    private lateinit var settings: AppSettings
    private var vm: VmConfig? = null
    private var mouseMode = false
    private val ui = Handler(Looper.getMainLooper())
    private val t0 = SystemClock.uptimeMillis()

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        settings = AppSettings(this)
        vm = intent.getStringExtra("vm")?.let { VmRepository(this).get(it) }
        mouseMode = vm?.inputMode == "mouse"
        if (settings.keepScreenOn) window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)

        val root = FrameLayout(this).apply { setBackgroundColor(Color.BLACK) }
        surfaceView = SurfaceView(this)
        surfaceView.holder.addCallback(this)
        surfaceView.isFocusable = true
        surfaceView.isFocusableInTouchMode = true
        root.addView(surfaceView, FrameLayout.LayoutParams(-1, -1))

        notice = TextView(this).apply {
            setTextColor(Color.rgb(154, 166, 194)); textSize = 15f; gravity = Gravity.CENTER
            text = "Waiting for the Mac's display…"
        }
        root.addView(notice, FrameLayout.LayoutParams(-1, -2, Gravity.CENTER))

        hud = TextView(this).apply {
            setTextColor(Color.WHITE); textSize = 12f; setBackgroundColor(Color.argb(150, 5, 7, 13)); setPadding(16, 8, 16, 8)
            visibility = if (settings.showHud) View.VISIBLE else View.GONE
        }
        root.addView(hud, FrameLayout.LayoutParams(-2, -2, Gravity.TOP or Gravity.START))

        val bar = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL; setBackgroundColor(Color.argb(150, 10, 42, 107)) }
        fun button(label: String, f: () -> Unit) = bar.addView(Button(this).apply { text = label; isAllCaps = false; setOnClickListener { f() } })
        button("Keyboard") {
            surfaceView.requestFocus()
            (getSystemService(Context.INPUT_METHOD_SERVICE) as InputMethodManager).showSoftInput(surfaceView, 0)
        }
        button("Trackpad/Mouse") { mouseMode = !mouseMode; toast(if (mouseMode) "Touch: mouse" else "Touch: trackpad") }
        button("Paste to Mac") {
            val cm = getSystemService(Context.CLIPBOARD_SERVICE) as ClipboardManager
            cm.primaryClip?.getItemAt(0)?.coerceToText(this)?.toString()?.let { NativeBridge.clipboardSet(it) }
        }
        button("Copy from Mac") {
            NativeBridge.clipboardTake()?.let {
                (getSystemService(Context.CLIPBOARD_SERVICE) as ClipboardManager).setPrimaryClip(android.content.ClipData.newPlainText("Mac", it))
            }
        }
        button("Suspend") { vm?.let { VmService.suspend(this, it) } }
        button("Stop") { VmService.stop() }
        button("Hide") { finish() }
        root.addView(bar, FrameLayout.LayoutParams(-2, -2, Gravity.TOP or Gravity.END))
        setContentView(root)
        immersive()
        ui.post(tick)
    }

    private fun toast(s: String) = android.widget.Toast.makeText(this, s, android.widget.Toast.LENGTH_SHORT).show()

    private fun immersive() {
        if (Build.VERSION.SDK_INT >= 30) {
            window.insetsController?.let {
                it.hide(WindowInsets.Type.systemBars())
                it.systemBarsBehavior = WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE
            }
        }
    }

    private var lastFrames = 0L
    private var lastTick = SystemClock.uptimeMillis()
    private val tick = object : Runnable {
        override fun run() {
            val now = SystemClock.uptimeMillis()
            val frames = NativeBridge.framesPresented()
            val fps = (frames - lastFrames) * 1000.0 / maxOf(1, now - lastTick)
            lastFrames = frames; lastTick = now
            val s = HostLimits.parse(NativeBridge.vmStats())
            val g = s.optJSONObject("gpu")
            hud.text = "FPS %.0f · vCPU %d on · GPU: %d draws, %d dispatches, %d frames · state %d".format(
                fps, s.optInt("cpus_on"), g?.optLong("draws") ?: 0, g?.optLong("dispatches") ?: 0, g?.optLong("gpu_frames") ?: 0, s.optInt("state"))
            val err = NativeBridge.displayError()
            notice.visibility = if (frames > 0 && err.isEmpty()) View.GONE else View.VISIBLE
            if (frames == 0L || err.isNotEmpty()) {
                val lastLine = NativeBridge.logTail(400).trim().lines().lastOrNull() ?: ""
                notice.text = if (err.isNotEmpty()) "Display: $err" else
                    "Waiting for the Mac's display…\n\n$lastLine"
            }
            if (VmService.status.value.runningVmId == null && frames > 0) notice.apply { visibility = View.VISIBLE; text = "The Mac stopped: ${NativeBridge.vmExitReason()}" }
            ui.postDelayed(this, 1000)
        }
    }

    // Hidden screen: pause in memory (CPU threads stop; the GPU device and its state stay as they are), and go on
    // when it is shown again. Only a pause this activity made is undone here.
    private var pausedByUs = false
    override fun onStop() {
        super.onStop()
        val st = VmService.status.value
        // Not while macOS is still booting: a pause there stops the boot (on the Pad 6 a boot sat paused for as long
        // as its screen was hidden). Only once the guest GPU has drawn, that is, the desktop or Setup Assistant is up.
        val booted = runCatching { org.json.JSONObject(NativeBridge.vmStats()).optJSONObject("gpu")?.optLong("gpu_frames") ?: 0L }
            .getOrDefault(0L) > 0
        if (AppSettings(this).pauseInBackground && booted && st.runningVmId != null && st.state == NativeBridge.State.RUNNING) {
            VmService.pause(); pausedByUs = true
        }
    }
    override fun onStart() {
        super.onStart()
        if (pausedByUs) { pausedByUs = false; VmService.resume() }
    }

    override fun onDestroy() {
        ui.removeCallbacks(tick)
        super.onDestroy()
    }

    // ---- Surface ----------------------------------------------------------------------
    override fun surfaceCreated(holder: SurfaceHolder) {
        // Power saving also halves the screen's refresh: fewer frames to copy and present.
        val hz = (vm?.refreshHz ?: 60).let { if (vm?.perfMode == "powersave") minOf(it, 30) else it }
        if (vm?.perfMode == "balanced" && Build.VERSION.SDK_INT >= 24) window.setSustainedPerformanceMode(true)
        if (Build.VERSION.SDK_INT >= 30) holder.surface.setFrameRate(hz.toFloat(), Surface.FRAME_RATE_COMPATIBILITY_DEFAULT)
        // The swapchain always goes through Android's own Vulkan loader, which implements ANativeWindow presentation
        // for whichever driver is installed; an ICD loaded directly (Turnip) runs the guest's GPU work, not this.
        NativeBridge.setSurface(holder.surface, null, hz)
    }
    override fun surfaceChanged(holder: SurfaceHolder, format: Int, width: Int, height: Int) {}
    override fun surfaceDestroyed(holder: SurfaceHolder) = NativeBridge.setSurface(null, null, 60)

    // ---- Touch: Magic Trackpad (absolute fingers) or mouse ------------------------------
    private val fingerIds = HashMap<Int, Int>()
    private var downAt = 0L
    private var downX = 0f
    private var downY = 0f
    private var lastX = 0f
    private var lastY = 0f
    private var maxPointers = 0

    private fun ts() = (SystemClock.uptimeMillis() - t0).toInt()

    override fun dispatchTouchEvent(e: MotionEvent): Boolean {
        if (e.y < 120 && e.x > window.decorView.width - 900 && e.actionMasked == MotionEvent.ACTION_DOWN) return super.dispatchTouchEvent(e)
        if (e.isFromSource(InputDevice.SOURCE_MOUSE)) return handleMouse(e)
        if (mouseMode) touchAsMouse(e) else touchAsTrackpad(e)
        return true
    }

    private fun touchAsTrackpad(e: MotionEvent) {
        val w = surfaceView.width.coerceAtLeast(1)
        val h = surfaceView.height.coerceAtLeast(1)
        fun send(i: Int, phase: Int) {
            val pid = e.getPointerId(i)
            val f = fingerIds.getOrPut(pid) { ((1..15).firstOrNull { it !in fingerIds.values }) ?: 15 }
            val x = (e.getX(i) / w * 8134).roundToInt().coerceIn(0, 8134)
            val y = (e.getY(i) / h * 5206).roundToInt().coerceIn(0, 5206)
            NativeBridge.touch(f, phase, x, y, ts())
            if (phase == 2) fingerIds.remove(pid)
        }
        when (e.actionMasked) {
            MotionEvent.ACTION_DOWN -> { fingerIds.clear(); downAt = SystemClock.uptimeMillis(); downX = e.x; downY = e.y; maxPointers = 1; send(0, 0) }
            MotionEvent.ACTION_POINTER_DOWN -> { maxPointers = maxOf(maxPointers, e.pointerCount); send(e.actionIndex, 0) }
            MotionEvent.ACTION_MOVE -> for (i in 0 until e.pointerCount) send(i, 1)
            MotionEvent.ACTION_POINTER_UP -> send(e.actionIndex, 2)
            MotionEvent.ACTION_UP, MotionEvent.ACTION_CANCEL -> {
                send(0, 2)
                // A quick tap is a click (a full press of the pad), whatever macOS's tap-to-click setting says.
                val quick = SystemClock.uptimeMillis() - downAt < 220 && abs(e.x - downX) < 24 && abs(e.y - downY) < 24
                if (quick && maxPointers == 1 && e.actionMasked == MotionEvent.ACTION_UP) { NativeBridge.touchFrame(ts()); NativeBridge.touchButton(true); NativeBridge.touchButton(false) }
            }
        }
        NativeBridge.touchFrame(ts())
    }

    private fun touchAsMouse(e: MotionEvent) {
        when (e.actionMasked) {
            MotionEvent.ACTION_DOWN -> { downAt = SystemClock.uptimeMillis(); downX = e.x; downY = e.y; lastX = e.x; lastY = e.y; maxPointers = 1 }
            MotionEvent.ACTION_POINTER_DOWN -> maxPointers = maxOf(maxPointers, e.pointerCount)
            MotionEvent.ACTION_MOVE -> {
                val dx = e.x - lastX; val dy = e.y - lastY
                if (e.pointerCount >= 2) NativeBridge.mouseScroll((-dx / 12).roundToInt(), (dy / 12).roundToInt())
                else NativeBridge.mouseMove((dx * 1.4f).roundToInt(), (dy * 1.4f).roundToInt())
                lastX = e.x; lastY = e.y
            }
            MotionEvent.ACTION_UP -> {
                if (SystemClock.uptimeMillis() - downAt < 220 && abs(e.x - downX) < 24 && abs(e.y - downY) < 24) {
                    val b = if (maxPointers >= 2) 1 else 0 // two-finger tap: right click
                    NativeBridge.mouseButton(b, true); NativeBridge.mouseButton(b, false)
                }
            }
        }
    }

    // ---- Bluetooth / USB mouse: captured, relative ----------------------------------------
    private var buttons = 0

    private fun handleMouse(e: MotionEvent): Boolean {
        if (Build.VERSION.SDK_INT >= 26 && !surfaceView.hasPointerCapture() && e.actionMasked == MotionEvent.ACTION_DOWN) {
            surfaceView.requestPointerCapture()
            surfaceView.setOnCapturedPointerListener { _, ev -> onCaptured(ev) }
        }
        return onCaptured(e)
    }

    private fun onCaptured(e: MotionEvent): Boolean {
        val rx = e.getAxisValue(MotionEvent.AXIS_RELATIVE_X)
        val ry = e.getAxisValue(MotionEvent.AXIS_RELATIVE_Y)
        if (rx != 0f || ry != 0f) NativeBridge.mouseMove(rx.roundToInt(), ry.roundToInt())
        val v = e.getAxisValue(MotionEvent.AXIS_VSCROLL)
        val hs = e.getAxisValue(MotionEvent.AXIS_HSCROLL)
        if (v != 0f || hs != 0f) NativeBridge.mouseScroll(hs.roundToInt(), v.roundToInt())
        val now = e.buttonState
        for ((bit, idx) in listOf(MotionEvent.BUTTON_PRIMARY to 0, MotionEvent.BUTTON_SECONDARY to 1, MotionEvent.BUTTON_TERTIARY to 2)) {
            if ((now and bit) != (buttons and bit)) NativeBridge.mouseButton(idx, (now and bit) != 0)
        }
        buttons = now
        return true
    }

    override fun onKeyDown(keyCode: Int, event: KeyEvent): Boolean = key(event, true)
    override fun onKeyUp(keyCode: Int, event: KeyEvent): Boolean = key(event, false)

    private fun key(e: KeyEvent, down: Boolean): Boolean {
        if (e.keyCode == KeyEvent.KEYCODE_BACK && e.scanCode == 0) {
            if (!down) { if (surfaceView.hasPointerCapture()) surfaceView.releasePointerCapture() else finish() }
            return true
        }
        // A hardware keyboard reports the Linux key code the Mac's USB keyboard model takes as is.
        if (e.scanCode in 1..255 && e.device?.isVirtual == false) { NativeBridge.key(e.scanCode, down); return true }
        val hid = KeyMap.hid(e.keyCode) ?: return false
        val shift = e.isShiftPressed && e.keyCode !in KeyMap.modifiers
        if (down && shift) NativeBridge.keyHid(225, true)
        NativeBridge.keyHid(hid, down)
        if (!down && shift) NativeBridge.keyHid(225, false)
        return true
    }
}

/** Android key codes to USB HID usages, for the on-screen keyboard (it has no scan codes). */
object KeyMap {
    val modifiers = setOf(KeyEvent.KEYCODE_SHIFT_LEFT, KeyEvent.KEYCODE_SHIFT_RIGHT, KeyEvent.KEYCODE_CTRL_LEFT, KeyEvent.KEYCODE_CTRL_RIGHT,
        KeyEvent.KEYCODE_ALT_LEFT, KeyEvent.KEYCODE_ALT_RIGHT, KeyEvent.KEYCODE_META_LEFT, KeyEvent.KEYCODE_META_RIGHT)
    private val table = HashMap<Int, Int>().apply {
        for (i in 0 until 26) put(KeyEvent.KEYCODE_A + i, 4 + i)
        for (i in 1..9) put(KeyEvent.KEYCODE_1 + i - 1, 29 + i)
        put(KeyEvent.KEYCODE_0, 39); put(KeyEvent.KEYCODE_ENTER, 40); put(KeyEvent.KEYCODE_ESCAPE, 41); put(KeyEvent.KEYCODE_DEL, 42)
        put(KeyEvent.KEYCODE_TAB, 43); put(KeyEvent.KEYCODE_SPACE, 44); put(KeyEvent.KEYCODE_MINUS, 45); put(KeyEvent.KEYCODE_EQUALS, 46)
        put(KeyEvent.KEYCODE_LEFT_BRACKET, 47); put(KeyEvent.KEYCODE_RIGHT_BRACKET, 48); put(KeyEvent.KEYCODE_BACKSLASH, 49)
        put(KeyEvent.KEYCODE_SEMICOLON, 51); put(KeyEvent.KEYCODE_APOSTROPHE, 52); put(KeyEvent.KEYCODE_GRAVE, 53)
        put(KeyEvent.KEYCODE_COMMA, 54); put(KeyEvent.KEYCODE_PERIOD, 55); put(KeyEvent.KEYCODE_SLASH, 56)
        put(KeyEvent.KEYCODE_FORWARD_DEL, 76); put(KeyEvent.KEYCODE_DPAD_RIGHT, 79); put(KeyEvent.KEYCODE_DPAD_LEFT, 80)
        put(KeyEvent.KEYCODE_DPAD_DOWN, 81); put(KeyEvent.KEYCODE_DPAD_UP, 82)
        put(KeyEvent.KEYCODE_CTRL_LEFT, 224); put(KeyEvent.KEYCODE_SHIFT_LEFT, 225); put(KeyEvent.KEYCODE_ALT_LEFT, 226); put(KeyEvent.KEYCODE_META_LEFT, 227)
        put(KeyEvent.KEYCODE_CTRL_RIGHT, 228); put(KeyEvent.KEYCODE_SHIFT_RIGHT, 229); put(KeyEvent.KEYCODE_ALT_RIGHT, 230); put(KeyEvent.KEYCODE_META_RIGHT, 231)
    }
    fun hid(code: Int): Int? = table[code]
}
