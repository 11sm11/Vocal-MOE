package io.bigmoeonedge.app

import io.bigmoeonedge.app.voice.Voice
import io.bigmoeonedge.app.voice.VoxNexusEndpointTracker
import io.bigmoeonedge.app.voice.VoxNexusModelLayout
import io.bigmoeonedge.app.voice.normalizeSttEngine
import io.bigmoeonedge.app.voice.sttDisplayName
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder
import java.io.File

class SttEngineChoiceTest {
    private val C = VoxNexusEndpointTracker.Decision.CONTINUE
    private val F = VoxNexusEndpointTracker.Decision.FINALIZE
    private val N = VoxNexusEndpointTracker.Decision.NO_SPEECH


    @get:Rule
    val tmp = TemporaryFolder()

    @Test
    fun normalizeSttEngineDefaultsToAndroidAndPreservesKnownOptions() {
        assertEquals(Voice.STT_ANDROID, normalizeSttEngine(null))
        assertEquals(Voice.STT_ANDROID, normalizeSttEngine(""))
        assertEquals(Voice.STT_ANDROID, normalizeSttEngine("unknown"))
        assertEquals(Voice.STT_ANDROID, normalizeSttEngine("android"))
        assertEquals(Voice.STT_WHISPER, normalizeSttEngine("whisper"))
        assertEquals(Voice.STT_WHISPER, normalizeSttEngine("  whisper  "))
        assertEquals(Voice.STT_VOXNEXUS, normalizeSttEngine("voxnexus"))
        assertEquals(Voice.STT_VOXNEXUS, normalizeSttEngine("  voxnexus\t"))
    }

    @Test
    fun sttDisplayNamesMatchExpectedLabels() {
        assertEquals("Android", sttDisplayName(Voice.STT_ANDROID))
        assertEquals("Whisper", sttDisplayName(Voice.STT_WHISPER))
        assertEquals("VoxNexus", sttDisplayName(Voice.STT_VOXNEXUS))
        assertEquals("Android", sttDisplayName("something-else"))
    }

    @Test
    fun modelLayoutFindsFlatAndMnnSubdirAndRejectsLfsPointers() {
        val flat = tmp.newFolder("flat")
        writeDummyModel(flat, mnnSize = 2048)
        assertEquals(flat, VoxNexusModelLayout.findModelDir(flat))

        val nested = tmp.newFolder("nested")
        val mnnSub = File(nested, "mnn").apply { mkdirs() }
        writeDummyModel(mnnSub, mnnSize = 2048)
        assertEquals(mnnSub, VoxNexusModelLayout.findModelDir(nested))

        // LFS pointer (< 1024 bytes) must be rejected.
        val lfs = tmp.newFolder("lfs")
        writeDummyModel(lfs, mnnSize = 132)
        assertNull(VoxNexusModelLayout.findModelDir(lfs))

        // Missing file must be rejected.
        val partial = tmp.newFolder("partial")
        writeDummyModel(partial, mnnSize = 2048)
        File(partial, "joiner.mnn").delete()
        assertNull(VoxNexusModelLayout.findModelDir(partial))
    }

    @Test
    fun zipPathExclusionSkipsOnnxAndOfflineSubtrees() {
        assertFalse(VoxNexusModelLayout.isExcludedZipPath("mnn/encoder.mnn"))
        assertFalse(VoxNexusModelLayout.isExcludedZipPath("encoder.mnn"))
        assertTrue(VoxNexusModelLayout.isExcludedZipPath("onnx/encoder.onnx"))
        assertTrue(VoxNexusModelLayout.isExcludedZipPath("int8/encoder.onnx"))
        assertTrue(VoxNexusModelLayout.isExcludedZipPath("mnn-offline/encoder.mnn"))
        assertTrue(VoxNexusModelLayout.isExcludedZipPath("__MACOSX/mnn/._encoder.mnn"))
    }

