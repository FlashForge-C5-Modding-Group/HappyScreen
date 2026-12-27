import java.io.ByteArrayOutputStream

plugins {
    id("com.android.application")
}

// The happyscreen checkout this Android project lives in.
val happyRoot: File = rootDir.parentFile

fun git(vararg args: String): String? = try {
    val out = ByteArrayOutputStream()
    val proc = ProcessBuilder("git", *args)
        .directory(happyRoot)
        .redirectErrorStream(true)
        .start()
    proc.inputStream.copyTo(out)
    if (proc.waitFor() == 0) out.toString().trim().ifEmpty { null } else null
} catch (e: Exception) {
    null
}

// Same values build.sh hands the Makefile; CI can set them explicitly.
val happyVersion: String = System.getenv("GUPPYSCREEN_VERSION") ?: git("rev-parse", "HEAD") ?: "unknown"
val happyBranch: String = System.getenv("GUPPYSCREEN_BRANCH") ?: git("rev-parse", "--abbrev-ref", "HEAD") ?: "unknown"
val happyVersionCode: Int = git("rev-list", "--count", "HEAD")?.toIntOrNull() ?: 1

// The bundled happyscreen.cfg is the printer one with its [commands]
// emptied: they are shell commands for the printer host, and the app's tools
// (Settings > Tools) go through Moonraker instead.
val generatedAssets = layout.buildDirectory.dir("generated/happyAssets")
val androidConfig by tasks.registering {
    val src = happyRoot.resolve("happyscreen.cfg")
    // the font LVGL's built-in fonts are generated from, for the app's dialogs
    val font = happyRoot.resolve("lvgl/scripts/generators/built_in_font/Montserrat-Medium.ttf")
    inputs.file(src)
    inputs.file(font)
    val languages = happyRoot.resolve("languages")
    inputs.dir(languages)
    outputs.dir(generatedAssets)
    doLast {
        var inCommands = false
        val lines = src.readLines().map { line ->
            val t = line.trim()
            if (t.startsWith("[")) inCommands = t == "[commands]"
            if (inCommands && !t.startsWith("[") && !t.startsWith("#") && t.contains(":")) {
                line.substringBefore(":").trim() + ":"
            } else {
                line
            }
        }
        val out = generatedAssets.get().asFile
        out.mkdirs()
        out.resolve("happyscreen.cfg").writeText(lines.joinToString("\n") + "\n")
        // the .bin fonts are for printers: the app draws with the phone's
        out.resolve("languages").mkdirs()
        languages.listFiles { f -> f.extension == "json" }!!.forEach {
            it.copyTo(out.resolve("languages").resolve(it.name), overwrite = true)
        }
        font.copyTo(out.resolve("Montserrat-Medium.ttf"), overwrite = true)
    }
}

android {
    namespace = "io.github.opencreatorcfw.happyscreen"
    compileSdk = 35
    ndkVersion = "27.2.12479018"

    defaultConfig {
        applicationId = "io.github.opencreatorcfw.happyscreen"
        // java.util.function and Map.getOrDefault need API 24
        minSdk = 24
        targetSdk = 35
        versionCode = happyVersionCode
        versionName = happyVersion.take(12)

        externalNativeBuild {
            cmake {
                arguments += listOf(
                    "-DHAPPY_ROOT=${happyRoot.absolutePath}",
                    "-DGUPPYSCREEN_VERSION=$happyVersion",
                    "-DGUPPYSCREEN_BRANCH=$happyBranch",
                    "-DANDROID_STL=c++_static",
                )
            }
        }
        ndk {
            // ./gradlew -PhappyAbis=arm64-v8a for a quicker single-ABI build
            val abis = (project.findProperty("happyAbis") as String?)
                ?: "arm64-v8a,armeabi-v7a,x86_64"
            abiFilters += abis.split(",").map { it.trim() }.filter { it.isNotEmpty() }
        }
    }

    // Release signing comes from the environment (CI secrets). Without a
    // keystore the release APK is signed with the debug key so it still
    // installs.
    val keystore = System.getenv("KEYSTORE")
    signingConfigs {
        if (keystore != null) {
            create("release") {
                storeFile = file(keystore)
                storePassword = System.getenv("KEYSTORE_PASSWORD")
                keyAlias = System.getenv("KEY_ALIAS")
                keyPassword = System.getenv("KEY_PASSWORD")
            }
        }
    }

    buildTypes {
        getByName("release") {
            signingConfig = if (keystore != null) signingConfigs.getByName("release")
                            else signingConfigs.getByName("debug")
            isMinifyEnabled = false
        }
    }

    buildFeatures {
        // BuildConfig.VERSION_NAME: the updater compares it with release tags
        buildConfig = true
    }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_11
        targetCompatibility = JavaVersion.VERSION_11
    }

    externalNativeBuild {
        cmake {
            path = file("src/main/cpp/CMakeLists.txt")
            version = "3.22.1"
        }
    }

    sourceSets {
        getByName("main") {
            assets.srcDir(generatedAssets)
        }
    }

    packaging {
        jniLibs {
            useLegacyPackaging = false
        }
    }
}

tasks.named("preBuild") { dependsOn(androidConfig) }
