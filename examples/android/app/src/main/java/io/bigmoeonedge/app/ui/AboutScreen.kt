package io.bigmoeonedge.app.ui

import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ExperimentalLayoutApi
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.text.selection.SelectionContainer
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Scaffold
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.material3.TopAppBar
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.platform.LocalClipboardManager
import androidx.compose.ui.platform.LocalUriHandler
import androidx.compose.ui.text.AnnotatedString
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import io.bigmoeonedge.app.BuildConfig
import io.bigmoeonedge.app.engine.Engine
import kotlinx.coroutines.delay

private const val ENGINE_VERSION_FALLBACK = "0.56.0"
private const val ABOUT_COPIED_SHOWN_MS = 1500L

private data class AboutLink(val name: String, val description: String, val url: String)
private data class AboutSpec(val label: String, val value: String)

private val ABOUT_LINKS = listOf(
    AboutLink(
        name = "Vocal MOE Remote",
        description = "Lightweight Android companion app for hands-free voice (Always Listening, Call mode) and quick chat when the Vocal MOE server is switched on.",
        url = "https://github.com/11sm11/Vocal-MOE-Remote",
    ),
    AboutLink(
        name = "Vocal MOE",
        description = "Source code, releases, and documentation for the Vocal MOE desktop and Android editions.",
        url = "https://github.com/11sm11/Vocal-MOE",
    ),
    AboutLink(
        name = "Sherpa-ONNX",
        description = "Speech toolkit underlying SherpaTTS, used on Android for private on-device read-aloud text-to-speech (TTS).",
        url = "https://github.com/k2-fsa/sherpa-onnx",
    ),
    AboutLink(
        name = "SherpaTTS",
        description = "Android system TTS engine (default on the Android edition) so replies can be spoken without leaving the phone.",
        url = "https://github.com/woheller69/ttsEngine",
    ),
    AboutLink(
        name = "Whisper (whisperIME)",
        description = "On-device Android speech-to-text app credited for private microphone dictation alongside Android's default recognizer. On desktop and web, voice uses the browser's Web Speech API.",
        url = "https://github.com/woheller69/whisperIME",
    ),
)

private val ABOUT_SPECS = listOf(
    AboutSpec(
        label = "Model format & streaming",
        value = "Runs GGUF models on top of llama.cpp and ggml without a fork of its streaming path. Keeps shared weights and hot MoE experts in RAM while streaming cold experts from flash or disk via O_DIRECT, so models larger than memory can run. Supports vision projector files (mmproj) for image reading and automatic hardware planning (--auto).",
    ),
    AboutSpec(
        label = "Compute backends",
        value = "Backends load as modular ggml libraries beside the executable: CPU (with instruction-set variants), Vulkan (Linux, Windows, Android module), CUDA and HIP/ROCm (Linux and Windows GPU packs), Metal (macOS), and Hexagon NPU prefill (Android; experimental on Windows ARM64). OpenCL is also built for Android and Windows ARM64 but gated by the planner's correctness check.",
    ),
    AboutSpec(
        label = "HTTP API",
        value = "Built-in bmoe-server serves /api/* alongside OpenAI-compatible (/v1/chat/completions, /v1/completions, /v1/models, /v1/responses), Anthropic-compatible (/v1/messages, /v1/messages/count_tokens), and llama-server-compatible endpoints (/health, /v1/health).",
    ),
    AboutSpec(
        label = "Two-tier network auth",
        value = "When Serve on the network is enabled, the Admin API key grants full access to /api/* and /v1/* (sent via Authorization: Bearer or X-Api-Key). An optional Chat password allows only /api/info, /api/events, and conversation routes (list, create, read, rename, delete, system, messages, edit, stop), returning 403 for server controls. /health and /v1/health answer without a key. On Android, Settings → Serve on the network configures the API key and port.",
    ),
    AboutSpec(
        label = "On-device RAG & file attach",
        value = "Settings → Documents indexes PDF and plain text files using a quantized 384-dim ONNX embedding model and vocab.txt. Search is off by default per chat and toggled with + → Include documents. Individual PDFs or text files can also be attached directly to a message via + → File.",
    ),
    AboutSpec(
        label = "Built-in & custom tools",
        value = "Optional web search (DuckDuckGo, Bing, Yahoo, Startpage, Brave Web, Google, Brave Search API, Tavily, or self-hosted SearXNG) and web_fetch, device_info, opt-in location, calendar (read-only), and clipboard, plus sandboxed JavaScript custom tools (Rhino on Android, QuickJS on desktop) with strict host allow-lists.",
    ),
)