    private fun feed(
        t: VoxNexusEndpointTracker,
        ms: Long,
        vad: Boolean,
        text: String,
        native: Boolean = false,
        step: Long = 100L,
    ): VoxNexusEndpointTracker.Decision {
        var d = VoxNexusEndpointTracker.Decision.CONTINUE
        var left = ms
        while (left > 0) {
            val c = minOf(step, left)
            d = t.onChunk(c, vadSpeech = vad, nativeEndpoint = native, currentText = text)
            if (d != VoxNexusEndpointTracker.Decision.CONTINUE) return d
            left -= c
        }
        return d
    }

    @Test
    fun endpointTrackerKeepsListeningThroughTenSecondFloorDespiteNativeEndpointsAndSilence() {
        val t = VoxNexusEndpointTracker()
        // Speech for 2 s, then silence with native endpoints firing on every chunk.
        assertEquals(C, feed(t, 2_000L, vad = true, text = "Hello there"))
        assertEquals(C, feed(t, 3_000L, vad = false, text = "Hello there.", native = true))
        assertEquals(C, feed(t, 4_900L, vad = false, text = "Hello there.", native = true))
        // 9.9 s total: still listening.
        assertEquals(9_900L, 2_000L + 3_000L + 4_900L)
    }

    @Test
    fun endpointTrackerStartsFiveSecondSilenceClockAtTenSeconds() {
        val t = VoxNexusEndpointTracker()
        assertEquals(C, feed(t, 2_000L, vad = true, text = "Hello"))
        assertEquals(C, feed(t, 8_000L, vad = false, text = "Hello.", native = true)) // 10.0 s
        assertEquals(C, feed(t, 4_900L, vad = false, text = "Hello.")) // 14.9 s
        assertEquals(F, feed(t, 100L, vad = false, text = "Hello.")) // 15.0 s
    }

    @Test
    fun endpointTrackerResetsSilenceClockWhenSpeechResumesAfterFloor() {
        val t = VoxNexusEndpointTracker()
        assertEquals(C, feed(t, 3_000L, vad = true, text = "First sentence"))
        assertEquals(C, feed(t, 7_000L, vad = false, text = "First sentence.")) // 10.0 s
        assertEquals(C, feed(t, 3_000L, vad = false, text = "First sentence.")) // 13.0 s
        assertEquals(C, feed(t, 1_000L, vad = true, text = "First sentence. Second")) // 14.0 s, reset
        assertEquals(C, feed(t, 4_900L, vad = false, text = "First sentence. Second one.")) // 18.9 s
        assertEquals(F, feed(t, 100L, vad = false, text = "First sentence. Second one.")) // 19.0 s
    }

    @Test
    fun endpointTrackerReturnsNoSpeechWhenNothingHeardByFifteenSeconds() {
        val t = VoxNexusEndpointTracker()
        assertEquals(C, feed(t, 10_000L, vad = false, text = ""))
        assertEquals(C, feed(t, 4_900L, vad = false, text = ""))
        assertEquals(N, feed(t, 100L, vad = false, text = ""))
    }

    @Test
    fun endpointTrackerCapsAtTwoMinuteMaxUtterance() {
        val t = VoxNexusEndpointTracker()
        assertEquals(C, feed(t, 119_000L, vad = true, text = "Long thought", step = 1_000L))
        assertEquals(F, feed(t, 1_000L, vad = true, text = "Long thought", step = 1_000L))

        val silent = VoxNexusEndpointTracker()
        assertEquals(N, feed(silent, 120_000L, vad = true, text = "", step = 1_000L))
        assertNotNull(VoxNexusModelLayout.HF_REPO_URL)
    }

    private fun writeDummyModel(dir: File, mnnSize: Int) {
        File(dir, "encoder.mnn").writeBytes(ByteArray(mnnSize) { 1 })
        File(dir, "decoder.mnn").writeBytes(ByteArray(mnnSize) { 2 })
        File(dir, "joiner.mnn").writeBytes(ByteArray(mnnSize) { 3 })
        File(dir, "tokens.txt").writeText("<blk> 0\n")
    }
}
