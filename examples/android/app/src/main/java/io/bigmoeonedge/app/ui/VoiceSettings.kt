package io.bigmoeonedge.app.ui

import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.selection.selectable
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.RadioButton
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.input.PasswordVisualTransformation
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import io.bigmoeonedge.app.voice.Voice
import io.bigmoeonedge.app.voice.VoxNexusAsr

/**
 * DarkProof voice: Settings > Input/Output Audio: which engine reads a reply aloud and which one
 * hears the microphone. Defaults keep the voice as it was: SherpaTTS out, the phone's recognizer in.
 * Laid out like Settings > Images (ImageSettings.kt).
 */
@Composable
fun VoiceSection(open: Boolean, onToggle: () -> Unit) {
    val ctx = LocalContext.current
    val tts by Voice.ttsEngine.collectAsStateWithLifecycle()
    val stt by Voice.sttEngine.collectAsStateWithLifecycle()
    val stream by Voice.streamOutput.collectAsStateWithLifecycle()
    val btMic by Voice.btMic.collectAsStateWithLifecycle()
    val listenFloor by Voice.sttListenFloorSec.collectAsStateWithLifecycle()
    val silenceAfter by Voice.sttSilenceAfterSec.collectAsStateWithLifecycle()
    val voxState by VoxNexusAsr.modelState.collectAsStateWithLifecycle()
    var hfToken by remember { mutableStateOf("") }
    val importZip = rememberLauncherForActivityResult(ActivityResultContracts.OpenDocument()) { uri ->
        if (uri != null) VoxNexusAsr.importFromZipUri(ctx, uri)
    }
    LaunchedEffect(open, stt) {
        if (open || stt == Voice.STT_VOXNEXUS) VoxNexusAsr.refreshStatus(ctx)
    }
    val ttsEngines = remember(open, tts) { Voice.availableTtsEngines(ctx) }
    val ttsLabel = ttsEngines.firstOrNull { it.packageName == tts }?.label ?: Voice.ttsName(tts)
    BmoeCard(padding = 12.dp) {
        Column(Modifier.fillMaxWidth().clickable(onClick = onToggle)) {
            Row(verticalAlignment = Alignment.CenterVertically) {
                Text("Input/Output Audio", fontWeight = FontWeight.Bold, fontSize = 15.sp, color = MaterialTheme.colorScheme.primary, modifier = Modifier.weight(1f))
                Text(
                    "$ttsLabel · ${Voice.sttName(stt)}",
                    fontSize = 13.sp, color = MaterialTheme.colorScheme.onSurfaceVariant,
                )
                Spacer(Modifier.width(8.dp))
                Text(if (open) "v" else ">", color = MaterialTheme.colorScheme.onSurfaceVariant)
            }
            Hint("The voice that reads replies, and the ear behind the microphone.")
        }
        if (!open) return@BmoeCard
        Text("Voice output", fontWeight = FontWeight.Bold, fontSize = 13.sp, modifier = Modifier.padding(top = 8.dp))
        ttsEngines.forEach { option ->
            val label = if (option.packageName == Voice.SHERPA_ENGINE) "${option.label} (default)" else option.label
            val help = when (option.packageName) {
                Voice.SHERPA_ENGINE -> "On this phone. Speaks in the voice picked in the SherpaTTS app."
                Voice.GOOGLE_TTS -> "Google's engine. Some voices are made on Google's servers."
                Voice.NEUVOICE_TTS -> "On this phone. Uses the voice picked in the NeuVoice app, including a cloned voice."
                Voice.SYSTEM_TTS -> "The phone's default text-to-speech engine."
                else -> "Installed text-to-speech engine."
            }
            VoiceChoice(label, help, tts == option.packageName) {
                Voice.setTtsEngine(ctx, option.packageName)
            }
        }
        OutlinedButton(
            onClick = { Voice.testVoice(ctx) },
            shape = Corner,
            modifier = Modifier.padding(top = 4.dp),
        ) {
            Text("Test voice")
        }
        SwitchRow(
            "Stream voice output",
            "Start reading while the reply is still being written, sentence by sentence. Off: the reply is read once it is finished.",
            stream,
        ) { Voice.setStreamOutput(ctx, it) }
        Text("Voice input", fontWeight = FontWeight.Bold, fontSize = 13.sp, modifier = Modifier.padding(top = 8.dp))
        VoiceChoice("Android default", "The phone's own recognizer. On most phones that is Google's.", stt == Voice.STT_ANDROID) {
            Voice.setSttEngine(ctx, Voice.STT_ANDROID)
        }
        VoiceChoice("Whisper", "On this phone, through the Whisper app (F-Droid). Fetches its model once, then works offline.", stt == Voice.STT_WHISPER) {
            Voice.setSttEngine(ctx, Voice.STT_WHISPER)
        }
        VoiceChoice("VoxNexus", "24M-parameter English ASR (~27 MB), runs on this phone with no separate app.", stt == Voice.STT_VOXNEXUS) {
            Voice.setSttEngine(ctx, Voice.STT_VOXNEXUS)
        }
        if (stt == Voice.STT_VOXNEXUS) {
            VoxNexusModelPanel(
                state = voxState,
                hfToken = hfToken,
                onHfTokenChange = { hfToken = it },
                onDownload = { VoxNexusAsr.downloadFromHuggingFace(ctx, hfToken) },
                onImportZip = { importZip.launch(arrayOf("application/zip", "application/octet-stream", "*/*")) },
                onDelete = { VoxNexusAsr.deleteModel(ctx) },
            )
        }
        SecondsStepper(
            "Listening floor",
            "Keeps listening at least this long, whatever you say. Applies to Android default, Whisper and VoxNexus.",
            listenFloor,
            io.bigmoeonedge.app.voice.STT_LISTEN_FLOOR_MIN_SEC,
            io.bigmoeonedge.app.voice.STT_LISTEN_FLOOR_MAX_SEC,
        ) { Voice.setSttListenFloorSec(ctx, it) }
        SecondsStepper(
            "Silence after",
            "After the floor, ends the listen once it has been quiet this long. Applies to Android default, Whisper and VoxNexus.",
            silenceAfter,
            io.bigmoeonedge.app.voice.STT_SILENCE_AFTER_MIN_SEC,
            io.bigmoeonedge.app.voice.STT_SILENCE_AFTER_MAX_SEC,
        ) { Voice.setSttSilenceAfterSec(ctx, it) }
        SwitchRow(
            "Use Bluetooth headset mic",
            "Listen through a connected Bluetooth headset's microphone. With none connected, the phone's microphone is used.",
            btMic,
        ) { Voice.setBtMic(ctx, it) }
        Hint(VOICE_PRIVACY)
    }
}

