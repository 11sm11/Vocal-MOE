package io.bigmoeonedge.app.voice

import java.io.File

/**
 * Pure-Kotlin helpers for STT engine selection and VoxNexus ASR model/endpointing logic.
 * Kept Android-free so JVM unit tests cover them directly.
 */
internal fun normalizeSttEngine(raw: String?): String = when (raw?.trim()) {
    Voice.STT_WHISPER -> Voice.STT_WHISPER
    Voice.STT_VOXNEXUS -> Voice.STT_VOXNEXUS
    else -> Voice.STT_ANDROID
}

internal fun sttDisplayName(engine: String): String = when (normalizeSttEngine(engine)) {
    Voice.STT_WHISPER -> "Whisper"
    Voice.STT_VOXNEXUS -> "VoxNexus"
    else -> "Android"
}

/**
 * File-layout and zip-filtering rules for the English VoxNexus-ASR-en-24M-v1 MNN package.
 */
internal object VoxNexusModelLayout {
    const val HF_REPO_URL = "https://huggingface.co/voxnexusai/VoxNexus-ASR-en-24M-v1"
    const val HF_ZIP_NAME = "VoxNexus-ASR-en-mnn.zip"
    const val MIN_MNN_BYTES = 1024L

    val REQUIRED_FILES: List<String> = listOf(
        "encoder.mnn",
        "decoder.mnn",
        "joiner.mnn",
        "tokens.txt",
    )

    fun isValidModelFile(name: String, sizeBytes: Long): Boolean {
        if (name !in REQUIRED_FILES) return false
        return if (name.endsWith(".mnn")) sizeBytes >= MIN_MNN_BYTES else sizeBytes > 0L
    }

    /**
     * Returns the directory holding all 4 required MNN files, checking [root] first and then
     * [root]/mnn, or null when incomplete or corrupted (e.g. unpulled Git LFS pointers).
     */
    fun findModelDir(root: File): File? {
        if (!root.isDirectory) return null
        val candidates = listOf(root, File(root, "mnn"))
        for (dir in candidates) {
            if (!dir.isDirectory) continue
            val ok = REQUIRED_FILES.all { name ->
                val f = File(dir, name)
                f.isFile && isValidModelFile(name, f.length())
            }
            if (ok) return dir
        }
        return null
    }

    /**
     * Excludes non-streaming or ONNX subtrees when extracting a VoxNexus model zip archive.
     */
    fun isExcludedZipPath(entryPath: String): Boolean {
        val norm = entryPath.replace('\\', '/').lowercase()
        if (norm.contains("__macosx/")) return true
        val segments = norm.split('/')
        return segments.any { seg ->
            seg == "onnx" || seg == "int8" || seg == "offline" || seg == "mnn-offline" || seg == "offline-int8"
        }
    }
}

/**
 * Lightweight endpointing state machine for streaming 16 kHz microphone audio into VoxNexus.
 *
 * - Before speech begins: waits up to [noSpeechTimeoutMs], then returns [Decision.NO_SPEECH].
 * - Once speech has been detected and text is present: returns [Decision.FINALIZE] when either
 *   the native recognizer/VAD signals an endpoint or [postSpeechSilenceMs] of silence elapses.
 * - Safety cap: returns [Decision.FINALIZE] after [maxUtteranceMs] of audio.
 */
internal class VoxNexusEndpointTracker(
    private val noSpeechTimeoutMs: Long = 8_000L,
    private val postSpeechSilenceMs: Long = 1_500L,
    private val maxUtteranceMs: Long = 30_000L,
) {
    enum class Decision { CONTINUE, FINALIZE, NO_SPEECH }

    private var elapsedMs = 0L
    private var silenceAfterSpeechMs = 0L
    private var speechSeen = false

    fun onChunk(
        chunkDurationMs: Long,
        vadSpeech: Boolean,
        nativeEndpoint: Boolean,
        currentText: String,
    ): Decision {
        val dt = chunkDurationMs.coerceAtLeast(0L)
        elapsedMs += dt
        val hasText = currentText.isNotBlank()

        if (vadSpeech || hasText) {
            speechSeen = true
        }

        if (vadSpeech) {
            silenceAfterSpeechMs = 0L
        } else if (speechSeen) {
            silenceAfterSpeechMs += dt
        }

        if (speechSeen && hasText && (nativeEndpoint || silenceAfterSpeechMs >= postSpeechSilenceMs)) {
            return Decision.FINALIZE
        }
        if (elapsedMs >= maxUtteranceMs) {
            return if (hasText) Decision.FINALIZE else Decision.NO_SPEECH
        }
        if (!speechSeen && elapsedMs >= noSpeechTimeoutMs) {
            return Decision.NO_SPEECH
        }
        return Decision.CONTINUE
    }
}
