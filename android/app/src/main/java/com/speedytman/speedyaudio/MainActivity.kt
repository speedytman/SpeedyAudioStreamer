package com.speedytman.speedyaudio

import android.Manifest
import android.media.AudioManager
import android.os.Build
import android.os.Bundle
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.activity.enableEdgeToEdge
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.isSystemInDarkTheme
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.material3.*
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle

class MainActivity : ComponentActivity() {
    // The notification holds the mute button, so ask up front.
    private val askNotifications = registerForActivityResult(ActivityResultContracts.RequestPermission()) {}

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        Hub.init(this)
        enableEdgeToEdge()
        volumeControlStream = AudioManager.STREAM_MUSIC
        if (savedInstanceState == null) {
            if (Build.VERSION.SDK_INT >= 33) askNotifications.launch(Manifest.permission.POST_NOTIFICATIONS)
            // Opening the app is all it takes to reconnect.
            if (Hub.state.value.pcs.any { it.enabled }) StreamService.start(this)
        }
        setContent { AppTheme { Screen() } }
    }

    override fun onStart() {
        super.onStart()
        Hub.setVisible(true)
    }

    override fun onStop() {
        Hub.setVisible(false)
        super.onStop()
    }
}

@Composable
private fun AppTheme(content: @Composable () -> Unit) {
    val dark = isSystemInDarkTheme()
    val context = LocalContext.current
    val colors = when {
        Build.VERSION.SDK_INT >= 31 -> if (dark) dynamicDarkColorScheme(context) else dynamicLightColorScheme(context)
        dark -> darkColorScheme()
        else -> lightColorScheme()
    }
    MaterialTheme(colorScheme = colors, content = content)
}

@OptIn(ExperimentalMaterial3Api::class)
@Composable
private fun Screen() {
    val state by Hub.state.collectAsStateWithLifecycle()
    val context = LocalContext.current
    var addingByAddress by remember { mutableStateOf(false) }
    val add = { pc: Pc ->
        Hub.add(pc)
        StreamService.start(context)
        Unit
    }
    val newPcs = state.found.filter { f -> state.pcs.none { it.isSame(Pc(f.id, f.name, f.ip)) } }

    Scaffold(topBar = { TopAppBar(title = { Text("Speedy Audio") }) }) { insets ->
        LazyColumn(
            modifier = Modifier.padding(insets).padding(horizontal = 16.dp),
            verticalArrangement = Arrangement.spacedBy(12.dp),
        ) {
            if (state.pcs.isNotEmpty()) {
                item {
                    Row(horizontalArrangement = Arrangement.spacedBy(12.dp)) {
                        Button(
                            onClick = { if (state.running) StreamService.stop(context) else StreamService.start(context) },
                            modifier = Modifier.weight(1f),
                        ) { Text(if (state.running) "Stop" else "Start") }
                        FilledTonalButton(
                            onClick = { Hub.setMuted(!state.muted) },
                            modifier = Modifier.weight(1f),
                        ) { Text(if (state.muted) "Unmute" else "Mute") }
                    }
                }
                item { ModePicker(state.mode) }
            }
            items(state.pcs) { pc -> PcCard(pc, state.running) }
            item {
                Text(
                    if (newPcs.isEmpty()) "Looking for more PCs on this network…" else "Found on this network",
                    style = MaterialTheme.typography.titleSmall,
                    modifier = Modifier.padding(top = 8.dp),
                )
            }
            items(newPcs) { found ->
                OutlinedCard(Modifier.fillMaxWidth()) {
                    Row(Modifier.padding(16.dp), verticalAlignment = Alignment.CenterVertically) {
                        Column(Modifier.weight(1f)) {
                            Text(found.name, style = MaterialTheme.typography.titleMedium)
                            Text(found.ip, style = MaterialTheme.typography.bodySmall)
                        }
                        Button(
                            onClick = { add(Pc(found.id, found.name, found.ip)) },
                            enabled = state.pcs.size < Hub.MAX_PCS,
                        ) { Text("Connect") }
                    }
                }
            }
            item {
                if (state.pcs.isEmpty() && newPcs.isEmpty()) {
                    Text(
                        "Start Speedy Audio on your PC and make sure both devices are on the same network.",
                        style = MaterialTheme.typography.bodyMedium,
                    )
                }
                TextButton(onClick = { addingByAddress = true }, enabled = state.pcs.size < Hub.MAX_PCS) { Text("Add by IP address") }
            }
        }
    }
    if (addingByAddress) {
        AddressDialog(onDismiss = { addingByAddress = false }) { ip ->
            addingByAddress = false
            add(Pc(0, ip, ip))
        }
    }
}

