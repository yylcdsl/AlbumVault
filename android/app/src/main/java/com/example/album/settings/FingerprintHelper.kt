package com.example.album.settings

import android.Manifest
import android.app.Activity
import android.content.Context
import android.content.pm.PackageManager
import android.hardware.fingerprint.FingerprintManager
import android.os.Build
import android.os.CancellationSignal
import androidx.core.content.ContextCompat

/**
 * 指纹解锁封装。
 *
 * 用系统的 FingerprintManager（Android 6.0+），不额外引三方库，
 * 编译可以离线跑，也不用改依赖。没有指纹硬件/没录入指纹时返回不可用，
 * 由界面自动退回口令输入。
 */
@Suppress("DEPRECATION")
class FingerprintHelper(private val activity: Activity) {

    private var signal: CancellationSignal? = null
    private var handled = false

    private fun manager(): FingerprintManager? {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.M) return null
        return try {
            activity.applicationContext.getSystemService(Context.FINGERPRINT_SERVICE) as? FingerprintManager
        } catch (e: Throwable) {
            null
        }
    }

    /** 有硬件、已录入指纹、并且拿到了权限才算可用 */
    fun isAvailable(): Boolean {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.M) return false
        if (ContextCompat.checkSelfPermission(activity, Manifest.permission.USE_FINGERPRINT)
            != PackageManager.PERMISSION_GRANTED
        ) return false
        val m = manager() ?: return false
        return try {
            m.isHardwareDetected && m.hasEnrolledFingerprints()
        } catch (e: Throwable) {
            false
        }
    }

    /**
     * 开始一次指纹验证。
     * [onDone] success=true 表示通过；false 时 message 是系统给的中文原因（可为空）。
     */
    fun start(onDone: (success: Boolean, message: String?) -> Unit) {
        val m = manager()
        if (m == null || !isAvailable()) {
            onDone(false, null)
            return
        }
        cancel()
        handled = false
        val cs = CancellationSignal()
        signal = cs
        try {
            m.authenticate(null, cs, 0, object : FingerprintManager.AuthenticationCallback() {
                override fun onAuthenticationSucceeded(result: FingerprintManager.AuthenticationResult?) {
                    if (handled) return
                    handled = true
                    onDone(true, null)
                }

                override fun onAuthenticationFailed() {
                    // 这一次没对上，系统还会继续等下一次，不结束流程
                }

                override fun onAuthenticationError(errMsgId: Int, errString: CharSequence?) {
                    if (handled) return
                    handled = true
                    onDone(false, errString?.toString())
                }
            }, null)
        } catch (e: SecurityException) {
            onDone(false, activity.getString(com.example.album.R.string.verify_finger_no_permission))
        } catch (e: Throwable) {
            onDone(false, null)
        }
    }

    fun cancel() {
        signal?.cancel()
        signal = null
        handled = true
    }
}
