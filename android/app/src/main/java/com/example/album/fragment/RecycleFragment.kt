package com.example.album.fragment

import android.content.Intent
import android.net.Uri
import android.os.Bundle
import android.view.View
import androidx.lifecycle.Observer
import androidx.navigation.fragment.findNavController
import androidx.recyclerview.widget.GridLayoutManager
import androidx.recyclerview.widget.LinearLayoutManager
import com.example.album.activity.MainActivity
import com.example.album.R
import com.example.album.adapter.PrivateImageAdapter
import com.example.album.base.BaseBindingFragment
import com.example.album.databinding.FragmentMainBinding
import com.example.album.databinding.FragmentRecycleBinding
import com.example.model.bean.PrivateFile
import com.example.model.bean.PrivateFileType
import com.example.viewmodel.MainViewModel
import kotlinx.android.synthetic.main.fragment_main.*
import kotlinx.android.synthetic.main.fragment_recycle.*
import java.io.File


class RecycleFragment : BaseBindingFragment<FragmentRecycleBinding, MainViewModel>() {

    override fun getViewModel() = MainViewModel.getInstance()

    override fun getResourceLayout() = R.layout.fragment_recycle

    private fun loadRecycleFile() {
        mViewModel.resetSelectFile()
        mViewModel.loadRecycleFile()
    }

    override fun initView(root: View) {
        loadRecycleFile()

        btn_del_file.setOnClickListener{
            if(mViewModel.pageModel.value == mViewModel.viewModel) {
                mViewModel.deleteAllFile()
            } else {
                if(mViewModel.selectNumber.value!! > 0) {
                    mViewModel.deleteSelectedFile()
                } else {
                    mViewModel.switchModel()
                }
            }

        }
        btn_recover_del_file.setOnClickListener{
            mViewModel.recoverSelectedFile()
        }

        initRecycleView()
        (activity as MainActivity).setBottomNavigationVisibility(false)
    }

    override fun initData(savedInstanceState: Bundle?) {
        super.initData(savedInstanceState)
        mViewModel.pageModel.observe(this, Observer {
            imageAdapter?.notifyDataSetChanged()
        })
        mViewModel.encryptResult.observe(this, Observer {
            if(mViewModel.pageModel.value == mViewModel.editModel) {
                for(file in mViewModel.selectedPrivateFiles) {
                    activity?.sendBroadcast(Intent(Intent.ACTION_MEDIA_SCANNER_SCAN_FILE, Uri.fromFile(File(file.originPath))))
                }
                mViewModel.switchModel()
            } else {
                for(file in mViewModel.selectedFiles) {
                    activity?.sendBroadcast(Intent(Intent.ACTION_MEDIA_SCANNER_SCAN_FILE, Uri.fromFile(File((file.path)))))
                }
            }
//            activity?.sendBroadcast(Intent(Intent.ACTION_MEDIA_SCANNER_SCAN_FILE, Uri.parse("file://" + Environment.getExternalStorageDirectory())))
            if(it)
                mViewModel.resetSelectFile()
        })
    }

    override fun setViewModel(binding: FragmentRecycleBinding, vm: MainViewModel) {
        binding.viewModel = vm
        binding.lifecycleOwner = this
    }

    /*override fun onViewCreated(view: View, savedInstanceState: Bundle?) {
        super.onViewCreated(view, savedInstanceState)
        mViewModel = AlbumViewModel(requireActivity().application)
    }*/

    private var imageAdapter: PrivateImageAdapter? = null
    private fun initRecycleView() {
        // 文本类型仅支持列表模式，图片/视频使用网格
        val isGrid = mViewModel.pageFlag.value != mViewModel.textFlag
        rv_recycle_file_list.layoutManager = if (isGrid)
            GridLayoutManager(context, SPAN_COUNT, GridLayoutManager.VERTICAL, false)
        else
            LinearLayoutManager(context, LinearLayoutManager.VERTICAL, false)
        imageAdapter = PrivateImageAdapter(mViewModel.encryptFiles, object: PrivateImageAdapter.OnClickListener{
            override fun show(privateFile: PrivateFile, position: Int) {
                // 编辑模式下点击条目切换选中状态，避免误进预览导致选不中
                if (mViewModel.pageModel.value == mViewModel.editModel) {
                    privateFile.selected = !privateFile.selected
                    mViewModel.checkPrivateFile(privateFile, privateFile.selected)
                    imageAdapter?.notifyDataSetChanged()
                    return
                }
                when (privateFile.type) {
                    PrivateFileType.IMAGE.value -> showImage(privateFile, position)
                    PrivateFileType.VIDEO.value -> playVideo(privateFile, position)
                    PrivateFileType.WORKOUT.value -> playVideo(privateFile, position)
                    PrivateFileType.TEXT.value -> showText(privateFile, position)
                }
            }
        }, object: PrivateImageAdapter.OnCheckedChangeListener {
            override fun onCheckedChanged(file: PrivateFile, isChecked: Boolean) {
                mViewModel.checkPrivateFile(file, isChecked)
            }
        }, object: PrivateImageAdapter.OnLongClickListener {
            override fun enterEditModel(file: PrivateFile) {
                // 如果当前在查看模式长按进入编码模式, 已经是编辑模式长按无效
                if(mViewModel.pageModel.value == 0) {
                    mViewModel.switchModel()
                    //mViewModel.checkPrivateFile(file, true)
                }

            }
        })
        imageAdapter?.setViewMode(
                if (isGrid) PrivateImageAdapter.VIEW_TYPE_GRID else PrivateImageAdapter.VIEW_TYPE_LIST)
        rv_recycle_file_list.adapter = imageAdapter
    }

    fun showImage(image: PrivateFile, position: Int) {
        var bundle = Bundle()
        bundle.putString("path", image.getFilePath())
        bundle.putInt("position", position)
        findNavController().navigate(R.id.imageFragment, bundle)
    }

    fun playVideo(video: PrivateFile, position: Int) {
        var bundle = Bundle()
        bundle.putString("path", video.getFilePath())
        bundle.putInt("position", position)
        findNavController().navigate(R.id.videoActivity, bundle)
    }

    fun showText(text: PrivateFile, position: Int) {
        var bundle = Bundle()
        bundle.putString("path", text.getFilePath())
        bundle.putInt("position", position)
        findNavController().navigate(R.id.textActivity, bundle)
    }

    companion object {
        const val SPAN_COUNT = 4
    }
}