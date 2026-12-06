package com.mitahoe.vm.ui

import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Card
import androidx.compose.material3.CardDefaults
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.material3.darkColorScheme
import androidx.compose.runtime.Composable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp

val Blue = Color(0xFF2E6BFF)
val BlueDeep = Color(0xFF0A2A6B)
val Ink = Color(0xFF05070D)
val Panel = Color(0xFF0E1424)
val PanelHigh = Color(0xFF16203A)
val Snow = Color(0xFFF4F7FF)
val Muted = Color(0xFF9AA6C2)
val Good = Color(0xFF3DDC97)
val Warn = Color(0xFFFFB547)
val Bad = Color(0xFFFF5C7A)

private val scheme = darkColorScheme(
    primary = Blue, onPrimary = Snow, primaryContainer = BlueDeep, onPrimaryContainer = Snow,
    secondary = Color(0xFF7FA6FF), background = Ink, onBackground = Snow, surface = Panel, onSurface = Snow,
    surfaceVariant = PanelHigh, onSurfaceVariant = Muted, outline = Color(0xFF2A3657), error = Bad,
)

@Composable
fun MiTahoeTheme(content: @Composable () -> Unit) = MaterialTheme(colorScheme = scheme, content = content)

@Composable
fun SectionCard(title: String, modifier: Modifier = Modifier, content: @Composable ColumnScope.() -> Unit) {
    Card(
        modifier = modifier.fillMaxWidth().padding(vertical = 6.dp),
        shape = RoundedCornerShape(18.dp),
        colors = CardDefaults.cardColors(containerColor = Panel),
    ) {
        Column(Modifier.padding(18.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
            Text(title, style = MaterialTheme.typography.titleMedium, fontWeight = FontWeight.SemiBold, color = Snow)
            content()
        }
    }
}

@Composable
fun KeyValue(key: String, value: String, valueColor: Color = Snow) {
    Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.Top) {
        Text(key, color = Muted, modifier = Modifier.width(220.dp), fontSize = 14.sp)
        Text(value, color = valueColor, fontSize = 14.sp)
    }
}

@Composable
fun StatusPill(text: String, color: Color) {
    Text(
        text, color = Ink, fontSize = 12.sp, fontWeight = FontWeight.Bold,
        modifier = Modifier.background(color, RoundedCornerShape(50)).padding(horizontal = 10.dp, vertical = 3.dp),
    )
}

@Composable
fun Mono(text: String, modifier: Modifier = Modifier) {
    Text(text, fontFamily = FontFamily.Monospace, fontSize = 12.sp, color = Snow, modifier = modifier)
}

@Composable
fun Gap(h: Int = 8) = Spacer(Modifier.padding(top = h.dp))

fun bytesText(b: Long): String = when {
    b >= 1L shl 30 -> "%.1f GB".format(b / (1L shl 30).toDouble())
    b >= 1L shl 20 -> "%.1f MB".format(b / (1L shl 20).toDouble())
    b >= 1L shl 10 -> "%.0f KB".format(b / 1024.0)
    else -> "$b B"
}
