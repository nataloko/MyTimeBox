package local.timebox.app.ui

import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.SolidColor
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.StrokeJoin
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.graphics.vector.PathBuilder
import androidx.compose.ui.graphics.vector.path
import androidx.compose.ui.unit.dp

// The few icons the core icon set lacks, drawn on a 24 x 24 grid (the icon tint colours them).

private fun icon(name: String, block: ImageVector.Builder.() -> Unit): ImageVector =
    ImageVector.Builder(name, 24.dp, 24.dp, 24f, 24f).apply(block).build()

private fun ImageVector.Builder.stroked(pathBuilder: PathBuilder.() -> Unit) =
    path(stroke = SolidColor(Color.Black), strokeLineWidth = 2f, strokeLineCap = StrokeCap.Round,
        strokeLineJoin = StrokeJoin.Round, pathBuilder = pathBuilder)

private fun ImageVector.Builder.filled(pathBuilder: PathBuilder.() -> Unit) =
    path(fill = SolidColor(Color.Black), pathBuilder = pathBuilder)

private fun PathBuilder.square(x: Float, y: Float, s: Float) {
    moveTo(x, y); lineTo(x + s, y); lineTo(x + s, y + s); lineTo(x, y + s); close()
}

object TbIcons {
    /** An alarm clock: a round face with two hands and two bells. */
    val Alarm: ImageVector = icon("Alarm") {
        stroked {
            moveTo(19f, 13f)
            arcTo(7f, 7f, 0f, true, true, 5f, 13f)
            arcTo(7f, 7f, 0f, true, true, 19f, 13f)
            close()
            moveTo(12f, 9f); lineTo(12f, 13f); lineTo(14.5f, 15f)
            moveTo(3f, 6f); lineTo(6f, 3f)
            moveTo(18f, 3f); lineTo(21f, 6f)
        }
    }

    /** The unit's display: a 4 x 4 grid of LEDs. */
    val Display: ImageVector = icon("Display") {
        filled {
            for (r in 0..3) for (c in 0..3) square(2.5f + c * 5f, 2.5f + r * 5f, 4f)
        }
    }

    /** A unit: a box with a small LED screen. */
    val Unit: ImageVector = icon("Unit") {
        stroked {
            moveTo(5f, 4f); lineTo(19f, 4f)
            arcTo(2f, 2f, 0f, false, true, 21f, 6f); lineTo(21f, 18f)
            arcTo(2f, 2f, 0f, false, true, 19f, 20f); lineTo(5f, 20f)
            arcTo(2f, 2f, 0f, false, true, 3f, 18f); lineTo(3f, 6f)
            arcTo(2f, 2f, 0f, false, true, 5f, 4f); close()
        }
        filled {
            for (r in 0..2) for (c in 0..2) square(7f + c * 3.6f, 7f + r * 3.6f, 2.6f)
        }
    }

    /** Previous and next (animation). */
    val Previous: ImageVector = icon("Previous") {
        stroked { moveTo(15f, 6f); lineTo(9f, 12f); lineTo(15f, 18f) }
    }
    val Next: ImageVector = icon("Next") {
        stroked { moveTo(9f, 6f); lineTo(15f, 12f); lineTo(9f, 18f) }
    }

    /** Minus and plus (the volume's fine steps). */
    val Minus: ImageVector = icon("Minus") { stroked { moveTo(6f, 12f); lineTo(18f, 12f) } }
    val Plus: ImageVector = icon("Plus") {
        stroked { moveTo(6f, 12f); lineTo(18f, 12f); moveTo(12f, 6f); lineTo(12f, 18f) }
    }

    /** Stop: a square. */
    val Stop: ImageVector = icon("Stop") { filled { square(6f, 6f, 12f) } }

    /** Snooze: "z z". */
    val Snooze: ImageVector = icon("Snooze") {
        stroked {
            moveTo(4f, 9f); lineTo(10f, 9f); lineTo(4f, 15f); lineTo(10f, 15f)
            moveTo(14f, 5f); lineTo(20f, 5f); lineTo(14f, 11f); lineTo(20f, 11f)
        }
    }

    /** Sync (two arrows round a circle). */
    val Sync: ImageVector = icon("Sync") {
        stroked {
            moveTo(19f, 12f)
            arcTo(7f, 7f, 0f, false, true, 6.5f, 16.5f)
            moveTo(5f, 12f)
            arcTo(7f, 7f, 0f, false, true, 17.5f, 7.5f)
            moveTo(17.5f, 3.5f); lineTo(17.5f, 7.5f); lineTo(13.5f, 7.5f)
            moveTo(6.5f, 20.5f); lineTo(6.5f, 16.5f); lineTo(10.5f, 16.5f)
        }
    }
}