private val TOOL_FIELDS = listOf(
    "name (required, string): 3–40 characters matching ^[a-z][a-z0-9_]{2,39}\$ (lowercase letters, digits, underscores, starting with a letter). Cannot use a built-in tool name.",
    "description (required, string): non-empty summary of what the tool does and returns (max 600 characters).",
    "parameters (optional, object or JSON string): JSON Schema with \"type\": \"object\", \"properties\", and optional \"required\" array. Defaults to an empty object schema if omitted.",
    "hosts (optional, string[]): up to 10 approved domain names (e.g. \"api.example.com\"), no IP addresses, wildcards, schemes, or paths. Subdomains are allowed. A comma-, space-, or newline-separated string is also accepted.",
    "code (required, string): JavaScript source (max 20,000 characters) defining function run(args). Returns a string or JSON-serializable object/value. http.get/post return { status, ok, body, url }.",
    "Optional metadata: version (number, min 1), source (string), enabled (boolean, default true), added (number, Unix ms timestamp).",
)

internal const val ABOUT_CUSTOM_TOOL_EXAMPLE = """{
  "name": "example_lookup",
  "description": "Fetch a JSON record by id from api.example.com and return its summary.",
  "parameters": {
    "type": "object",
    "properties": {
      "id": {
        "type": "string",
        "description": "Record identifier to look up"
      }
    },
    "required": ["id"]
  },
  "hosts": ["api.example.com"],
  "code": "function run(args) {\n  var id = String(args.id || '').trim();\n  if (!id) return 'Error: id is required';\n  var res = http.get('https://api.example.com/v1/items/' + encodeURIComponent(id));\n  if (!res.ok) return 'Error: HTTP ' + res.status;\n  return JSON.parse(res.body);\n}\n",
  "version": 1,
  "enabled": true
}"""

private const val ABOUT_LEAD =
    "A private, local-first AI voice and chat assistant that runs GGUF and Mixture-of-Experts (MoE) models on your own hardware — with voice, tools, on-device document search (RAG), and optional network access."

private const val ABOUT_PURPOSE_BODY =
    "Your chats stay on your machine, with no account, cloud model, subscription, or analytics required. Online, opt-in tools let the model search the web, read pages, inspect device info, or run sandboxed JavaScript API tools. Offline, your loaded model and indexed documents keep working locally."

private const val ABOUT_LICENSE =
    "Apache-2.0 licensed fork of DarkProof Intelligence and BigMoeOnEdge."

private const val ABOUT_VOICE_NOTE =
    "On this phone, pick SherpaTTS or Google Speech and Android default or Whisper in Settings → Input/Output Audio. Desktop and web browsers use the built-in Web Speech API for mic dictation and spoken replies."

/**
 * About & Help: app purpose, companion links and credits, verified BigMoe engine specs,
 * and collapsible help guides matching the Android app's controls.
 */
