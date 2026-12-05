package local.timebox.app.ui

import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.darkColorScheme
import androidx.compose.material3.dynamicDarkColorScheme
import androidx.compose.runtime.Composable
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.LocalContext

// Dark by default: the clock is a night object. Dynamic colour (Android 12 and later, so every phone the app
// runs on) follows the wallpaper; the deep blue scheme below matches the launcher icon's navy and amber.

private val DeepBlue = darkColorScheme(
    primary = Color(0xFF9DB7FF),
    onPrimary = Color(0xFF0A1F5C),
    primaryContainer = Color(0xFF22367A),
    onPrimaryContainer = Color(0xFFDCE2FF),
    secondary = Color(0xFFFFB95C),
    onSecondary = Color(0xFF462A00),
    secondaryContainer = Color(0xFF5E3D00),
    onSecondaryContainer = Color(0xFFFFDDB6),
    tertiary = Color(0xFFFF8A6B),
    onTertiary = Color(0xFF5C1300),
    tertiaryContainer = Color(0xFF7F2B12),
    onTertiaryContainer = Color(0xFFFFDBD1),
    background = Color(0xFF0A1433),
    onBackground = Color(0xFFE2E2EC),
    surface = Color(0xFF0A1433),
    onSurface = Color(0xFFE2E2EC),
    surfaceVariant = Color(0xFF2B3550),
    onSurfaceVariant = Color(0xFFC3C6D6),
    surfaceContainerLowest = Color(0xFF060E26),
    surfaceContainerLow = Color(0xFF101B3D),
    surfaceContainer = Color(0xFF142046),
    surfaceContainerHigh = Color(0xFF1B2850),
    surfaceContainerHighest = Color(0xFF23315C),
    outline = Color(0xFF8D90A0),
    outlineVariant = Color(0xFF43475A),
)

/** Status colours that keep their meaning under any scheme. */
object StatusColours {
    val ok = Color(0xFF5BD47A)
    val busy = Color(0xFFFFB300)
    val off = Color(0xFFFF6B5E)
}

@Composable
fun TimeboxTheme(dynamic: Boolean = true, content: @Composable () -> Unit) {
    val scheme = if (dynamic) dynamicDarkColorScheme(LocalContext.current) else DeepBlue
    MaterialTheme(colorScheme = scheme, content = content)
}