@OptIn(ExperimentalMaterial3Api::class)
@Composable
private fun ModePicker(selected: Mode) {
    Column {
        SingleChoiceSegmentedButtonRow(Modifier.fillMaxWidth()) {
            Mode.entries.forEachIndexed { i, mode ->
                SegmentedButton(
                    selected = mode == selected,
                    onClick = { Hub.setMode(mode) },
                    shape = SegmentedButtonDefaults.itemShape(i, Mode.entries.size),
                ) { Text(mode.label, maxLines = 1) }
            }
        }
        Text(selected.hint, style = MaterialTheme.typography.bodySmall, modifier = Modifier.padding(top = 4.dp))
    }
}

@Composable
private fun PcCard(pc: Pc, running: Boolean) {
    val status = when {
        !pc.enabled -> "Off"
        !running -> "Stopped"
        else -> when (pc.link) {
            Link.Offline -> "Looking for this PC…"
            Link.NeedsApproval -> "Click Yes on the PC to allow this phone"
            Link.Denied -> "Refused on the PC. Restart Speedy Audio there to be asked again."
            Link.PcFull -> "This PC already has the most phones it allows"
            Link.Streaming -> "Buffer ${pc.bufferMs} ms · ${pc.dropouts} dropouts · ${pc.recovered} packets recovered"
        }
    }
    Card(Modifier.fillMaxWidth()) {
        Column(Modifier.padding(start = 16.dp, end = 16.dp, top = 12.dp, bottom = 4.dp)) {
            Row(verticalAlignment = Alignment.CenterVertically) {
                Column(Modifier.weight(1f)) {
                    Text(pc.name, style = MaterialTheme.typography.titleMedium)
                    Text(status, style = MaterialTheme.typography.bodySmall)
                }
                Switch(checked = pc.enabled, onCheckedChange = { Hub.setEnabled(pc, it) })
            }
            Row(verticalAlignment = Alignment.CenterVertically) {
                Text("Volume", style = MaterialTheme.typography.bodySmall)
                Slider(
                    value = pc.volume,
                    onValueChange = { Hub.setVolume(pc, it) },
                    modifier = Modifier.weight(1f).padding(horizontal = 12.dp),
                )
                TextButton(onClick = { Hub.remove(pc) }) { Text("Remove") }
            }
        }
    }
}

@Composable
private fun AddressDialog(onDismiss: () -> Unit, onAdd: (String) -> Unit) {
    var text by remember { mutableStateOf("") }
    val parts = text.trim().split('.')
    val valid = parts.size == 4 && parts.all { p -> p.length in 1..3 && p.all(Char::isDigit) && p.toInt() in 0..255 }
    AlertDialog(
        onDismissRequest = onDismiss,
        title = { Text("PC's IP address") },
        text = {
            OutlinedTextField(
                value = text,
                onValueChange = { text = it },
                singleLine = true,
                placeholder = { Text("192.168.1.20") },
                supportingText = { Text("Shown in the menu of the PC app's tray icon") },
                keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Decimal),
            )
        },
        confirmButton = { TextButton(onClick = { onAdd(text.trim()) }, enabled = valid) { Text("Connect") } },
        dismissButton = { TextButton(onClick = onDismiss) { Text("Cancel") } },
    )
}
