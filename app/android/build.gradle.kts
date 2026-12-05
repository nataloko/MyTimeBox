plugins {
    // AGP 9 has built in Kotlin support, so no separate Kotlin Android plugin is applied.
    id("com.android.application") version "9.5.1" apply false
    // Pins the Kotlin version AGP's built in Kotlin uses; the Compose compiler plugin must match it.
    id("org.jetbrains.kotlin.android") version "2.3.21" apply false
    id("org.jetbrains.kotlin.plugin.compose") version "2.3.21" apply false
}
