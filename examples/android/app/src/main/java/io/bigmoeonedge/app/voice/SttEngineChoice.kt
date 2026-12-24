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
 * Endpointing state machine for streaming 16 kHz microphone audio into VoxNexus.
 *
 * - 5-second floor ([minListenMs]): never ends the listen during the first 5 s, whatever the
 *   native recognizer/VAD signals; speech is still tracked.
 * - After the floor: a 5-second silence clock ([postSpeechSilenceMs]) starts at the floor and
 *   resets whenever the VAD hears speech. Once 5 s of silence has passed, returns
 *   [Decision.FINALIZE] if speech was heard and text is present, otherwise [Decision.NO_SPEECH].
 * - The native endpoint signal is ignored for ending a listen (it fires on short breath pauses).
 * - Safety cap: after [maxUtteranceMs] (2 minutes) returns [Decision.FINALIZE] if there is text,
 *   otherwise [Decision.NO_SPEECH].
 */
internal class VoxNexusEndpointTracker(
    private val minListenMs: Long = 5_000L,
    private val postSpeechSilenceMs: Long = 5_000L,
    private val maxUtteranceMs: Long = 120_000L,
) {
    enum class Decision { CONTINUE, FINALIZE, NO_SPEECH }

    private var elapsedMs = 0L
    private var silenceAfterFloorMs = 0L
    private var speechSeen = false

    fun onChunk(
        chunkDurationMs: Long,
        vadSpeech: Boolean,
        @Suppress("UNUSED_PARAMETER") nativeEndpoint: Boolean,
        currentText: String,
    ): Decision {
        val dt = chunkDurationMs.coerceAtLeast(0L)
        val before = elapsedMs
        elapsedMs += dt
        val hasText = currentText.isNotBlank()

        if (vadSpeech || hasText) {
            speechSeen = true
        }

        if (elapsedMs >= minListenMs) {
            if (vadSpeech) {
                silenceAfterFloorMs = 0L
            } else {
                // Count only the part of this chunk at or after the floor.
                silenceAfterFloorMs += if (before >= minListenMs) dt else elapsedMs - minListenMs
            }
        }

        if (elapsedMs >= maxUtteranceMs) {
            return if (hasText) Decision.FINALIZE else Decision.NO_SPEECH
        }
        if (elapsedMs < minListenMs) {
            return Decision.CONTINUE
        }
        if (silenceAfterFloorMs >= postSpeechSilenceMs) {
            return if (speechSeen && hasText) Decision.FINALIZE else Decision.NO_SPEECH
        }
        return Decision.CONTINUE
    }
}

/** Listening floor (seconds) for every STT listener: never ends the listen before this. Default 5 s, range 0..30 s. */
internal const val STT_LISTEN_FLOOR_DEFAULT_SEC = 5
internal const val STT_LISTEN_FLOOR_MIN_SEC = 0
internal const val STT_LISTEN_FLOOR_MAX_SEC = 30

/** Silence after (seconds) for every STT listener: silence after the floor before the listen ends. Default 5 s, range 1..15 s. */
internal const val STT_SILENCE_AFTER_DEFAULT_SEC = 5
internal const val STT_SILENCE_AFTER_MIN_SEC = 1
internal const val STT_SILENCE_AFTER_MAX_SEC = 15

internal fun clampSttListenFloorSec(sec: Int): Int =
    sec.coerceIn(STT_LISTEN_FLOOR_MIN_SEC, STT_LISTEN_FLOOR_MAX_SEC)

internal fun clampSttSilenceAfterSec(sec: Int): Int =
    sec.coerceIn(STT_SILENCE_AFTER_MIN_SEC, STT_SILENCE_AFTER_MAX_SEC)

/** Shows a setting's seconds, e.g. "5s", or "0s (off)" when the listening floor is 0. */
internal fun sttSecondsLabel(sec: Int): String = if (sec <= 0) "0s (off)" else "${sec}s"
