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
import android.provider.MediaStore
import ai.onnxruntime.OnnxTensor
import ai.onnxruntime.OrtEnvironment
import ai.onnxruntime.OrtSession
import ai.onnxruntime.TensorInfo
import ai.onnxruntime.providers.NnapiFlags
import org.jtransforms.fft.DoubleFFT_1D
import java.io.File
import java.io.FileOutputStream
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.nio.FloatBuffer
import java.util.EnumSet

/**
 * 本机音频分轨：MediaCodec 解码 → 分块 STFT → ONNX 推理 → 逆 STFT，
 * 输出人声与伴奏两轨。模型与推理全部在本机，不上传音频。
 */
class StemSeparator(private val context: Context) {

    companion object {
        private const val TARGET_RATE = 44100
        private const val HOP = 1024
        private const val MAX_SECONDS = 600
        private const val MODEL_ASSET = "models/kim_vocal_2.onnx"
    }

    @Volatile
    private var cancelled = false

    var onProgress: ((Int) -> Unit)? = null
    private var lastProgress = -1

    /** 本次实际使用的推理设备：NNAPI（可调度 GPU / NPU）或 CPU。 */
    @Volatile
    var device: String? = null
        private set

    fun cancel() {
        cancelled = true
    }

    data class Output(
        val vocals: File,
        val instrumental: File,
        val device: String,
        val cached: Boolean = false,
    )

    fun modelFile(): File = File(context.filesDir, "models/kim_vocal_2.onnx")

    fun ensureModel(): File {
        val target = modelFile()
        if (target.exists() && target.length() > 1024 * 1024) {
            return target
        }
        target.parentFile?.mkdirs()
        context.assets.open(MODEL_ASSET).use { input ->
            FileOutputStream(target).use { output -> input.copyTo(output, 256 * 1024) }
        }
        return target
    }

    fun separate(path: String): Output {
        cancelled = false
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
        return Output(vocalsFile, instrumentalFile, device ?: "CPU", false)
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
        val env = OrtEnvironment.getEnvironment()
        val threads = Runtime.getRuntime().availableProcessors().coerceIn(1, 4)

        // 先试 NNAPI（系统会把算子分派到 GPU / NPU），跑不通再回退 CPU。
        val candidates = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.P) {
            listOf(true, false)
        } else {
            listOf(false)
        }
        var opened: OrtSession? = null
        var activeDevice = "CPU"
        var inputName = ""
        var bins = 3072
        var dimT = 8
        var lastError = ""
        for (nnapi in candidates) {
            var candidate: OrtSession? = null
            try {
                candidate = openSession(env, model, nnapi, threads)
                val name = candidate.inputNames.first()
                val nodeInfo = candidate.inputInfo[name]
                val tensorInfo = nodeInfo?.info as? TensorInfo
                val shape = tensorInfo?.shape ?: longArrayOf(1, 4, 3072, 8)
                val candidateBins = if (shape.size == 4 && shape[2] > 0) shape[2].toInt() else 3072
                val candidateT = if (shape.size == 4 && shape[3] > 0) shape[3].toInt() else 8
                // NNAPI 在部分机型或算子上会初始化成功但执行失败，先用零数据跑一帧确认。
                warmUp(env, candidate, name, candidateBins, candidateT)
                opened = candidate
                activeDevice = if (nnapi) "NNAPI" else "CPU"
                inputName = name
                bins = candidateBins
                dimT = candidateT
                break
            } catch (error: Throwable) {
                lastError = error.message ?: error.javaClass.simpleName
                try {
                    candidate?.close()
                } catch (_: Throwable) {
                }
            }
        }
        val session = opened ?: throw IllegalStateException("分轨模型初始化失败：$lastError")
        device = activeDevice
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

            val tensorShape = longArrayOf(1, 4, bins.toLong(), dimT.toLong())
            val tensor = OnnxTensor.createTensor(env, FloatBuffer.wrap(chunk), tensorShape)
            val output = session.run(mapOf(inputName to tensor))
            val flat = FloatArray(4 * bins * dimT)
            (output[0] as OnnxTensor).floatBuffer.get(flat)
            output.close()
            tensor.close()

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

    private fun openSession(
        env: OrtEnvironment,
        model: File,
        nnapi: Boolean,
        threads: Int,
    ): OrtSession {
        val options = OrtSession.SessionOptions()
        options.setIntraOpNumThreads(threads)
        options.setOptimizationLevel(OrtSession.SessionOptions.OptLevel.ALL_OPT)
        if (nnapi) {
            // FP16 让 NNAPI 更愿意把算子交给 GPU / NPU 执行。
            options.addNnapi(EnumSet.of(NnapiFlags.NNAPI_FLAG_USE_FP16))
        }
        return env.createSession(model.absolutePath, options)
    }

    /** 用一帧全零数据确认推理链路真的可执行。 */
    private fun warmUp(
        env: OrtEnvironment,
        session: OrtSession,
        inputName: String,
        bins: Int,
        dimT: Int,
    ) {
        val zeros = FloatArray(4 * bins * dimT)
        val tensor = OnnxTensor.createTensor(
            env,
            FloatBuffer.wrap(zeros),
            longArrayOf(1, 4, bins.toLong(), dimT.toLong()),
        )
        try {
            val output = session.run(mapOf(inputName to tensor))
            try {
                val value = output[0] as? OnnxTensor
                    ?: throw IllegalStateException("推理输出为空")
                if (value.floatBuffer.capacity() <= 0) {
                    throw IllegalStateException("推理输出为空")
                }
            } finally {
                output.close()
            }
        } finally {
            tensor.close()
        }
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
