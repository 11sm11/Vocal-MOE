package io.bigmoeonedge.app

import io.bigmoeonedge.app.voice.Voice
import io.bigmoeonedge.app.voice.normalizeTtsEngine
import io.bigmoeonedge.app.voice.ttsBindPackage
import io.bigmoeonedge.app.voice.ttsDisplayName
import io.bigmoeonedge.app.voice.ttsFallbackEngine
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

class TtsEngineChoiceTest {
    @Test
    fun normalizeDefaultsNullAndBlankToSherpa() {
        assertEquals(Voice.SHERPA_ENGINE, normalizeTtsEngine(null))
        assertEquals(Voice.SHERPA_ENGINE, normalizeTtsEngine(""))
        assertEquals(Voice.SHERPA_ENGINE, normalizeTtsEngine("   \t\n "))
    }

    @Test
    fun normalizeKeepsKnownAndUnknownPackagesAndTrimsWhitespace() {
        assertEquals(Voice.SHERPA_ENGINE, normalizeTtsEngine(Voice.SHERPA_ENGINE))
        assertEquals(Voice.GOOGLE_TTS, normalizeTtsEngine(Voice.GOOGLE_TTS))
        assertEquals(Voice.NEUVOICE_TTS, normalizeTtsEngine("com.neuvoice.tts"))
        assertEquals(Voice.SYSTEM_TTS, normalizeTtsEngine("system"))
        assertEquals("com.example.custom.tts", normalizeTtsEngine("com.example.custom.tts"))

        assertEquals(Voice.NEUVOICE_TTS, normalizeTtsEngine("  com.neuvoice.tts  "))
        assertEquals(Voice.SYSTEM_TTS, normalizeTtsEngine("  system\t"))
        assertEquals("com.example.custom.tts", normalizeTtsEngine("  com.example.custom.tts  "))
    }

    @Test
    fun bindPackageReturnsNullOnlyForSystemDefault() {
        assertNull(ttsBindPackage(Voice.SYSTEM_TTS))
        assertNull(ttsBindPackage("  system  "))
        assertEquals(Voice.SHERPA_ENGINE, ttsBindPackage(Voice.SHERPA_ENGINE))
        assertEquals(Voice.SHERPA_ENGINE, ttsBindPackage(""))
        assertEquals(Voice.GOOGLE_TTS, ttsBindPackage(Voice.GOOGLE_TTS))
        assertEquals(Voice.NEUVOICE_TTS, ttsBindPackage(Voice.NEUVOICE_TTS))
        assertEquals("com.example.custom.tts", ttsBindPackage("  com.example.custom.tts "))
    }

    @Test
    fun displayNamesMatchExpectedLabels() {
        assertEquals("SherpaTTS", ttsDisplayName(Voice.SHERPA_ENGINE))
        assertEquals("Google Speech", ttsDisplayName(Voice.GOOGLE_TTS))
        assertEquals("System default", ttsDisplayName(Voice.SYSTEM_TTS))
        assertEquals("NeuVoice", ttsDisplayName(Voice.NEUVOICE_TTS))
        assertEquals("com.example.custom.tts", ttsDisplayName("com.example.custom.tts"))
    }

    @Test
    fun fallbackOnlyWhenFailingEngineIsNotSherpa() {
        assertNull(ttsFallbackEngine(Voice.SHERPA_ENGINE))
        assertEquals(Voice.SHERPA_ENGINE, ttsFallbackEngine(Voice.GOOGLE_TTS))
        assertEquals(Voice.SHERPA_ENGINE, ttsFallbackEngine(Voice.NEUVOICE_TTS))
        assertEquals(Voice.SHERPA_ENGINE, ttsFallbackEngine(Voice.SYSTEM_TTS))
        assertEquals(Voice.SHERPA_ENGINE, ttsFallbackEngine("com.example.custom.tts"))
    }
}