@Composable
private fun VoxNexusModelPanel(
    state: VoxNexusAsr.ModelState,
    hfToken: String,
    onHfTokenChange: (String) -> Unit,
    onDownload: () -> Unit,
    onImportZip: () -> Unit,
    onDelete: () -> Unit,
) {
    Column(Modifier.fillMaxWidth().padding(start = 32.dp, top = 4.dp, bottom = 6.dp)) {
        when (state) {
            is VoxNexusAsr.ModelState.Ready -> {
                Text("VoxNexus-ASR-en-24M-v1 ready (on-device).", fontSize = 12.sp, color = MaterialTheme.colorScheme.primary)
                OutlinedButton(
                    onClick = onDelete,
                    shape = Corner,
                    modifier = Modifier.padding(top = 4.dp),
                ) { Text("Remove model") }
            }
            is VoxNexusAsr.ModelState.Downloading -> {
                Text(state.detail, fontSize = 12.sp, color = MaterialTheme.colorScheme.onSurfaceVariant)
            }
            is VoxNexusAsr.ModelState.NotInstalled, is VoxNexusAsr.ModelState.Error -> {
                val msg = if (state is VoxNexusAsr.ModelState.Error) state.message else
                    "Model not installed (~25 MB). Download from Hugging Face (accept license at huggingface.co/voxnexusai/VoxNexus-ASR-en-24M-v1) or import VoxNexus-ASR-en-mnn.zip."
                Text(
                    msg,
                    fontSize = 12.sp,
                    color = if (state is VoxNexusAsr.ModelState.Error) MaterialTheme.colorScheme.error else MaterialTheme.colorScheme.onSurfaceVariant,
                )
                OutlinedTextField(
                    value = hfToken,
                    onValueChange = onHfTokenChange,
                    label = { Text("Hugging Face token (optional for zip import)") },
                    singleLine = true,
                    visualTransformation = PasswordVisualTransformation(),
                    modifier = Modifier.fillMaxWidth().padding(top = 6.dp),
                )
                Row(
                    Modifier.fillMaxWidth().padding(top = 6.dp),
                    horizontalArrangement = Arrangement.spacedBy(8.dp),
                ) {
                    OutlinedButton(onClick = onDownload, shape = Corner) { Text("Download") }
                    OutlinedButton(onClick = onImportZip, shape = Corner) { Text("Import .zip") }
                }
            }
        }
    }
}

/** What leaves the phone, said where the engines are picked. */
internal const val VOICE_PRIVACY =
    "Google's engines may send your voice, and the replies read to you, to Google. " +
        "For voice that never leaves this phone: SherpaTTS or NeuVoice out, Whisper or VoxNexus in."

@Composable
private fun VoiceChoice(label: String, help: String, selected: Boolean, onPick: () -> Unit) {
    Row(
        Modifier.fillMaxWidth()
            .selectable(selected = selected, role = Role.RadioButton) { if (!selected) onPick() }
            .padding(vertical = 4.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        RadioButton(selected = selected, onClick = null)
        Spacer(Modifier.width(8.dp))
        Column(Modifier.weight(1f)) {
            Text(label, fontSize = 15.sp)
            Text(help, fontSize = 12.sp, color = MaterialTheme.colorScheme.onSurfaceVariant)
        }
    }
}

/** A seconds setting with minus and plus buttons, showing its current value (e.g. "5s", "0s (off)"). */
@Composable
private fun SecondsStepper(label: String, description: String, value: Int, min: Int, max: Int, onChange: (Int) -> Unit) {
    Row(Modifier.fillMaxWidth().padding(vertical = 4.dp), verticalAlignment = Alignment.CenterVertically) {
        Column(Modifier.weight(1f)) {
            Text("$label (${io.bigmoeonedge.app.voice.sttSecondsLabel(value)})", fontSize = 15.sp)
            Text(description, fontSize = 12.sp, color = MaterialTheme.colorScheme.onSurfaceVariant)
        }
        OutlinedButton(onClick = { onChange(value - 1) }, enabled = value > min, shape = Corner) { Text("−") }
        Spacer(Modifier.width(4.dp))
        OutlinedButton(onClick = { onChange(value + 1) }, enabled = value < max, shape = Corner) { Text("+") }
    }
}

