package com.example.album.fragment

import android.os.Bundle
import android.util.Log
import androidx.fragment.app.Fragment
import android.view.LayoutInflater
import android.view.View
import android.view.ViewGroup
import com.bumptech.glide.Glide
import com.example.album.activity.MainActivity
import com.example.album.R
import com.example.album.adapter.PrivateImagePagerAdapter
import com.example.viewmodel.MainViewModel
import kotlinx.android.synthetic.main.fragment_image.*
import java.io.File
import java.lang.Exception


class ImageFragment : Fragment() {

    var TAG = "ImageFragment"

    override fun onCreateView(
        inflater: LayoutInflater, container: ViewGroup?,
        savedInstanceState: Bundle?
    ): View? {
        // Inflate the layout for this fragment
        return inflater.inflate(R.layout.fragment_image, container, false)
    }

    override fun onViewCreated(view: View, savedInstanceState: Bundle?) {
        super.onViewCreated(view, savedInstanceState)
        (activity as MainActivity).setBottomNavigationVisibility(false)
        try {
            val path = arguments?.getString("path")
            val position = arguments?.getInt("position", -1) ?: -1
            val files = MainViewModel.getInstance().encryptFiles
            if (files.isNotEmpty() && position >= 0 && position < files.size) {
                // 加密图片：使用 ViewPager 展示整个列表，支持左右滑动切换上/下一张
                vp_image.adapter = PrivateImagePagerAdapter(files)
                vp_image.currentItem = position
                vp_image.visibility = View.VISIBLE
            } else {
                // 无加密列表时回退为单图展示(如从普通相册进入)
                path?.let {
                    iv_image.visibility = View.VISIBLE
                    Glide.with(requireActivity().applicationContext).load(File(it)).into(iv_image)
                }
            }
        } catch (e:Exception) {
            Log.e(TAG, "Glide load image error: " + e.message)
        }

    }

}