@OptIn(ExperimentalMaterial3Api::class, ExperimentalLayoutApi::class)
@Composable
fun AboutScreen(modifier: Modifier = Modifier) {
    val engine by Engine.state.collectAsStateWithLifecycle()
    val uriHandler = LocalUriHandler.current
    val clipboard = LocalClipboardManager.current

    var setupOpen by rememberSaveable { mutableStateOf(true) }
    var generalOpen by rememberSaveable { mutableStateOf(false) }
    var toolsOpen by rememberSaveable { mutableStateOf(false) }
    var copyState by remember { mutableStateOf("idle") }

    LaunchedEffect(copyState) {
        if (copyState == "ok") {
            delay(ABOUT_COPIED_SHOWN_MS)
            copyState = "idle"
        }
    }

    val engineVersion = engine.info?.version?.takeIf { it.isNotBlank() } ?: ENGINE_VERSION_FALLBACK

    Scaffold(
        modifier = modifier,
        topBar = {
            TopAppBar(
                title = { Text("About") },
                navigationIcon = { Box(Modifier.padding(start = 16.dp)) { BrandMark(wordmark = false) } },
                colors = shellTopBarColors(),
            )
        },
    ) { padding ->
        Column(
            Modifier.padding(padding).fillMaxSize().verticalScroll(rememberScrollState()).padding(16.dp),
            verticalArrangement = Arrangement.spacedBy(14.dp),
        ) {
            Text(ABOUT_LEAD, style = MaterialTheme.typography.bodyMedium, color = MaterialTheme.colorScheme.onSurfaceVariant)

            // 1. App purpose
            BmoeCard(padding = 14.dp) {
                Text("What Vocal MOE does", fontWeight = FontWeight.Bold, fontSize = 15.sp, color = MaterialTheme.colorScheme.primary)
                Text(ABOUT_PURPOSE_BODY, style = MaterialTheme.typography.bodyMedium)
                FlowRow(
                    horizontalArrangement = Arrangement.spacedBy(8.dp),
                    verticalArrangement = Arrangement.spacedBy(6.dp),
                ) {
                    Chip("BigMoe engine $engineVersion", tokens.muted)
                    Chip("Android app ${BuildConfig.VERSION_NAME} (${BuildConfig.EDITION})", tokens.muted)
                }
                Hint(ABOUT_LICENSE)
            }

            // 2. Companion app, source & credits
            SectionTitle("Companion app, source & credits")
            BmoeCard(padding = 0.dp) {
                Column(Modifier.fillMaxWidth()) {
                    ABOUT_LINKS.forEachIndexed { index, link ->
                        if (index > 0) HorizontalDivider(color = tokens.line)
                        Column(
                            Modifier
                                .fillMaxWidth()
                                .clickable { runCatching { uriHandler.openUri(link.url) } }
                                .padding(horizontal = 14.dp, vertical = 12.dp),
                            verticalArrangement = Arrangement.spacedBy(4.dp),
                        ) {
                            Text(
                                "${link.name} ↗",
                                fontWeight = FontWeight.SemiBold,
                                fontSize = 15.sp,
                                color = MaterialTheme.colorScheme.primary,
                            )
                            Text(link.description, fontSize = 13.sp, color = MaterialTheme.colorScheme.onSurfaceVariant)
                            Text(link.url, fontFamily = MonoFont, fontSize = 12.sp, color = MaterialTheme.colorScheme.onSurfaceVariant)
                        }
                    }
                }
            }
            Hint(ABOUT_VOICE_NOTE)

            // 3. BigMoe engine specs
            SectionTitle("BigMoe engine specs")
            Hint("Verified capabilities from this repository and build.")
            BmoeCard(padding = 0.dp) {
                Column(Modifier.fillMaxWidth()) {
                    ABOUT_SPECS.forEachIndexed { index, spec ->
                        if (index > 0) HorizontalDivider(color = tokens.line)
                        Column(
                            Modifier.fillMaxWidth().padding(horizontal = 14.dp, vertical = 12.dp),
                            verticalArrangement = Arrangement.spacedBy(4.dp),
                        ) {
                            Text(spec.label, fontWeight = FontWeight.SemiBold, fontSize = 14.sp)
                            Text(spec.value, fontSize = 13.sp, color = MaterialTheme.colorScheme.onSurfaceVariant)
                        }
                    }
                }
            }

            // 4. Help (3 collapsible sections)
            SectionTitle("Help")
            Hint("Quick guides for setup, daily use, and custom tools.")
            BmoeCard(padding = 0.dp) {
                Column(Modifier.fillMaxWidth()) {
                    AboutHelpSection(
                        title = "How to set up Vocal MOE",
                        open = setupOpen,
                        onToggle = { setupOpen = !setupOpen },
                    ) {
                        HelpParagraph("1. Get and load a GGUF model: On first launch, Get started walks through picking a model. Any time after, open Models to search Hugging Face, paste a direct link to a gguf, or pick a file already on the phone (\"Or pick a gguf on the phone\" when empty, or Any other model → Show → Pick a file). Tap Download, then Load on the model row. Open Wizard to inspect the automatic hardware plan.")
                        HelpParagraph("2. Turn on Serve on the network: Open Settings → Serve on the network. Switch it on to restart the engine listening on your local network. Copy the Address and the API key (which gives full control of models, settings, and the server).")
                        HelpParagraph("3. Optional Port: In Serve on the network, leave Port empty for the default or choose a port from 1024 to 65535. If that port is already in use, the engine picks another and shows the active one. Note that traffic is unencrypted HTTP — use a trusted local network.")
                        HelpParagraph("4. Connect another device or Vocal MOE Remote: Enter the shown Address (base URL /v1 for OpenAI-compatible clients) and the API key when prompted.")
                    }

                    HorizontalDivider(color = tokens.line)

                    AboutHelpSection(
                        title = "General — how to use the app",
                        open = generalOpen,
                        onToggle = { generalOpen = !generalOpen },
                    ) {
                        HelpParagraph("Starting chats: Open the conversation drawer from the menu button in the top-left of Chat, then tap New conversation (or tap the + button in the top bar) and use Search conversations to filter. Type in the composer and tap Send. Tap the + button inside the composer to toggle Thinking, Pick from options, attach an Image or Take a photo (when a vision projector is loaded), attach a File (PDF or plain text), or toggle Include documents (RAG).")
                        HelpParagraph("Voice & microphone: Tap the speaker button in the composer to turn spoken replies on or off, the microphone button to dictate a message, or the handset button to start a hands-free voice call. Open Settings → Input/Output Audio to pick SherpaTTS or Google Speech for output, toggle Stream voice output, pick Android default or Whisper for input, and toggle Use Bluetooth headset mic.")
                        HelpParagraph("System prompts: Tap the info button in the top-right of Chat to open System prompt, write instructions for the current chat, and tap Save.")
                        HelpParagraph("Appearance, documents & metrics: Open Settings → Appearance to choose System or a colour palette, Settings → Documents to import the embedding model (.onnx), vocab (.txt), and PDF or text files for on-device search, and Settings → Metrics for live token figures and CSV recordings.")
                    }

                    HorizontalDivider(color = tokens.line)

                    AboutHelpSection(
                        title = "Custom Tools — JSON format & how to call them",
                        open = toolsOpen,
                        onToggle = { toolsOpen = !toolsOpen },
                    ) {
                        HelpParagraph("Custom tools are small sandboxed JavaScript functions defined by a JSON file. They run inside Rhino on Android with no filesystem, OS, fetch, async, require, or DOM access — only http.get(url, headers), http.post(url, body, contentType, headers), and log(...). Each run allows up to 8 HTTP requests, a 25 s timeout, 1 MB response bodies, and 5 redirects (all checked against approved hosts and blocked for local/private addresses). Results are capped at 12,000 characters.")

                        HelpHeading("Exact JSON fields (from CustomTool.parse)")
                        TOOL_FIELDS.forEach { field ->
                            Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                                Text("•", fontSize = 13.sp, color = MaterialTheme.colorScheme.onSurfaceVariant)
                                Text(field, fontSize = 13.sp, color = MaterialTheme.colorScheme.onSurface, modifier = Modifier.weight(1f))
                            }
                        }

                        Row(
                            Modifier.fillMaxWidth().padding(top = 6.dp),
                            verticalAlignment = Alignment.CenterVertically,
                        ) {
                            Text("Copyable JSON example", fontWeight = FontWeight.SemiBold, fontSize = 13.sp, modifier = Modifier.weight(1f))
                            TextButton(
                                shape = Corner,
                                contentPadding = PaddingValues(horizontal = 12.dp, vertical = 0.dp),
                                onClick = {
                                    copyState = runCatching {
                                        clipboard.setText(AnnotatedString(ABOUT_CUSTOM_TOOL_EXAMPLE))
                                        "ok"
                                    }.getOrElse { "failed" }
                                },
                            ) {
                                Text(if (copyState == "ok") "Copied" else "Copy", style = MaterialTheme.typography.labelMedium)
                            }
                        }
                        if (copyState == "failed") {
                            Text("Could not copy to clipboard.", fontSize = 12.sp, color = MaterialTheme.colorScheme.error)
                        }

                        Box(
                            Modifier
                                .fillMaxWidth()
                                .clip(SmallCorner)
                                .background(tokens.surface2)
                                .border(1.dp, tokens.line, SmallCorner),
                        ) {
                            SelectionContainer {
                                Text(
                                    ABOUT_CUSTOM_TOOL_EXAMPLE,
                                    style = CodeStyle.copy(fontSize = 12.sp, lineHeight = 17.sp),
                                    softWrap = false,
                                    modifier = Modifier.horizontalScroll(rememberScrollState()).padding(12.dp),
                                )
                            }
                        }

                        HelpHeading("How to import and toggle a custom tool")
                        HelpParagraph("Save the JSON as a .json file. Open Settings → Tools, make sure Let the model use tools and Let the model write and install tools are switched on, then tap Import tool and pick your file with the system file picker (up to 50 custom tools). Flip the switch on a tool row to turn it on or off, tap the row to inspect its version, date added, source, allowed hosts, and code, or tap Delete to remove it.")

                        HelpHeading("How the model calls it during chat")
                        HelpParagraph("When Let the model use tools and Let the model write and install tools are switched on, every enabled tool is exposed through the app's local loopback MCP tool server using its name, description, and parameters schema. Just ask in chat for what the tool provides — the model calls it by name with matching arguments, the Rhino sandbox runs function run(args), and the result appears as an expandable tool card in the conversation. Tools the model writes (create_tool) or installs (install_tool) itself pause for an Allow / Decline approval dialog first.")
                    }
                }
            }

            Spacer(Modifier.height(24.dp))
        }
    }
}

