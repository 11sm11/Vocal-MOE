package io.bigmoeonedge.app.engine

import org.json.JSONArray
import org.json.JSONObject

/** The adapters of a configuration, with one added or removed from the Models screen. */
internal object Loras {
    data class Entry(val path: String, val scale: Double)

    fun parse(text: String): List<Entry> {
        if (text.isEmpty()) return emptyList()
        val fields = mutableListOf<String>()
        val field = StringBuilder()
        var quoted = false
        var i = 0
        while (i < text.length) {
            val c = text[i]
            if (c == '"') {
                if (!quoted && field.isNotEmpty()) field.append(c)
                else if (quoted && i + 1 < text.length && text[i + 1] == '"') {
                    field.append('"')
                    i++
                } else quoted = !quoted
            } else if (c == ',' && !quoted) {
                fields.add(field.toString())
                field.setLength(0)
            } else field.append(c)
            i++
        }
        fields.add(field.toString())
        return fields.map { item ->
            val colon = item.lastIndexOf(':')
            val drive = colon == 1 && (item[0] in 'A'..'Z' || item[0] in 'a'..'z')
            if (colon < 0 || drive) Entry(item, 1.0)
            else Entry(item.substring(0, colon), item.substring(colon + 1).toDouble())
        }
    }

    fun toggle(cfg: ConfigState, path: String, chosen: Boolean): Map<String, Any?> {
        val entries = mutableListOf<Entry>()
        val legacy = cfg.text("lora")
        if (legacy.isNotEmpty()) entries.add(Entry(legacy, (cfg.value("lora-scale") as? Number)?.toDouble() ?: 1.0))
        entries.addAll(parse(cfg.text("lora-scaled")))
        if (chosen) {
            val exact = entries.any { it.path == path }
            entries.removeAll {
                if (exact) it.path == path else it.path.substringAfterLast('/') == path.substringAfterLast('/')
            }
        } else if (entries.none { it.path == path }) {
            entries.add(Entry(path, 1.0))
        }
        val list = JSONArray()
        for (e in entries) list.put(JSONObject().put("path", e.path).put("scale", e.scale))
        return mapOf("lora" to "", "lora-scale" to 1, "lora-scaled" to list)
    }
}
