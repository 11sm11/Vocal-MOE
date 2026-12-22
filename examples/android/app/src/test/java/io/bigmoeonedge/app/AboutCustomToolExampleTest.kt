package io.bigmoeonedge.app

import io.bigmoeonedge.app.tools.CustomTool
import io.bigmoeonedge.app.tools.ScriptRunner
import io.bigmoeonedge.app.ui.ABOUT_CUSTOM_TOOL_EXAMPLE
import org.json.JSONObject
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/** Checks that the About screen's copyable custom tool JSON example is valid on Android. */
class AboutCustomToolExampleTest {
    @Test
    fun exampleParsesAndPassesScriptCheck() {
        val tool = CustomTool.parse(JSONObject(ABOUT_CUSTOM_TOOL_EXAMPLE), "about")
        assertEquals("example_lookup", tool.name)
        assertEquals(listOf("api.example.com"), tool.hosts)
        assertTrue(tool.enabled)
        assertNull(ScriptRunner.check(tool.code))
    }
}
