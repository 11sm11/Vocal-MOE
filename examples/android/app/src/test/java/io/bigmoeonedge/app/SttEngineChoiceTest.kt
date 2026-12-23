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

    @Test
    fun endpointTrackerReturnsNoSpeechAfterTimeoutWithoutSpeech() {
        val tracker = VoxNexusEndpointTracker(noSpeechTimeoutMs = 500L, postSpeechSilenceMs = 300L, maxUtteranceMs = 5_000L)
        repeat(4) {
            assertEquals(
                VoxNexusEndpointTracker.Decision.CONTINUE,
                tracker.onChunk(100L, vadSpeech = false, nativeEndpoint = false, currentText = ""),
            )
        }
        assertEquals(
            VoxNexusEndpointTracker.Decision.NO_SPEECH,
            tracker.onChunk(100L, vadSpeech = false, nativeEndpoint = false, currentText = ""),
        )
    }

    @Test
    fun endpointTrackerFinalizesOnNativeEndpointOrTrailingSilenceAfterSpeech() {
        val t1 = VoxNexusEndpointTracker(noSpeechTimeoutMs = 5_000L, postSpeechSilenceMs = 500L, maxUtteranceMs = 10_000L)
        assertEquals(
            VoxNexusEndpointTracker.Decision.CONTINUE,
            t1.onChunk(100L, vadSpeech = true, nativeEndpoint = false, currentText = "Hello"),
        )
        assertEquals(
            VoxNexusEndpointTracker.Decision.FINALIZE,
            t1.onChunk(100L, vadSpeech = false, nativeEndpoint = true, currentText = "Hello world."),
        )

        val t2 = VoxNexusEndpointTracker(noSpeechTimeoutMs = 5_000L, postSpeechSilenceMs = 300L, maxUtteranceMs = 10_000L)
        assertEquals(
            VoxNexusEndpointTracker.Decision.CONTINUE,
            t2.onChunk(100L, vadSpeech = true, nativeEndpoint = false, currentText = "Testing"),
        )
        assertEquals(
            VoxNexusEndpointTracker.Decision.CONTINUE,
            t2.onChunk(200L, vadSpeech = false, nativeEndpoint = false, currentText = "Testing"),
        )
        assertEquals(
            VoxNexusEndpointTracker.Decision.FINALIZE,
            t2.onChunk(100L, vadSpeech = false, nativeEndpoint = false, currentText = "Testing"),
        )
    }

    @Test
    fun endpointTrackerCapsAtMaxUtteranceDuration() {
        val tracker = VoxNexusEndpointTracker(noSpeechTimeoutMs = 5_000L, postSpeechSilenceMs = 1_500L, maxUtteranceMs = 300L)
        assertEquals(
            VoxNexusEndpointTracker.Decision.CONTINUE,
            tracker.onChunk(200L, vadSpeech = true, nativeEndpoint = false, currentText = "Long speech"),
        )
        assertEquals(
            VoxNexusEndpointTracker.Decision.FINALIZE,
            tracker.onChunk(100L, vadSpeech = true, nativeEndpoint = false, currentText = "Long speech"),
        )
        assertNotNull(VoxNexusModelLayout.HF_REPO_URL)
    }

    private fun writeDummyModel(dir: File, mnnSize: Int) {
        File(dir, "encoder.mnn").writeBytes(ByteArray(mnnSize) { 1 })
        File(dir, "decoder.mnn").writeBytes(ByteArray(mnnSize) { 2 })
        File(dir, "joiner.mnn").writeBytes(ByteArray(mnnSize) { 3 })
        File(dir, "tokens.txt").writeText("<blk> 0\n")
    }
}
