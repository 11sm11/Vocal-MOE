package io.bigmoeonedge.app.voice

import ai.voxnexus.asr.demo.VoxNexusAsrBridge
import android.Manifest
import android.content.Context
import android.content.pm.PackageManager
import android.media.AudioDeviceInfo
import android.media.AudioFormat
import android.media.AudioManager
import android.media.AudioRecord
import android.media.MediaRecorder
import android.net.Uri
import android.os.Build
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import java.io.BufferedInputStream
import java.io.File
import java.io.FileInputStream
import java.io.FileOutputStream
import java.io.IOException
import java.io.InputStream
import java.net.HttpURLConnection
import java.net.URL
import java.util.concurrent.atomic.AtomicBoolean
import java.util.zip.ZipInputStream

/**
 * On-device VoxNexus ASR (VoxNexus-ASR-en-24M-v1) speech-to-text engine backed by
 * VoxNexus-sherpa-mnn + Silero VAD.
 *
 * Model weights (~25 MiB zip / ~27 MiB extracted) live under filesDir/voxnexus/en-24m-v1 and are
 * downloaded on demand from Hugging Face (with an optional HF token) or imported from a local
 * VoxNexus-ASR-en-mnn.zip file.
 */
object VoxNexusAsr {
    private const val SAMPLE_RATE = 16_000
    private const val CHUNK_SAMPLES = 1_600 // 100 ms at 16 kHz
    private const val CHUNK_MS = 100L
    private const val NUM_THREADS = 2
    private const val VAD_ASSET_PATH = "vad/silero_vad.mnn"

