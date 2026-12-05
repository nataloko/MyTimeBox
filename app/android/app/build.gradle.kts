import java.io.File

plugins {
    id("com.android.application")
    id("org.jetbrains.kotlin.plugin.compose")
}

// The version from git, counted as the firmware's build number: the commits since the tag
// platform-v1. platform-v1-274-g1234abc gives versionName "1.274 (1234abc)" and versionCode
// 10274; uncommitted changes add ", modified". Without git: 0.2, as before.
val gitDescribe: String = providers.exec {
    commandLine("git", "describe", "--long", "--dirty", "--match", "platform-v*")
    isIgnoreExitValue = true
}.standardOutput.asText.get().trim()
// A public snapshot (tools/public/export.py in the private repo) has no platform-v tag: its VERSION file at
// the repository's top names the build it was made from; uncommitted changes still count as modified.
val versionFile = rootProject.projectDir.resolve("../../VERSION")
val describe: String = if (gitDescribe.startsWith("platform-v") || !versionFile.isFile) gitDescribe else {
    val dirty = providers.exec {
        commandLine("git", "describe", "--always", "--dirty")
        isIgnoreExitValue = true
    }.standardOutput.asText.get().trim().endsWith("-dirty")
    versionFile.readText().trim().lines().first() + if (dirty) "-dirty" else ""
}
val gitVersion = Regex("""^platform-v(\d+)-(\d+)-g([0-9a-f]+)(-dirty)?$""").find(describe)?.groupValues

// Release signing from the environment only, so no key or password is ever in the repository:
// MYTIMEBOX_KEYSTORE (path), MYTIMEBOX_KEYSTORE_PASSWORD, MYTIMEBOX_KEY_ALIAS, MYTIMEBOX_KEY_PASSWORD.
// Without them assembleRelease gives an unsigned APK.
val releaseKeystore: String? = System.getenv("MYTIMEBOX_KEYSTORE")?.takeIf { it.isNotBlank() }

// plan 25: the firmware image the app can install, copied from the repo's build output into generated
// assets as firmware/timebox.bin. Without that file the build still works and the app has no bundled image.
abstract class CopyFirmware : DefaultTask() {
    @get:InputFile
    @get:Optional
    @get:PathSensitive(PathSensitivity.NONE)
    abstract val image: RegularFileProperty

    @get:OutputDirectory
    abstract val outDir: DirectoryProperty

    @TaskAction
    fun copy() {
        val dir = outDir.get().asFile
        dir.deleteRecursively()
        val src = image.orNull?.asFile ?: return
        val dst = File(dir, "firmware/timebox.bin")
        dst.parentFile.mkdirs()
        src.copyTo(dst, overwrite = true)
    }
}

// plan 20 M8.3: our own controller's build (firmware/build.sh with neither CTRL nor BT set); until plan 20 M8.4
// build.sh passed -PfwImage=timebox.bin for BT=1, an app that installed the stock controller's build (BBLib2)
val firmwareImage = rootProject.layout.projectDirectory
    .file("../../firmware/build/" + providers.gradleProperty("fwImage").getOrElse("timebox-ownhost.bin")).asFile

android {
    namespace = "local.timebox.app"
    compileSdk = 37

    defaultConfig {
        applicationId = "local.timebox.app"
        minSdk = 31
        targetSdk = 37
        versionCode = gitVersion?.let { it[1].toInt() * 10000 + it[2].toInt() } ?: 2
        versionName = gitVersion?.let { "${it[1]}.${it[2]} (${it[3]}${if (it[4].isEmpty()) "" else ", modified"})" } ?: "0.2"
    }

    buildFeatures {
        compose = true
        buildConfig = true
    }

    signingConfigs {
        if (releaseKeystore != null) {
            create("release") {
                storeFile = file(releaseKeystore)
                storePassword = System.getenv("MYTIMEBOX_KEYSTORE_PASSWORD")
                keyAlias = System.getenv("MYTIMEBOX_KEY_ALIAS")
                keyPassword = System.getenv("MYTIMEBOX_KEY_PASSWORD")
            }
        }
    }

    buildTypes {
        release {
            isMinifyEnabled = false
            if (releaseKeystore != null) signingConfig = signingConfigs.getByName("release")
        }
    }
}

androidComponents {
    onVariants { variant ->
        val copy = tasks.register<CopyFirmware>("copyFirmware${variant.name.replaceFirstChar { it.uppercase() }}") {
            image.set(layout.file(provider { firmwareImage.takeIf { it.isFile } }))
            outDir.set(layout.buildDirectory.dir("generated/firmware/${variant.name}"))
        }
        variant.sources.assets?.addGeneratedSourceDirectory(copy, CopyFirmware::outDir)
    }
}

dependencies {
    val composeBom = platform("androidx.compose:compose-bom:2026.09.00")
    implementation(composeBom)
    implementation("androidx.compose.material3:material3")
    implementation("androidx.compose.material:material-icons-core")
    implementation("androidx.compose.ui:ui")
    implementation("androidx.compose.ui:ui-tooling-preview")
    implementation("androidx.activity:activity-compose:1.13.0")
    implementation("androidx.lifecycle:lifecycle-viewmodel-compose:2.11.0")
    implementation("androidx.lifecycle:lifecycle-runtime-compose:2.11.0")
    testImplementation("junit:junit:4.13.2")
}
