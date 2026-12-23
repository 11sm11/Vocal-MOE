package io.bigmoeonedge.app

import io.bigmoeonedge.app.chat.SystemPromptPresets
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder
import java.io.File

/** Saved system prompt presets (personalities) and the active system prompt, kept on the phone. */
class SystemPromptPresetsTest {
    @get:Rule val tmp = TemporaryFolder()

    private fun file() = File(tmp.root, SystemPromptPresets.FILE_NAME)

    private fun open(): SystemPromptPresets = SystemPromptPresets(file()).also { it.load() }

    @Test
    fun aFreshStoreHasNoPromptAndNoPresets() {
        val s = open()
        assertEquals("", s.active())
        assertTrue(s.list().isEmpty())
    }

    @Test
    fun aSavedPresetKeepsItsNameAndPromptAcrossRestarts() {
        val s = open()
        val p = s.savePreset("  Pirate ", "Speak like a pirate.")!!
        assertEquals("Pirate", p.name)
        s.save()
        val again = open()
        assertEquals(1, again.list().size)
        assertEquals(p.id, again.list()[0].id)
        assertEquals("Pirate", again.list()[0].name)
        assertEquals("Speak like a pirate.", again.list()[0].prompt)
    }

    @Test
    fun aBlankNameIsRejected() {
        val s = open()
        assertNull(s.savePreset("   ", "x"))
        assertTrue(s.list().isEmpty())
    }

    @Test
    fun savingTheSameNameOverwritesInsteadOfDuplicating() {
        val s = open()
        val first = s.savePreset("Coach", "Be strict.")!!
        s.savePreset("Chef", "Talk food.")
        val second = s.savePreset("coach", "Be kind.")!!
        assertEquals(first.id, second.id)
        s.save()
        val list = open().list()
        assertEquals(2, list.size)
        assertEquals("coach", list[0].name)
        assertEquals("Be kind.", list[0].prompt)
        assertEquals("Chef", list[1].name)
    }

    @Test
    fun loadingAPresetMakesItTheActivePromptAndItPersists() {
        val s = open()
        val pirate = s.savePreset("Pirate", "Speak like a pirate.")!!
        s.savePreset("Chef", "Talk food.")
        assertNotNull(s.loadPreset(pirate.id))
        assertEquals("Speak like a pirate.", s.active())
        s.save()
        assertEquals("Speak like a pirate.", open().active())
        assertNull(s.loadPreset("missing"))
        assertEquals("Speak like a pirate.", s.active())
    }

    @Test
    fun deletingAPresetRemovesOnlyThatOneAndKeepsTheActivePrompt() {
        val s = open()
        val a = s.savePreset("A", "alpha")!!
        val b = s.savePreset("B", "beta")!!
        s.loadPreset(a.id)
        assertTrue(s.deletePreset(a.id))
        assertFalse(s.deletePreset(a.id))
        s.save()
        val again = open()
        assertEquals(listOf(b.id), again.list().map { it.id })
        assertEquals("alpha", again.active())
    }

    @Test
    fun theActivePromptCanBeEditedAndClearedAndPersists() {
        var s = open()
        s.setActive("  Custom personality.  ")
        s.save()
        assertEquals("Custom personality.", open().active())
        s = open()
        s.setActive("   ")
        s.save()
        assertEquals("", open().active())
    }

    @Test
    fun aBlankActivePromptIsLeftOutOfANewConversation() {
        // Chat.send puts "system" on a new conversation only when the draft prompt is not empty.
        val s = open()
        s.setActive("")
        val body = org.json.JSONObject().put("title", "Hi")
        if (s.active().isNotEmpty()) body.put("system", s.active())
        assertFalse(body.has("system"))
        s.setActive("Be brief.")
        if (s.active().isNotEmpty()) body.put("system", s.active())
        assertEquals("Be brief.", body.getString("system"))
    }

    @Test
    fun anUnreadableFileFallsBackToNoPrompt() {
        file().writeText("not json")
        val s = open()
        assertEquals("", s.active())
        assertTrue(s.list().isEmpty())
    }
}