    sealed class ModelState {
        data object NotInstalled : ModelState()
        data class Downloading(val progressPct: Int, val detail: String) : ModelState()
        data class Ready(val modelDir: File) : ModelState()
        data class Error(val message: String) : ModelState()
    }

    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.IO)
    private val _modelState = MutableStateFlow<ModelState>(ModelState.NotInstalled)
    val modelState: StateFlow<ModelState> = _modelState.asStateFlow()

    private val engineLock = Any()
    private var nativeHandle: Long = 0L
    private var loadedModelPath: String? = null

    private var listenJob: Job? = null
    private val listenCancelled = AtomicBoolean(false)
    @Volatile
    private var activeRecord: AudioRecord? = null

    private fun baseDir(ctx: Context): File = File(ctx.applicationContext.filesDir, "voxnexus")
    private fun modelRootDir(ctx: Context): File = File(baseDir(ctx), "en-24m-v1")
    private fun vadFile(ctx: Context): File = File(baseDir(ctx), "silero_vad.mnn")

    /** Refreshes [modelState] from disk without interrupting an active download. */
    fun refreshStatus(ctx: Context) {
        if (_modelState.value is ModelState.Downloading) return
        val found = VoxNexusModelLayout.findModelDir(modelRootDir(ctx))
        _modelState.value = if (found != null) ModelState.Ready(found) else ModelState.NotInstalled
    }

    fun isModelReady(ctx: Context): Boolean =
        VoxNexusModelLayout.findModelDir(modelRootDir(ctx)) != null

    /**
     * Downloads VoxNexus-ASR-en-mnn.zip from Hugging Face (with fallback to individual mnn/ files)
     * into filesDir/voxnexus/en-24m-v1.
     */
    fun downloadFromHuggingFace(ctx: Context, hfToken: String? = null) {
        if (_modelState.value is ModelState.Downloading) return
        val app = ctx.applicationContext
        val cleanToken = hfToken?.trim()?.takeIf { it.isNotEmpty() }
        _modelState.value = ModelState.Downloading(0, "Connecting to Hugging Face…")
        scope.launch {
            val target = modelRootDir(app)
            val staging = File(baseDir(app), "en-24m-v1_staging")
            try {
                deleteRecursively(staging)
                staging.mkdirs()

                val zipUrl = "${VoxNexusModelLayout.HF_REPO_URL}/resolve/main/${VoxNexusModelLayout.HF_ZIP_NAME}?download=true"
                val tempZip = File(staging, VoxNexusModelLayout.HF_ZIP_NAME)
                var extracted = false

                try {
                    downloadUrlToFile(zipUrl, cleanToken, tempZip) { pct, mb ->
                        _modelState.value = ModelState.Downloading(
                            pct,
                            if (pct >= 0) "Downloading model… $pct% ($mb)" else "Downloading model… ($mb)",
                        )
                    }
                    _modelState.value = ModelState.Downloading(95, "Extracting model…")
                    FileInputStream(tempZip).use { fis ->
                        extractModelZip(fis, staging)
                    }
                    tempZip.delete()
                    extracted = VoxNexusModelLayout.findModelDir(staging) != null
                } catch (gate: GateException) {
                    throw gate
                } catch (_: IOException) {
                    tempZip.delete()
                }

                if (!extracted) {
                    val files = VoxNexusModelLayout.REQUIRED_FILES
                    for ((idx, name) in files.withIndex()) {
                        val fileUrl = "${VoxNexusModelLayout.HF_REPO_URL}/resolve/main/mnn/$name?download=true"
                        val outFile = File(staging, name)
                        downloadUrlToFile(fileUrl, cleanToken, outFile) { pct, _ ->
                            val overall = ((idx * 100 + pct.coerceAtLeast(0)) / files.size).coerceIn(0, 99)
                            _modelState.value = ModelState.Downloading(overall, "Downloading $name…")
                        }
                    }
                }

                val valid = VoxNexusModelLayout.findModelDir(staging)
                    ?: throw IOException("Downloaded archive did not contain all 4 VoxNexus MNN files.")
                swapIntoTarget(valid, target)
                deleteRecursively(staging)
                releaseEngine()
                val readyDir = VoxNexusModelLayout.findModelDir(target)
                    ?: throw IOException("Model verification failed after install.")
                _modelState.value = ModelState.Ready(readyDir)
            } catch (e: GateException) {
                deleteRecursively(staging)
                _modelState.value = ModelState.Error(
                    "Hugging Face requires license acceptance (HTTP ${e.statusCode}). " +
                        "Accept the VoxNexus Community License at huggingface.co/voxnexusai/VoxNexus-ASR-en-24M-v1 " +
                        "and paste an HF read token, or import VoxNexus-ASR-en-mnn.zip locally.",
                )
            } catch (e: Exception) {
                deleteRecursively(staging)
                _modelState.value = ModelState.Error("Download failed: ${e.message ?: "unknown error"}")
            }
        }
    }

    /** Imports a user-selected VoxNexus-ASR-en-mnn.zip via Android's document picker. */
    fun importFromZipUri(ctx: Context, uri: Uri) {
        if (_modelState.value is ModelState.Downloading) return
        val app = ctx.applicationContext
        _modelState.value = ModelState.Downloading(10, "Importing VoxNexus zip…")
        scope.launch {
            val target = modelRootDir(app)
            val staging = File(baseDir(app), "en-24m-v1_staging")
            try {
                deleteRecursively(staging)
                staging.mkdirs()
                val stream = app.contentResolver.openInputStream(uri)
                    ?: throw IOException("Could not open selected file.")
                stream.use { extractModelZip(it, staging) }
                val valid = VoxNexusModelLayout.findModelDir(staging)
                    ?: throw IOException("Zip does not contain encoder.mnn, decoder.mnn, joiner.mnn, and tokens.txt.")
                swapIntoTarget(valid, target)
                deleteRecursively(staging)
                releaseEngine()
                val readyDir = VoxNexusModelLayout.findModelDir(target)
                    ?: throw IOException("Model verification failed after import.")
                _modelState.value = ModelState.Ready(readyDir)
            } catch (e: Exception) {
                deleteRecursively(staging)
                _modelState.value = ModelState.Error("Import failed: ${e.message ?: "unknown error"}")
            }
        }
    }

    /** Unloads the native engine and removes the downloaded model files (~27 MiB). */
    fun deleteModel(ctx: Context) {
        stopListening()
        releaseEngine()
        deleteRecursively(modelRootDir(ctx))
        _modelState.value = ModelState.NotInstalled
    }

    /**
     * Captures 16 kHz mono PCM16 audio from the microphone, streams it into VoxNexus-sherpa-mnn +
     * Silero VAD, and delivers the final transcript (or problem/nothing) on [Dispatchers.Main].
     */
    fun startListening(
        ctx: Context,
        onText: (String) -> Unit,
        onProblem: (String) -> Unit,
        onNothing: () -> Unit,
    ) {
        stopListening()
        val app = ctx.applicationContext
        if (app.checkSelfPermission(Manifest.permission.RECORD_AUDIO) != PackageManager.PERMISSION_GRANTED) {
            onProblem("Microphone permission is needed to listen.")
            return
        }
        val modelDir = VoxNexusModelLayout.findModelDir(modelRootDir(app))
        if (modelDir == null) {
            onProblem("VoxNexus model is not installed yet. Download or import it in Settings > Input/Output Audio.")
            return
        }

        listenCancelled.set(false)
        listenJob = scope.launch {
            var recorder: AudioRecord? = null
            try {
                val handle = ensureEngineLoaded(app, modelDir)
                if (handle == 0L) {
                    deliverMain { onProblem("VoxNexus failed to initialize the speech engine.") }
                    return@launch
                }
                if (listenCancelled.get() || !isActive) return@launch

                recorder = createAudioRecord(app)
                if (recorder == null || recorder.state != AudioRecord.STATE_INITIALIZED) {
                    recorder?.release()
                    deliverMain { onProblem("Could not open the microphone for VoxNexus.") }
                    return@launch
                }
                activeRecord = recorder

                synchronized(engineLock) {
                    VoxNexusAsrBridge.nativeStartStreamMode(handle, true)
                }

                recorder.startRecording()
                val buf = ShortArray(CHUNK_SAMPLES)
                val metrics = DoubleArray(11)
                val tracker = VoxNexusEndpointTracker(
                    minListenMs = Voice.sttListenFloorSec.value * 1_000L,
                    postSpeechSilenceMs = Voice.sttSilenceAfterSec.value * 1_000L,
                )
                var lastEndpointCount = 0
                var decision = VoxNexusEndpointTracker.Decision.CONTINUE

                while (isActive && !listenCancelled.get()) {
                    val read = recorder.read(buf, 0, buf.size)
                    if (read < 0) break
                    if (read == 0) continue

                    val partial = synchronized(engineLock) {
                        if (nativeHandle != handle) return@synchronized ""
                        VoxNexusAsrBridge.nativeAcceptStreamChunk(handle, buf, read, metrics) ?: ""
                    }
                    val vadSpeech = metrics[4] > 0.5
                    val epCount = metrics[5].toInt()
                    val nativeEndpoint = epCount > lastEndpointCount
                    lastEndpointCount = epCount
                    val chunkMs = (read * 1000L) / SAMPLE_RATE

                    decision = tracker.onChunk(
                        chunkDurationMs = chunkMs.coerceAtLeast(1L),
                        vadSpeech = vadSpeech,
                        nativeEndpoint = nativeEndpoint,
                        currentText = partial,
                    )
                    if (decision != VoxNexusEndpointTracker.Decision.CONTINUE) break
                }

                runCatching { recorder.stop() }
                runCatching { recorder.release() }
                activeRecord = null
                recorder = null

                if (listenCancelled.get() || !isActive) return@launch

                if (decision == VoxNexusEndpointTracker.Decision.NO_SPEECH) {
                    deliverMain { onNothing() }
                    return@launch
                }

                val finalText = synchronized(engineLock) {
                    if (nativeHandle != handle) "" else {
                        VoxNexusAsrBridge.nativeFinishStream(handle, metrics)?.trim().orEmpty()
                    }
                }
                if (listenCancelled.get() || !isActive) return@launch

                if (finalText.isNotEmpty()) {
                    deliverMain { onText(finalText) }
                } else {
                    deliverMain { onNothing() }
                }
            } catch (_: CancellationException) {
                // Cancelled via stopListening(): deliver nothing.
            } catch (e: UnsatisfiedLinkError) {
                deliverMain { onProblem("VoxNexus native library could not be loaded on this device.") }
            } catch (e: Exception) {
                if (!listenCancelled.get()) {
                    deliverMain { onProblem("VoxNexus error: ${e.message ?: "could not listen"}") }
                }
            } finally {
                val r = recorder ?: activeRecord
                activeRecord = null
                if (r != null) {
                    runCatching { if (r.recordingState == AudioRecord.RECORDSTATE_RECORDING) r.stop() }
                    runCatching { r.release() }
                }
            }
        }
    }

    /** Stops any active VoxNexus listen promptly without delivering a callback. */
    fun stopListening() {
        listenCancelled.set(true)
        val r = activeRecord
        activeRecord = null
        if (r != null) {
            runCatching { if (r.recordingState == AudioRecord.RECORDSTATE_RECORDING) r.stop() }
        }
        listenJob?.cancel()
        listenJob = null
    }

    private fun releaseEngine() {
        synchronized(engineLock) {
            if (nativeHandle != 0L) {
                runCatching { VoxNexusAsrBridge.nativeDestroyEngine(nativeHandle) }
                nativeHandle = 0L
                loadedModelPath = null
            }
        }
    }

    private fun ensureEngineLoaded(ctx: Context, modelDir: File): Long {
        val vadPath = ensureVadAsset(ctx)
        synchronized(engineLock) {
            if (nativeHandle != 0L && loadedModelPath == modelDir.absolutePath) {
                return nativeHandle
            }
            if (nativeHandle != 0L) {
                runCatching { VoxNexusAsrBridge.nativeDestroyEngine(nativeHandle) }
                nativeHandle = 0L
                loadedModelPath = null
            }
            val handle = VoxNexusAsrBridge.nativeCreateEngine(
                modelDir.absolutePath,
                vadPath.orEmpty(),
                NUM_THREADS,
            )
            if (handle != 0L) {
                nativeHandle = handle
                loadedModelPath = modelDir.absolutePath
            }
            return handle
        }
    }

    private fun ensureVadAsset(ctx: Context): String? {
        val dst = vadFile(ctx)
        if (dst.isFile && dst.length() >= 1024L) return dst.absolutePath
        return try {
            dst.parentFile?.mkdirs()
            val tmp = File(dst.parentFile, "silero_vad.mnn.tmp")
            ctx.assets.open(VAD_ASSET_PATH).use { input ->
                FileOutputStream(tmp).use { output -> input.copyTo(output) }
            }
            if (dst.exists()) dst.delete()
            if (tmp.renameTo(dst)) dst.absolutePath else null
        } catch (_: Exception) {
            null
        }
    }

    /**
     * Bluetooth headset mic: Voice.kt routes the headset (communication device / SCO) before this
     * listen starts. While that route is held, capture with VOICE_COMMUNICATION and pin the
     * recorder to the headset's input, because VOICE_RECOGNITION can stay on the phone's mic.
     * Returns the headset input device, or null when no Bluetooth headset route is active.
     */
    @Suppress("DEPRECATION")
    private fun bluetoothHeadsetInput(ctx: Context): Pair<Boolean, AudioDeviceInfo?> {
        val am = ctx.getSystemService(Context.AUDIO_SERVICE) as? AudioManager ?: return false to null
        val routed = runCatching {
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
                val d = am.communicationDevice
                d != null && isBluetoothHeadsetType(d.type)
            } else {
                am.isBluetoothScoOn
            }
        }.getOrDefault(false)
        if (!routed) return false to null
        val input = runCatching {
            am.getDevices(AudioManager.GET_DEVICES_INPUTS).firstOrNull { isBluetoothHeadsetType(it.type) }
        }.getOrNull()
        return true to input
    }

    private fun isBluetoothHeadsetType(type: Int): Boolean =
        type == AudioDeviceInfo.TYPE_BLUETOOTH_SCO ||
            (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S && type == AudioDeviceInfo.TYPE_BLE_HEADSET)

    @Suppress("MissingPermission")
    private fun createAudioRecord(ctx: Context): AudioRecord? {
        val minBuf = AudioRecord.getMinBufferSize(
            SAMPLE_RATE,
            AudioFormat.CHANNEL_IN_MONO,
            AudioFormat.ENCODING_PCM_16BIT,
        )
        if (minBuf <= 0) return null
        val bufSize = maxOf(minBuf, CHUNK_SAMPLES * 2 * 4)
        val (btRouted, btInput) = bluetoothHeadsetInput(ctx)
        val sources = if (btRouted) {
            listOf(
                MediaRecorder.AudioSource.VOICE_COMMUNICATION,
                MediaRecorder.AudioSource.VOICE_RECOGNITION,
                MediaRecorder.AudioSource.MIC,
            )
        } else {
            listOf(MediaRecorder.AudioSource.VOICE_RECOGNITION, MediaRecorder.AudioSource.MIC)
        }
        for (source in sources) {
            val rec = try {
                AudioRecord(
                    source,
                    SAMPLE_RATE,
                    AudioFormat.CHANNEL_IN_MONO,
                    AudioFormat.ENCODING_PCM_16BIT,
                    bufSize,
                )
            } catch (_: Exception) {
                null
            }
            if (rec != null && rec.state == AudioRecord.STATE_INITIALIZED) {
                if (btInput != null) runCatching { rec.setPreferredDevice(btInput) }
                return rec
            }
            rec?.release()
        }
        return null
    }

    private suspend fun deliverMain(block: () -> Unit) {
        withContext(Dispatchers.Main.immediate) {
            if (!listenCancelled.get()) block()
        }
    }

    private class GateException(val statusCode: Int, message: String) : IOException(message)

    private fun downloadUrlToFile(
        urlStr: String,
        hfToken: String?,
        outFile: File,
        onProgress: (pct: Int, mbText: String) -> Unit,
    ) {
        var currentUrl = urlStr
        var conn: HttpURLConnection? = null
        try {
            var redirects = 0
            while (true) {
                val c = (URL(currentUrl).openConnection() as HttpURLConnection).apply {
                    instanceFollowRedirects = false
                    connectTimeout = 20_000
                    readTimeout = 60_000
                    setRequestProperty("User-Agent", "VocalMOE-VoxNexus/1.0")
                    // Only send the HF token to huggingface.co hosts (never to redirected CDN hosts).
                    if (!hfToken.isNullOrEmpty() && URL(currentUrl).host.endsWith("huggingface.co")) {
                        setRequestProperty("Authorization", "Bearer $hfToken")
                    }
                }
                val code = c.responseCode
                if (code in 301..308) {
                    val loc = c.getHeaderField("Location") ?: throw IOException("Redirect without Location")
                    c.disconnect()
                    if (++redirects > 6) throw IOException("Too many redirects")
                    currentUrl = URL(URL(currentUrl), loc).toString()
                    continue
                }
                conn = c
                if (code == 401 || code == 403) {
                    throw GateException(code, "HTTP $code")
                }
                if (code !in 200..299) {
                    throw IOException("HTTP $code")
                }
                break
            }

            val total = conn!!.contentLengthLong
            outFile.parentFile?.mkdirs()
            BufferedInputStream(conn.inputStream).use { input ->
                FileOutputStream(outFile).use { output ->
                    val buf = ByteArray(16_384)
                    var readTotal = 0L
                    var lastReport = 0L
                    while (true) {
                        val n = input.read(buf)
                        if (n <= 0) break
                        output.write(buf, 0, n)
                        readTotal += n
                        val now = System.currentTimeMillis()
                        if (now - lastReport >= 150L) {
                            lastReport = now
                            val pct = if (total > 0L) ((readTotal * 94L) / total).toInt().coerceIn(0, 94) else -1
                            val mb = String.format("%.1f MB", readTotal / (1024.0 * 1024.0))
                            onProgress(pct, mb)
                        }
                    }
                }
            }
        } finally {
            conn?.disconnect()
        }
    }

    private fun extractModelZip(stream: InputStream, destDir: File) {
        ZipInputStream(BufferedInputStream(stream)).use { zis ->
            val buf = ByteArray(16_384)
            while (true) {
                val entry = zis.nextEntry ?: break
                if (entry.isDirectory) {
                    zis.closeEntry()
                    continue
                }
                val entryName = entry.name.replace('\\', '/')
                if (VoxNexusModelLayout.isExcludedZipPath(entryName)) {
                    zis.closeEntry()
                    continue
                }
                val fileName = entryName.substringAfterLast('/')
                if (fileName in VoxNexusModelLayout.REQUIRED_FILES) {
                    val out = File(destDir, fileName)
                    FileOutputStream(out).use { fos ->
                        while (true) {
                            val n = zis.read(buf)
                            if (n <= 0) break
                            fos.write(buf, 0, n)
                        }
                    }
                }
                zis.closeEntry()
            }
        }
    }

    private fun swapIntoTarget(validDir: File, target: File) {
        val backup = File(target.parentFile, "${target.name}_old")
        deleteRecursively(backup)
        if (target.exists() && !target.renameTo(backup)) {
            deleteRecursively(target)
        }
        target.mkdirs()
        for (name in VoxNexusModelLayout.REQUIRED_FILES) {
            val src = File(validDir, name)
            val dst = File(target, name)
            if (!src.renameTo(dst)) {
                src.copyTo(dst, overwrite = true)
            }
        }
        deleteRecursively(backup)
    }

    private fun deleteRecursively(file: File) {
        if (!file.exists()) return
        if (file.isDirectory) {
            file.listFiles()?.forEach { deleteRecursively(it) }
        }
        file.delete()
    }
}
