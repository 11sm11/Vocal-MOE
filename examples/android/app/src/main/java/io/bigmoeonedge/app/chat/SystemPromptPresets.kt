package io.bigmoeonedge.app.chat

import org.json.JSONArray
import org.json.JSONObject
import java.io.File
import java.util.UUID

/** A saved system prompt ("personality"): [id] is fixed, [name] is what the person sees. */
data class SystemPromptPreset(val id: String, val name: String, val prompt: String)

/**
 * Saved system prompt presets and the active system prompt, kept as JSON in one file in the app's
 * private files directory ([FILE_NAME]), so they survive app restarts and signing out.
 */
class SystemPromptPresets(private val file: File) {
    private val presets = ArrayList<SystemPromptPreset>()
    private var active: String = ""

    /** Reads the file if it exists. A missing or unreadable file leaves no presets and no prompt. */
    @Synchronized
    fun load() {
        presets.clear()
        active = ""
        if (!file.isFile) return
        try {
            val root = JSONObject(file.readText(Charsets.UTF_8))
            active = root.optString("active", "")
            val arr = root.optJSONArray("presets") ?: JSONArray()
            for (i in 0 until arr.length()) {
                val o = arr.optJSONObject(i) ?: continue
                val name = o.optString("name").trim()
                if (name.isEmpty()) continue
                val id = o.optString("id").ifEmpty { UUID.randomUUID().toString() }
                presets.add(SystemPromptPreset(id, name, o.optString("prompt", "")))
            }
        } catch (_: Exception) {
            presets.clear()
            active = ""
        }
    }

    @Synchronized
    fun save() {
        val root = JSONObject().put("active", active)
        val arr = JSONArray()
        for (p in presets) arr.put(JSONObject().put("id", p.id).put("name", p.name).put("prompt", p.prompt))
        root.put("presets", arr)
        val parent = file.parentFile
        if (parent != null && !parent.isDirectory) parent.mkdirs()
        val tmp = File(parent, file.name + ".tmp")
        tmp.writeText(root.toString(), Charsets.UTF_8)
        if (file.exists()) file.delete()
        if (!tmp.renameTo(file)) throw java.io.IOException("Could not write " + file)
    }

    @Synchronized
    fun active(): String = active

    /** Sets the active system prompt; blank (or only spaces) means none. */
    @Synchronized
    fun setActive(prompt: String) {
        active = prompt.trim()
    }

    @Synchronized
    fun list(): List<SystemPromptPreset> = presets.toList()

    /**
     * Saves [prompt] under [name]. A preset with the same name (ignoring case and surrounding
     * spaces) is overwritten in place. Returns the saved preset, or null when the name is blank.
     */
    @Synchronized
    fun savePreset(name: String, prompt: String): SystemPromptPreset? {
        val clean = name.trim()
        if (clean.isEmpty()) return null
        val text = prompt.trim()
        val i = presets.indexOfFirst { it.name.equals(clean, ignoreCase = true) }
        if (i >= 0) {
            val updated = SystemPromptPreset(presets[i].id, clean, text)
            presets[i] = updated
            return updated
        }
        val created = SystemPromptPreset(UUID.randomUUID().toString(), clean, text)
        presets.add(created)
        return created
    }

    /** Makes the preset [id] the active prompt and returns it, or null when there is no such preset. */
    @Synchronized
    fun loadPreset(id: String): SystemPromptPreset? {
        val p = presets.firstOrNull { it.id == id } ?: return null
        active = p.prompt
        return p
    }

    @Synchronized
    fun deletePreset(id: String): Boolean = presets.removeAll { it.id == id }

    companion object {
        const val FILE_NAME = "system_prompt_presets.json"
    }
}
