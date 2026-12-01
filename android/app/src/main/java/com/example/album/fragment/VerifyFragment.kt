package com.example.album.fragment

import android.os.Bundle
import android.view.LayoutInflater
import android.view.View
import android.view.ViewGroup
import android.widget.TextView
import android.widget.Toast
import androidx.fragment.app.Fragment
import com.example.album.R
import com.example.album.activity.SplashActivity
import com.example.album.settings.AppPrefs
import com.example.album.settings.FingerprintHelper
import com.example.album.widget.PinBoxEditText

/**
 * 进入页：默认指纹解锁，随时可以点“使用口令”改成输 6 位口令，反之亦然。
 */
class VerifyFragment : Fragment() {

    var TAG = "VerifyFragment"

    companion object {
        private const val MODE_FINGERPRINT = 0
        private const val MODE_PASSWORD = 1
    }

    private var mode = MODE_PASSWORD
    private var verifying = false
    private var justFailed = false
    private var fingerprintRunning = false
    private var helper: FingerprintHelper? = null

    // 首次启动没有口令时，用同一个输入框分两步设置：输入一次、再确认一次。
    private var setupFirstPin: String? = null
    private var setupConfirming = false

    private lateinit var llFingerprint: View
    private lateinit var llPassword: View
    private lateinit var tvHint: TextView
    private lateinit var tvFingerprintTip: TextView
    private lateinit var tvSwitchMode: TextView
    private lateinit var pinInput: PinBoxEditText

    override fun onCreateView(
        inflater: LayoutInflater, container: ViewGroup?,
        savedInstanceState: Bundle?
    ): View? {
        return inflater.inflate(R.layout.fragment_verify, container, false)
    }

    override fun onViewCreated(view: View, savedInstanceState: Bundle?) {
        super.onViewCreated(view, savedInstanceState)
        val ctx = context ?: return

        // 指纹类只在 6.0+ 才加载，避免低版本机器找不到系统类
        helper = if (android.os.Build.VERSION.SDK_INT >= android.os.Build.VERSION_CODES.M)
            FingerprintHelper(requireActivity()) else null

        llFingerprint = view.findViewById(R.id.ll_fingerprint)
        llPassword = view.findViewById(R.id.ll_password)
        tvHint = view.findViewById(R.id.tv_verify_hint)
        tvFingerprintTip = view.findViewById(R.id.tv_fingerprint_tip)
        tvSwitchMode = view.findViewById(R.id.tv_switch_mode)
        pinInput = view.findViewById(R.id.edt_pwd)
        val tvPwdTip = view.findViewById<TextView>(R.id.tv_verify_tip)

        pinInput.slots = 6

        // 输满 6 位自动验证，不用再点按钮
        pinInput.addTextChangedListener(object : android.text.TextWatcher {
            override fun beforeTextChanged(s: CharSequence?, start: Int, count: Int, after: Int) {}
            override fun onTextChanged(s: CharSequence?, start: Int, before: Int, count: Int) {}
            override fun afterTextChanged(s: android.text.Editable?) {
                val len = pinInput.digits.length
                if (len > 0) justFailed = false
                if (len < pinInput.slots) {
                    verifying = false
                    if (!justFailed && !setupConfirming) {
                        tvPwdTip.setText(R.string.verify_tip_auto)
                        tvPwdTip.setTextColor(resources.getColor(R.color.dimGray))
                    }
                }
                if (len == pinInput.slots && !verifying) verifyPassword()
            }
        })

        view.findViewById<View>(R.id.btn_verify).setOnClickListener { verifyPassword() }
        view.findViewById<View>(R.id.btn_fingerprint).setOnClickListener { startFingerprint() }
        tvSwitchMode.setOnClickListener {
            if (mode == MODE_FINGERPRINT) switchToPassword(null) else switchToFingerprint()
        }

        // 已有口令才启用指纹；首次启动必须先设置口令
        mode = if (AppPrefs.hasPassword(ctx) &&
            AppPrefs.fingerprintEnabled(ctx) && helper?.isAvailable() == true)
            MODE_FINGERPRINT else MODE_PASSWORD
        renderMode()

        if (!AppPrefs.hasPassword(ctx)) {
            tvHint.setText(R.string.verify_setup_hint)
            tvPwdTip.setText(R.string.verify_setup_tip)
            tvPwdTip.setTextColor(resources.getColor(R.color.dimGray))
        }
    }

