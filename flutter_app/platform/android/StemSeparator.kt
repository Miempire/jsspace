package xyz.jsspace.jsspace_client

import android.content.ContentValues
import android.content.Context
import android.media.MediaCodec
import android.media.MediaCodecInfo
import android.media.MediaExtractor
import android.media.MediaFormat
import android.media.MediaMuxer
import android.net.Uri
import android.os.Build
import android.os.Environment
import android.util.Log
import android.provider.MediaStore
import org.jtransforms.fft.DoubleFFT_1D
import org.tensorflow.lite.Delegate
import org.tensorflow.lite.Interpreter
import org.tensorflow.lite.gpu.CompatibilityList
import org.tensorflow.lite.gpu.GpuDelegate
import com.qualcomm.qti.QnnDelegate
import java.io.File
import java.io.FileOutputStream
import java.nio.ByteBuffer
import java.nio.ByteOrder

/**
 * 本机音频分轨：MediaCodec 解码 → 分块 STFT → LiteRT 推理 → 逆 STFT，
 * 输出人声与伴奏两轨。模型与推理全部在本机，不上传音频。
 */
class StemSeparator(private val context: Context) {

    companion object {
        private const val TAG = "JSSpaceStem"
        private const val TARGET_RATE = 44100
        private const val HOP = 1024
        private const val MAX_SECONDS = 600
        private const val MODEL_ASSET = "models/kim_vocal_2.tflite"

        /**
         * 首次探测时依次尝试的后端：先按不同配置试骁龙 NPU，
         * 再试 Adreno 的 QNN GPU 通道和 LiteRT GPU，最后回退 CPU。
         */
        private val FULL_PLAN = listOf(
            Backend.NPU,
            Backend.NPU_SAFE,
            Backend.NPU_SIGNED,
            Backend.NPU_GPU,
            Backend.GPU,
            Backend.CPU,
        )

        /** 探测成功后固定下来，避免每次分轨都重新编译一遍 QNN 图。 */
        @Volatile
        private var probedBackend: Backend? = null
    }

    @Volatile
    private var cancelled = false

    var onProgress: ((Int) -> Unit)? = null
    private var lastProgress = -1

    /** 本次实际使用的推理设备：LiteRT GPU 委托或 CPU。 */
    @Volatile
    var device: String? = null
        private set

    /** 各加速后端的尝试结果，用于排查设备上为何没吃到 NPU / GPU。 */
    @Volatile
    var accelAttempts: String = ""
        private set

    fun cancel() {
        cancelled = true
    }

    data class Output(
        val vocals: File,
        val instrumental: File,
        val device: String,
        val cached: Boolean = false,
        val attempts: String = "",
    )

    fun modelFile(): File = File(context.filesDir, "models/kim_vocal_2.tflite")

    fun ensureModel(): File {
        val target = modelFile()
        if (target.exists() && target.length() > 1024 * 1024) {
            return target
        }
        target.parentFile?.mkdirs()
        // 模型 60MB 以上，按块拷贝并在块间响应取消，避免点了取消还在继续写盘。
        context.assets.open(MODEL_ASSET).use { input ->
            FileOutputStream(target).use { output ->
                val buffer = ByteArray(256 * 1024)
                while (true) {
                    if (cancelled) {
                        throw IllegalStateException("已取消")
                    }
                    val read = input.read(buffer)
                    if (read <= 0) {
                        break
                    }
                    output.write(buffer, 0, read)
                }
            }
        }
        return target
    }