@Composable
private fun AboutHelpSection(
    title: String,
    open: Boolean,
    onToggle: () -> Unit,
    content: @Composable () -> Unit,
) {
    Column(Modifier.fillMaxWidth()) {
        Row(
            Modifier.fillMaxWidth().clickable(onClick = onToggle).padding(horizontal = 14.dp, vertical = 12.dp),
            verticalAlignment = Alignment.CenterVertically,
        ) {
            Text(title, fontWeight = FontWeight.Bold, fontSize = 15.sp, color = MaterialTheme.colorScheme.primary, modifier = Modifier.weight(1f))
            Text(if (open) "v" else ">", color = MaterialTheme.colorScheme.onSurfaceVariant)
        }
        if (open) {
            Column(
                Modifier.fillMaxWidth().padding(start = 14.dp, end = 14.dp, bottom = 14.dp),
                verticalArrangement = Arrangement.spacedBy(8.dp),
            ) {
                content()
            }
        }
    }
}

@Composable
private fun HelpHeading(text: String) {
    Text(text, fontWeight = FontWeight.SemiBold, fontSize = 13.sp, modifier = Modifier.padding(top = 6.dp))
}

@Composable
private fun HelpParagraph(text: String) {
    Text(text, fontSize = 13.sp, color = MaterialTheme.colorScheme.onSurface)
}
