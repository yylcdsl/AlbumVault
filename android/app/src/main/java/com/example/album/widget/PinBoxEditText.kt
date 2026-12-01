package com.example.album.widget

import android.content.Context
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Paint
import android.graphics.RectF
import android.graphics.Typeface
import android.text.Editable
import android.text.InputFilter
import android.text.InputType
import android.text.TextWatcher
import android.util.AttributeSet
import android.view.Gravity
import androidx.appcompat.widget.AppCompatEditText

/**
 * 格子式口令/验证码输入框。
 *
 * 外观：N 个等宽的格子，输入一位就在对应格子里画一个圆点，
 * 一眼能看出「输了几位、还差几位」；当前待输入的格子高亮描边。
 *
 * 实现方式：本身就是一个 EditText，只是把系统文字/光标/背景全部透明，
 * 所有视觉都由 onDraw 自己画，输入法、删除、粘贴等行为仍然是系统的，稳定可靠。
 */
class PinBoxEditText @JvmOverloads constructor(
    context: Context,
    attrs: AttributeSet? = null,
    defStyleAttr: Int = android.R.attr.editTextStyle
) : AppCompatEditText(context, attrs, defStyleAttr) {

    /** 格子数量，也就是允许输入的最大位数 */
    var slots: Int = 6
        set(value) {
            field = value.coerceAtLeast(1)
            filters = arrayOf(InputFilter.LengthFilter(field))
            invalidate()
        }

    private val density = resources.displayMetrics.density
    private val gap = 8f * density
    private val boxRadius = 8f * density
    private val dotRadius = 4.5f * density

    private val fillPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        style = Paint.Style.FILL
        color = Color.parseColor("#F4F5F7")
    }
    private val borderPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        style = Paint.Style.STROKE
        strokeWidth = 1f * density
        color = Color.parseColor("#DCDFE4")
    }
    private val activeBorderPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        style = Paint.Style.STROKE
        strokeWidth = 1.5f * density
        color = Color.parseColor("#4488FF")
    }
    private val dotPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        style = Paint.Style.FILL
        color = Color.parseColor("#1B1D21")
    }
    private val rect = RectF()

    init {
        background = null
        isSingleLine = true
        isCursorVisible = false
        setTextColor(Color.TRANSPARENT)
        setHintTextColor(Color.TRANSPARENT)
        highlightColor = Color.TRANSPARENT
        inputType = InputType.TYPE_CLASS_NUMBER
        typeface = Typeface.DEFAULT
        gravity = Gravity.CENTER_VERTICAL
        setPadding(0, 0, 0, 0)
        includeFontPadding = false
        filters = arrayOf(InputFilter.LengthFilter(slots))
        addTextChangedListener(object : TextWatcher {
            override fun beforeTextChanged(s: CharSequence?, start: Int, count: Int, after: Int) {}
            override fun onTextChanged(s: CharSequence?, start: Int, before: Int, count: Int) {
                invalidate()
            }
            override fun afterTextChanged(s: Editable?) {}
        })
    }

    val digits: String
        get() = text?.toString()?.trim() ?: ""

    fun clear() {
        setText("")
    }

    override fun onFocusChanged(focused: Boolean, direction: Int, previouslyFocusedRect: android.graphics.Rect?) {
        super.onFocusChanged(focused, direction, previouslyFocusedRect)
        invalidate()
    }

    override fun onDraw(canvas: Canvas) {
        val len = digits.length
        val n = slots
        val availW = width - paddingLeft - paddingRight
        val availH = height - paddingTop - paddingBottom
        if (availW <= 0 || availH <= 0) return

        val cellW = (availW - gap * (n - 1)) / n
        val left0 = paddingLeft.toFloat()
        val top0 = paddingTop.toFloat()

        // 当前待输入的那一格（已输满时高亮最后一格）
        val activeIndex = if (len >= n) n - 1 else len

        for (i in 0 until n) {
            val l = left0 + i * (cellW + gap)
            rect.set(l, top0, l + cellW, top0 + availH)
            canvas.drawRoundRect(rect, boxRadius, boxRadius, fillPaint)
            val border = if (isFocused && i == activeIndex) activeBorderPaint else borderPaint
            canvas.drawRoundRect(rect, boxRadius, boxRadius, border)
            if (i < len) {
                canvas.drawCircle(rect.centerX(), rect.centerY(), dotRadius, dotPaint)
            }
        }
    }
}