    fun separate(path: String): Output {
        // 不要在这里复位 cancelled：每次分轨都是新的实例，复位会把“还没开始就点了取消”
        // 的信号清掉，导致取消无效。
        if (cancelled) {
            throw IllegalStateException("已取消")
        }
        val outDir = cacheDirFor(path)
        val vocalsFile = File(outDir, "vocals.wav")
        val instrumentalFile = File(outDir, "instrumental.wav")
        // 同一首歌（路径 + 大小 + 修改时间都相同）已经分过就直接复用，不再解码与推理。
        if (isReusable(vocalsFile) && isReusable(instrumentalFile)) {
            return Output(vocalsFile, instrumentalFile, "缓存", true)
        }
        val decoded = decode(path)
        val stereo = toStereo(decoded)
        val length = stereo.size / 2
        if (length < 2048) {
            throw IllegalStateException("音频过短，无法分轨")
        }
        val vocals = analyze(stereo, length)

        writeWav(vocalsFile, vocals, length)
        val inst = FloatArray(length * 2)
        for (i in 0 until length * 2) {
            inst[i] = stereo[i] - vocals[i]
        }
        writeWav(instrumentalFile, inst, length)
        return Output(vocalsFile, instrumentalFile, device ?: "CPU", false, accelAttempts)
    }

    /** 按文件指纹（路径 + 大小 + 修改时间）建缓存目录，切回同一首歌时秒开。 */
    private fun cacheDirFor(path: String): File {
        val file = File(path)
        val stamp = "${file.absolutePath}|${file.length()}|${file.lastModified()}"
        val digest = java.security.MessageDigest.getInstance("MD5").digest(stamp.toByteArray())
        val key = digest.joinToString("") { String.format("%02x", it) }
        return File(File(context.cacheDir, "stems"), key).apply { mkdirs() }
    }

    private fun isReusable(file: File): Boolean = file.exists() && file.length() > 1024