    override fun onResume() {
        super.onResume()
        if (mode == MODE_FINGERPRINT) startFingerprint()
    }

    override fun onPause() {
        helper?.cancel()
        fingerprintRunning = false
        super.onPause()
    }

    private fun renderMode() {
        val finger = mode == MODE_FINGERPRINT
        llFingerprint.visibility = if (finger) View.VISIBLE else View.GONE
        llPassword.visibility = if (finger) View.GONE else View.VISIBLE
        tvHint.setText(
            when {
                !AppPrefs.hasPassword(requireContext()) -> R.string.verify_setup_hint
                finger -> R.string.verify_finger_hint
                else -> R.string.verify_hint
            }
        )
        tvSwitchMode.setText(if (finger) R.string.verify_use_password else R.string.verify_use_fingerprint)
        if (!finger) pinInput.requestFocus()
    }

    private fun switchToPassword(reason: String?) {
        mode = MODE_PASSWORD
        renderMode()
        helper?.cancel()
        fingerprintRunning = false
        if (!reason.isNullOrEmpty()) {
            view?.findViewById<TextView>(R.id.tv_verify_tip)?.text = reason
            view?.findViewById<TextView>(R.id.tv_verify_tip)
                ?.setTextColor(resources.getColor(R.color.crimson))
        }
    }

    private fun switchToFingerprint() {
        if (helper?.isAvailable() != true) {
            Toast.makeText(requireContext(), R.string.verify_finger_unavailable, Toast.LENGTH_SHORT).show()
            return
        }
        mode = MODE_FINGERPRINT
        renderMode()
        startFingerprint()
    }

    private fun startFingerprint() {
        if (fingerprintRunning) return
        val h = helper ?: return
        if (!h.isAvailable()) {
            switchToPassword(getString(R.string.verify_finger_unavailable))
            return
        }
        fingerprintRunning = true
        tvFingerprintTip.setText(R.string.verify_finger_tip)
        tvFingerprintTip.setTextColor(resources.getColor(R.color.dimGray))
        h.start { success, message ->
            activity?.runOnUiThread {
                fingerprintRunning = false
                if (!isAdded) return@runOnUiThread
                if (success) {
                    (activity as? SplashActivity)?.startMainActivity()
                } else if (message.isNullOrEmpty()) {
                    // 只是这一下没对上，系统还在等下一次，提示重试即可
                    tvFingerprintTip.setText(R.string.verify_finger_mismatch)
                    tvFingerprintTip.setTextColor(resources.getColor(R.color.crimson))
                } else {
                    // 取消 / 次数过多 / 没有权限 / 硬件异常：退回口令
                    switchToPassword(message)
                }
            }
        }
    }

    private fun verifyPassword() {
        val ctx = context ?: return
        val input = pinInput.digits
        if (input.isEmpty()) return

        if (!AppPrefs.hasPassword(ctx)) {
            val first = setupFirstPin
            if (first == null) {
                setupFirstPin = input
                setupConfirming = true
                pinInput.clear()
                tvHint.setText(R.string.verify_setup_confirm)
                view?.findViewById<TextView>(R.id.tv_verify_tip)
                    ?.setText(R.string.verify_setup_confirm_tip)
                view?.findViewById<TextView>(R.id.tv_verify_tip)
                    ?.setTextColor(resources.getColor(R.color.dimGray))
                return
            }
            if (input != first) {
                setupFirstPin = null
                setupConfirming = false
                justFailed = true
                pinInput.clear()
                tvHint.setText(R.string.verify_setup_hint)
                view?.findViewById<TextView>(R.id.tv_verify_tip)
                    ?.setText(R.string.verify_setup_mismatch)
                view?.findViewById<TextView>(R.id.tv_verify_tip)
                    ?.setTextColor(resources.getColor(R.color.crimson))
                return
            }
            AppPrefs.setPassword(ctx, input)
            setupFirstPin = null
            setupConfirming = false
            verifying = true
            helper?.cancel()
            (activity as? SplashActivity)?.startMainActivity()
            return
        }

        if (input == AppPrefs.password(ctx)) {
            verifying = true
            helper?.cancel()
            (activity as? SplashActivity)?.startMainActivity()
        } else {
            justFailed = true
            pinInput.clear()
            view?.findViewById<TextView>(R.id.tv_verify_tip)?.setText(R.string.verify_wrong)
            view?.findViewById<TextView>(R.id.tv_verify_tip)
                ?.setTextColor(resources.getColor(R.color.crimson))
        }
    }
}