    fun export(source: File, displayName: String, mime: String): String {
        return if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q) {
            val values = ContentValues().apply {
                put(MediaStore.Downloads.DISPLAY_NAME, displayName)
                put(MediaStore.Downloads.MIME_TYPE, mime)
                put(MediaStore.Downloads.RELATIVE_PATH, "Download/JSSpace")
            }
            val resolver = context.contentResolver
            val uri = resolver.insert(MediaStore.Downloads.EXTERNAL_CONTENT_URI, values)
                ?: throw IllegalStateException("无法创建下载文件")
            resolver.openOutputStream(uri)?.use { out ->
                source.inputStream().use { it.copyTo(out) }
            } ?: throw IllegalStateException("无法写入下载文件")
            uri.toString()
        } else {
            val dir = File(
                Environment.getExternalStoragePublicDirectory(Environment.DIRECTORY_DOWNLOADS),
                "JSSpace",
            )
            dir.mkdirs()
            val target = File(dir, displayName)
            source.inputStream().use { input ->
                FileOutputStream(target).use { output -> input.copyTo(output) }
            }
            Uri.fromFile(target).toString()
        }
    }

    /**
     * 部分机型（如荣耀 MagicOS）会加密应用 logcat 的内容，导致 adb 读不到明文。
     * 这里把加速诊断追加写入「下载/JSSpace/stem_debug.log」，可直接 adb pull 查看。
     */
    private fun appendDebugLog(line: String) {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.Q) {
            return
        }
        try {
            val resolver = context.contentResolver
            val collection = MediaStore.Downloads.EXTERNAL_CONTENT_URI
            val name = "stem_debug.log"
            val existing = resolver.query(
                collection,
                arrayOf(MediaStore.Downloads._ID),
                "${MediaStore.Downloads.DISPLAY_NAME}=?",
                arrayOf(name),
                null,
            )?.use { cursor ->
                if (cursor.moveToFirst()) {
                    android.content.ContentUris.withAppendedId(collection, cursor.getLong(0))
                } else {
                    null
                }
            }
            val uri = existing ?: resolver.insert(
                collection,
                ContentValues().apply {
                    put(MediaStore.Downloads.DISPLAY_NAME, name)
                    put(MediaStore.Downloads.MIME_TYPE, "text/plain")
                    put(MediaStore.Downloads.RELATIVE_PATH, "Download/JSSpace")
                },
            ) ?: return
            val stamp = java.text.SimpleDateFormat("MM-dd HH:mm:ss", java.util.Locale.US)
                .format(java.util.Date())
            resolver.openOutputStream(uri, "wa")?.use { output ->
                output.write("[$stamp] $line\n".toByteArray())
            }
        } catch (_: Throwable) {
        }
    }

    private class Decoded(val samples: ShortArray, val sampleRate: Int, val channels: Int)

    private fun decode(path: String): Decoded {
        val extractor = MediaExtractor()
        extractor.setDataSource(path)
        var trackIndex = -1
        var format: MediaFormat? = null
        for (i in 0 until extractor.trackCount) {
            val candidate = extractor.getTrackFormat(i)
            val mime = candidate.getString(MediaFormat.KEY_MIME) ?: continue
            if (mime.startsWith("audio/")) {
                trackIndex = i
                format = candidate
                break
            }
        }
        if (trackIndex < 0 || format == null) {
            extractor.release()
            throw IllegalStateException("文件中没有可解码的音频轨道")
        }
        extractor.selectTrack(trackIndex)

        val mime = format.getString(MediaFormat.KEY_MIME) ?: "audio/mpeg"
        val codec = MediaCodec.createDecoderByType(mime)
        codec.configure(format, null, null, 0)
        codec.start()

        val sampleRate = format.getInteger(MediaFormat.KEY_SAMPLE_RATE)
        var channels = format.getInteger(MediaFormat.KEY_CHANNEL_COUNT)
        if (channels <= 0) {
            channels = 2
        }

        val chunks = ArrayList<ShortArray>(128)
        var total = 0
        val info = MediaCodec.BufferInfo()
        var inputDone = false
        var outputDone = false
        while (!outputDone) {
            if (cancelled) {
                break
            }
            if (!inputDone) {
                val inIndex = codec.dequeueInputBuffer(10_000)
                if (inIndex >= 0) {
                    val buffer = codec.getInputBuffer(inIndex)
                    if (buffer == null) {
                        inputDone = true
                    } else {
                        val size = extractor.readSampleData(buffer, 0)
                        if (size < 0) {
                            codec.queueInputBuffer(
                                inIndex, 0, 0, 0, MediaCodec.BUFFER_FLAG_END_OF_STREAM,
                            )
                            inputDone = true
                        } else {
                            codec.queueInputBuffer(inIndex, 0, size, extractor.sampleTime, 0)
                            extractor.advance()
                        }
                    }
                }
            }
            val outIndex = codec.dequeueOutputBuffer(info, 10_000)
            if (outIndex >= 0) {
                val buffer = codec.getOutputBuffer(outIndex)
                if (buffer != null && info.size > 0) {
                    buffer.position(info.offset)
                    buffer.limit(info.offset + info.size)
                    val chunk = ShortArray(info.size / 2)
                    if (chunk.isNotEmpty()) {
                        buffer.order(ByteOrder.LITTLE_ENDIAN).asShortBuffer().get(chunk)
                        chunks.add(chunk)
                        total += chunk.size
                    }
                }
                codec.releaseOutputBuffer(outIndex, false)
                if (info.flags and MediaCodec.BUFFER_FLAG_END_OF_STREAM != 0) {
                    outputDone = true
                }
            } else if (outIndex == MediaCodec.INFO_OUTPUT_FORMAT_CHANGED) {
                val changed = codec.outputFormat
                channels = changed.getInteger(MediaFormat.KEY_CHANNEL_COUNT)
            }
        }
        codec.stop()
        codec.release()
        extractor.release()

        if (cancelled) {
            throw IllegalStateException("已取消")
        }
        val samples = ShortArray(total)
        var offset = 0
        for (chunk in chunks) {
            System.arraycopy(chunk, 0, samples, offset, chunk.size)
            offset += chunk.size
        }
        chunks.clear()
        return Decoded(samples, sampleRate, channels)
    }

    private fun toStereo(decoded: Decoded): FloatArray {
        val channels = decoded.channels.coerceAtLeast(1)
        val frames = decoded.samples.size / channels
        if (frames > TARGET_RATE * MAX_SECONDS) {
            throw IllegalStateException("音频超过 10 分钟，本机分轨会占用过多内存，请先裁剪")
        }
        val limitFrames = frames
        val stereo = FloatArray(limitFrames * 2)
        for (i in 0 until limitFrames) {
            val left = decoded.samples[i * channels] / 32768.0f
            val right = if (channels > 1) {
                decoded.samples[i * channels + 1] / 32768.0f
            } else {
                left
            }
            stereo[i * 2] = left
            stereo[i * 2 + 1] = right
        }
        if (decoded.sampleRate == TARGET_RATE) {
            return stereo
        }
        val ratio = decoded.sampleRate.toDouble() / TARGET_RATE
        val outFrames = (limitFrames / ratio).toInt()
        val out = FloatArray(outFrames * 2)
        for (i in 0 until outFrames) {
            val position = i * ratio
            val index = position.toInt().coerceAtMost(limitFrames - 1)
            val next = (index + 1).coerceAtMost(limitFrames - 1)
            val frac = (position - index).toFloat()
            for (channel in 0 until 2) {
                val a = stereo[index * 2 + channel]
                val b = stereo[next * 2 + channel]
                out[i * 2 + channel] = a + (b - a) * frac
            }
        }
        return out
    }

    private fun analyze(stereo: FloatArray, length: Int): FloatArray {
        val model = ensureModel()
        val threads = Runtime.getRuntime().availableProcessors().coerceIn(1, 4)

        // 按设备能力依次尝试：骁龙 NPU（QNN/HTP）→ GPU（OpenCL）→ CPU（XNNPACK）。
        var engine: TfliteEngine? = null
        var lastError = ""
        val attempts = StringBuilder()
        // 探测成功后固定后端，后续分轨直接用，避免重复编译 QNN 图。
        val cached = probedBackend
        val plan = if (cached != null) listOf(cached, Backend.CPU) else FULL_PLAN
        for (backend in plan) {
            // 建图阶段（尤其 QNN 分档探测）耗时很长，每换一档都先看一眼是否已取消。
            if (cancelled) {
                throw IllegalStateException("已取消")
            }
            try {
                engine = openTflite(model, backend, threads)
                attempts.append(backend.name).append("=可用;")
                // 缓存的后端临时失败时不改写结果，下次重新探测。
                if (backend != Backend.CPU || cached == null) {
                    probedBackend = backend
                }
                break
            } catch (error: Throwable) {
                lastError = error.message ?: error.javaClass.simpleName
                // 原生失败原因都在异常消息里，栈帧对定位没有帮助，只保留消息。
                val brief = lastError.replace("\n", " ").replace("  ", " ").take(300)
                attempts.append(backend.name).append("=不可用(").append(brief).append(");")
                Log.w(TAG, "分轨加速后端 $backend 不可用：$lastError")
            }
        }
        accelAttempts = attempts.toString()
        Log.i(TAG, "分轨加速结果：$accelAttempts")
        appendDebugLog("设备=${Build.MANUFACTURER}/${Build.MODEL} SoC=${Build.SOC_MODEL} " +
            "Android=${Build.VERSION.RELEASE} 结果=$accelAttempts")
        val session = engine ?: throw IllegalStateException("分轨模型初始化失败：$lastError")
        device = when (session.backend) {
            Backend.NPU -> "LiteRT NPU (HTP)"
            Backend.NPU_SAFE -> "LiteRT NPU (HTP 默认档)"
            Backend.NPU_SIGNED -> "LiteRT NPU (HTP signed PD)"
            Backend.NPU_GPU -> "QNN GPU"
            Backend.GPU -> "LiteRT GPU"
            Backend.CPU -> "LiteRT CPU"
        }
        val shape = session.interpreter.getInputTensor(0).shape()
        val bins = if (shape.size == 4 && shape[2] > 0) shape[2] else 3072
        val dimT = if (shape.size == 4 && shape[3] > 0) shape[3] else 256
        val nfft = bins * 2

        val window = DoubleArray(nfft) {
            0.5 - 0.5 * Math.cos(2.0 * Math.PI * it / nfft)
        }
        val fft = DoubleFFT_1D(nfft.toLong())
        val frame = DoubleArray(nfft * 2)
        val outL = FloatArray(length)
        val outR = FloatArray(length)
        val envelope = FloatArray(length)
        val chunk = FloatArray(4 * bins * dimT)
        val sampleCount = 4 * bins * dimT
        val inputBuffer = ByteBuffer.allocateDirect(sampleCount * 4)
            .order(ByteOrder.nativeOrder())
        val outputBuffer = ByteBuffer.allocateDirect(sampleCount * 4)
            .order(ByteOrder.nativeOrder())
        val flat = FloatArray(sampleCount)

        val frames = length / HOP + 1
        val chunks = (frames + dimT - 1) / dimT

        try {
        for (chunkIndex in 0 until chunks) {
            if (cancelled) {
                throw IllegalStateException("已取消")
            }
            java.util.Arrays.fill(chunk, 0.0f)
            for (f in 0 until dimT) {
                val frameIndex = chunkIndex * dimT + f
                if (frameIndex >= frames) {
                    break
                }
                val start = frameIndex * HOP - nfft / 2
                for (channel in 0 until 2) {
                    for (i in 0 until nfft) {
                        val index = reflectIndex(start + i, length)
                        frame[i * 2] = (stereo[index * 2 + channel] * window[i])
                        frame[i * 2 + 1] = 0.0
                    }
                    fft.complexForward(frame)
                    val base = (channel * 2) * bins * dimT
                    for (b in 0 until bins) {
                        chunk[base + b * dimT + f] = frame[b * 2].toFloat()
                        chunk[base + bins * dimT + b * dimT + f] =
                            frame[b * 2 + 1].toFloat()
                    }
                }
            }

            inputBuffer.rewind()
            inputBuffer.asFloatBuffer().put(chunk)
            inputBuffer.rewind()
            outputBuffer.rewind()
            session.interpreter.run(inputBuffer, outputBuffer)
            outputBuffer.rewind()
            outputBuffer.asFloatBuffer().get(flat)

            for (f in 0 until dimT) {
                val frameIndex = chunkIndex * dimT + f
                if (frameIndex >= frames) {
                    break
                }
                val start = frameIndex * HOP - nfft / 2
                for (channel in 0 until 2) {
                    java.util.Arrays.fill(frame, 0.0)
                    val base = (channel * 2) * bins * dimT
                    for (b in 0 until bins) {
                        frame[b * 2] = flat[base + b * dimT + f].toDouble()
                        frame[b * 2 + 1] = flat[base + bins * dimT + b * dimT + f].toDouble()
                    }
                    for (b in 1 until bins) {
                        frame[(nfft - b) * 2] = flat[base + b * dimT + f].toDouble()
                        frame[(nfft - b) * 2 + 1] =
                            -flat[base + bins * dimT + b * dimT + f].toDouble()
                    }
                    fft.complexInverse(frame, true)
                    val dst = if (channel == 0) outL else outR
                    for (i in 0 until nfft) {
                        val index = start + i
                        if (index < 0 || index >= length) {
                            continue
                        }
                        dst[index] += (frame[i * 2] * window[i]).toFloat()
                    }
                }
                for (i in 0 until nfft) {
                    val index = start + i
                    if (index < 0 || index >= length) {
                        continue
                    }
                    envelope[index] += (window[i] * window[i]).toFloat()
                }
            }

            val percent = (chunkIndex + 1) * 100 / chunks
            if (percent != lastProgress) {
                lastProgress = percent
                onProgress?.invoke(percent)
            }
        }
        } finally {
            session.close()
        }

        val vocals = FloatArray(length * 2)
        for (i in 0 until length) {
            val norm = envelope[i]
            if (norm <= 1e-6f) {
                continue
            }
            val scale = 1.0f / norm
            vocals[i * 2] = outL[i] * scale
            vocals[i * 2 + 1] = outR[i] * scale
        }
        return vocals
    }

    /** 推理后端：骁龙 QNN（HTP 不同配置 / Adreno GPU 通道）、LiteRT GPU、CPU。 */
    private enum class Backend { NPU, NPU_SAFE, NPU_SIGNED, NPU_GPU, GPU, CPU }

    /** LiteRT 推理引擎：按实际生效的后端挂对应委托。 */
    private class TfliteEngine(
        val interpreter: Interpreter,
        private val delegate: Delegate?,
        val backend: Backend,
    ) : AutoCloseable {
        override fun close() {
            try {
                interpreter.close()
            } catch (_: Throwable) {
            }
            try {
                (delegate as? AutoCloseable)?.close()
            } catch (_: Throwable) {
            }
        }
    }

    /**
     * 仅骁龙机型返回 QNN 委托，其余平台返回 null。
     *
     * 同一个模型在 HTP 上有多种配置，失败原因也各不相同：持续高性能档不被 SoC 认可、
     * 机型拒绝 unsigned PD、或者图对 HTP 内存来说太大。这里按配置分别创建，
     * 由上层逐个试，失败的具体后端会记进诊断日志。
     */
    private fun createQnnDelegate(backend: Backend): Delegate? {
        // 各厂商上报的字段不同：骁龙机上 SOC_MANUFACTURER 可能是 Qualcomm/QTI，
        // 部分机型（如荣耀）只给出 "QTI" 或 SM8750 这类型号，需要一起判断。
        val markers = listOf(
            Build.SOC_MANUFACTURER ?: "",
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) Build.SOC_MODEL ?: "" else "",
            Build.HARDWARE ?: "",
            Build.BOARD ?: "",
        )
        val isQualcomm = markers.any { marker ->
            marker.contains("qualcomm", ignoreCase = true) ||
                marker.equals("qti", ignoreCase = true) ||
                marker.startsWith("qcom", ignoreCase = true) ||
                marker.startsWith("sm", ignoreCase = true) ||
                marker.startsWith("msm", ignoreCase = true)
        }
        if (!isQualcomm) {
            return null
        }
        val options = QnnDelegate.Options()
        if (backend == Backend.NPU_GPU) {
            // Adreno 走 QNN 自己的 GPU 后端：算子覆盖与 HTP 不同，也不受 HTP 图内存限制。
            if (!QnnDelegate.checkCapability(QnnDelegate.Capability.GPU_RUNTIME)) {
                return null
            }
            options.setBackendType(QnnDelegate.Options.BackendType.GPU_BACKEND)
            options.setGpuPrecision(QnnDelegate.Options.GpuPrecision.GPU_PRECISION_FP16)
            options.setGpuPerformanceMode(
                QnnDelegate.Options.GpuPerformanceMode.GPU_PERFORMANCE_HIGH,
            )
        } else {
            if (!QnnDelegate.checkCapability(QnnDelegate.Capability.HTP_RUNTIME_FP16)) {
                return null
            }
            options.setBackendType(QnnDelegate.Options.BackendType.HTP_BACKEND)
            options.setHtpPrecision(QnnDelegate.Options.HtpPrecision.HTP_PRECISION_FP16)
            if (backend == Backend.NPU_SAFE) {
                // 先排除性能模式：部分 SoC 不认持续高性能档，会在建图阶段直接失败。
                options.setGraphPriority(QnnDelegate.Options.GraphPriority.GRAPH_PRIORITY_DEFAULT)
                options.setHtpPerformanceMode(
                    QnnDelegate.Options.HtpPerformanceMode.HTP_PERFORMANCE_DEFAULT,
                )
            } else {
                options.setGraphPriority(QnnDelegate.Options.GraphPriority.GRAPH_PRIORITY_HIGH)
                // 分轨是持续重负载，用持续高性能模式而不是瞬时 burst。
                options.setHtpPerformanceMode(
                    QnnDelegate.Options.HtpPerformanceMode.HTP_PERFORMANCE_SUSTAINED_HIGH_PERFORMANCE,
                )
            }
            if (backend == Backend.NPU_SIGNED) {
                // 少数机型（荣耀等）不允许 unsigned PD 的 HTP 上下文。
                options.setHtpPdSession(
                    QnnDelegate.Options.HtpPdSession.HTP_PD_SESSION_SIGNED,
                )
            }
        }
        options.setSkelLibraryDir(context.applicationInfo.nativeLibraryDir)
        options.setLibraryPath(context.applicationInfo.nativeLibraryDir)
        options.setLogLevel(QnnDelegate.Options.LogLevel.LOG_LEVEL_INFO)
        val delegate = QnnDelegate(options)
        if (!delegate.isAvailable) {
            delegate.close()
            return null
        }
        return delegate
    }

    private fun openTflite(model: File, backend: Backend, threads: Int): TfliteEngine {
        var delegate: Delegate? = null
        val options = Interpreter.Options()
        options.setNumThreads(threads)
        options.setUseXNNPACK(true)
        when (backend) {
            Backend.NPU, Backend.NPU_SAFE, Backend.NPU_SIGNED, Backend.NPU_GPU -> {
                val created = createQnnDelegate(backend)
                    ?: throw IllegalStateException("设备不支持 NPU 加速")
                delegate = created
                options.addDelegate(created)
            }
            Backend.GPU -> {
                // NNAPI 在 Android 15 已废弃，改用 LiteRT GPU 委托（OpenCL）。
                // 兼容性列表在部分机型（荣耀等）会误报不支持，这里只把它当成
                // 选项建议，最终仍按默认选项真实创建一次委托。
                var created: GpuDelegate? = null
                val compatibility = CompatibilityList()
                try {
                    if (compatibility.isDelegateSupportedOnThisDevice) {
                        created = GpuDelegate(compatibility.bestOptionsForThisDevice)
                    }
                } catch (_: Throwable) {
                    // 取推荐选项失败不影响下面按默认选项重试。
                } finally {
                    compatibility.close()
                }
                if (created == null) {
                    created = GpuDelegate()
                }
                delegate = created
                options.addDelegate(created)
                options.setAllowFp16PrecisionForFp32(true)
            }
            Backend.CPU -> Unit
        }
        val interpreter = Interpreter(model, options)
        val shape = interpreter.getInputTensor(0).shape()
        if (shape.size != 4 || shape[2] <= 0 || shape[3] <= 0) {
            interpreter.close()
            (delegate as? AutoCloseable)?.close()
            throw IllegalStateException("模型输入维度异常：${shape.joinToString()}")
        }
        // 委托在部分机型上初始化成功但执行失败，先用零数据跑一帧确认。
        val count = 4 * shape[2] * shape[3]
        val zeros = ByteBuffer.allocateDirect(count * 4).order(ByteOrder.nativeOrder())
        val output = ByteBuffer.allocateDirect(count * 4).order(ByteOrder.nativeOrder())
        try {
            interpreter.run(zeros, output)
        } catch (error: Throwable) {
            interpreter.close()
            (delegate as? AutoCloseable)?.close()
            throw error
        }
        return TfliteEngine(interpreter, delegate, backend)
    }

    private fun reflectIndex(index: Int, length: Int): Int {
        if (length <= 1) {
            return 0
        }
        var value = index
        while (value < 0 || value >= length) {
            value = if (value < 0) -value else 2 * length - 2 - value
        }
        return value
    }

    private fun writeWav(file: File, samples: FloatArray, frames: Int) {
        val dataBytes = frames * 4
        FileOutputStream(file).use { out ->
            val header = ByteBuffer.allocate(44).order(ByteOrder.LITTLE_ENDIAN)
            header.put("RIFF".toByteArray())
            header.putInt(36 + dataBytes)
            header.put("WAVE".toByteArray())
            header.put("fmt ".toByteArray())
            header.putInt(16)
            header.putShort(1)
            header.putShort(2)
            header.putInt(TARGET_RATE)
            header.putInt(TARGET_RATE * 4)
            header.putShort(4)
            header.putShort(16)
            header.put("data".toByteArray())
            header.putInt(dataBytes)
            out.write(header.array())

            val buffer = ByteBuffer.allocate(8192).order(ByteOrder.LITTLE_ENDIAN)
            var index = 0
            while (index < frames * 2) {
                buffer.clear()
                while (buffer.remaining() >= 2 && index < frames * 2) {
                    val value = samples[index].coerceIn(-1.0f, 1.0f)
                    buffer.putShort((value * 32767.0f).toInt().toShort())
                    index++
                }
                out.write(buffer.array(), 0, buffer.position())
            }
        }
    }

    fun encodeM4a(sourceWav: File, target: File) {
        val decoder = MediaExtractor()
        decoder.setDataSource(sourceWav.absolutePath)
        var track = -1
        var inputFormat: MediaFormat? = null
        for (i in 0 until decoder.trackCount) {
            val format = decoder.getTrackFormat(i)
            val mime = format.getString(MediaFormat.KEY_MIME) ?: continue
            if (mime.startsWith("audio/")) {
                track = i
                inputFormat = format
                break
            }
        }
        if (track < 0 || inputFormat == null) {
            decoder.release()
            throw IllegalStateException("无法读取分轨文件")
        }
        decoder.selectTrack(track)

        val codec = MediaCodec.createEncoderByType(MediaFormat.MIMETYPE_AUDIO_AAC)
        val format = MediaFormat.createAudioFormat(MediaFormat.MIMETYPE_AUDIO_AAC, TARGET_RATE, 2)
        format.setInteger(
            MediaFormat.KEY_AAC_PROFILE,
            MediaCodecInfo.CodecProfileLevel.AACObjectLC,
        )
        format.setInteger(MediaFormat.KEY_BIT_RATE, 192_000)
        format.setInteger(MediaFormat.KEY_MAX_INPUT_SIZE, 65536)
        codec.configure(format, null, null, MediaCodec.CONFIGURE_FLAG_ENCODE)
        codec.start()

        val muxer = MediaMuxer(target.absolutePath, MediaMuxer.OutputFormat.MUXER_OUTPUT_MPEG_4)
        val bufferInfo = MediaCodec.BufferInfo()
        var trackIndex = -1
        var muxerStarted = false
        var inputDone = false
        var outputDone = false

        while (!outputDone) {
            if (!inputDone) {
                val inIndex = codec.dequeueInputBuffer(10_000)
                if (inIndex >= 0) {
                    val buffer = codec.getInputBuffer(inIndex)!!
                    val size = decoder.readSampleData(buffer, 0)
                    if (size < 0) {
                        codec.queueInputBuffer(
                            inIndex, 0, 0, 0, MediaCodec.BUFFER_FLAG_END_OF_STREAM,
                        )
                        inputDone = true
                    } else {
                        codec.queueInputBuffer(inIndex, 0, size, decoder.sampleTime, 0)
                        decoder.advance()
                    }
                }
            }
            val outIndex = codec.dequeueOutputBuffer(bufferInfo, 10_000)
            if (outIndex == MediaCodec.INFO_OUTPUT_FORMAT_CHANGED) {
                if (!muxerStarted) {
                    trackIndex = muxer.addTrack(codec.outputFormat)
                    muxer.start()
                    muxerStarted = true
                }
            } else if (outIndex >= 0) {
                val encoded = codec.getOutputBuffer(outIndex)!!
                if (bufferInfo.flags and MediaCodec.BUFFER_FLAG_CODEC_CONFIG != 0) {
                    bufferInfo.size = 0
                }
                if (bufferInfo.size > 0 && muxerStarted) {
                    encoded.position(bufferInfo.offset)
                    encoded.limit(bufferInfo.offset + bufferInfo.size)
                    muxer.writeSampleData(trackIndex, encoded, bufferInfo)
                }
                codec.releaseOutputBuffer(outIndex, false)
                if (bufferInfo.flags and MediaCodec.BUFFER_FLAG_END_OF_STREAM != 0) {
                    outputDone = true
                }
            }
        }

        codec.stop()
        codec.release()
        decoder.release()
        if (muxerStarted) {
            muxer.stop()
        }
        muxer.release()
    }
}
