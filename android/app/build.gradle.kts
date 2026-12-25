// The game client's app. The engine isn't built here: the Android build of the engine
// (cmake/toolchains/android-*.cmake, SCFA_POSIX_CLIENT) makes libscfa_client.so, libdxcompiler.so,
// the scfa folder, scfa-lua.nx2 and scfa-ui.nx2 in one build folder (gradle.properties scfaBuildDir), and this
// packages them: the libraries as the app's native libraries, the rest as assets, which the app
// copies next to the program path it names (GameFiles.java). SDL's Java half comes from the SDL
// release the engine links (dependencies/SDL3).

plugins {
    id("com.android.application")
}

val repoRoot: File = rootDir.parentFile
val scfaAbi: String = providers.gradleProperty("scfaAbi").get()
val scfaBuildDir: File = repoRoot.resolve(providers.gradleProperty("scfaBuildDir").get())
val scfaAppIdSuffix: String = providers.gradleProperty("scfaAppIdSuffix").orNull.orEmpty()

// The RELEASE of a row of cmake/settings/tools.cmake, which has every version of the project.
fun releaseOf(tool: String): String =
    repoRoot.resolve("cmake/settings/tools.cmake").useLines { lines ->
        lines.firstOrNull { it.startsWith("scfa_tool($tool RELEASE ") }?.substringAfter(" RELEASE ")?.trim()
    } ?: throw GradleException("cmake/settings/tools.cmake has no row $tool")

fun git(vararg args: String): String =
    providers.exec {
        commandLine("git", *args)
        workingDir = repoRoot
    }.standardOutput.asText.get().trim()

// The NDK that the engine was built with: AGP strips the libraries with its llvm-strip, and the app takes its libc++.
val engineNdk: File = File(
    scfaBuildDir.resolve("CMakeCache.txt").takeIf { it.isFile }
        ?.useLines { lines -> lines.firstOrNull { it.startsWith("SCFA_ANDROID_NDK:") } }?.substringAfter("=")
        ?: throw GradleException("$scfaBuildDir names no NDK: build the engine first (scfa package)")
)
val engineNdkRevision: String = engineNdk.resolve("source.properties").useLines { lines ->
    lines.first { it.startsWith("Pkg.Revision") }.substringAfter("=").trim()
}

android {
    namespace = "dev.draiget.scfare"
    compileSdk = releaseOf("ANDROID sdk").toInt()
    ndkVersion = engineNdkRevision
    ndkPath = engineNdk.path

    defaultConfig {
        applicationId = "dev.draiget.scfare"
        if (scfaAppIdSuffix.isNotEmpty()) {
            applicationIdSuffix = scfaAppIdSuffix
        }
        manifestPlaceholders["appLabel"] =
            providers.gradleProperty("scfaAppLabel").orNull?.takeIf { it.isNotEmpty() } ?: "@string/app_name"
        // The libraries are built for an older API level (ANDROID oldest-bionic), which runs there.
        minSdk = releaseOf("ANDROID oldest-android").toInt()
        targetSdk = releaseOf("ANDROID sdk").toInt()
        // Grows with every commit of a branch, so a newer build installs over an older one.
        versionCode = git("rev-list", "--count", "HEAD").toInt()
        // The release's tag (-PscfaVersion=<tag>), else the commit.
        versionName = providers.gradleProperty("scfaVersion").orNull ?: git("rev-parse", "--short=9", "HEAD")
        ndk {
            abiFilters += scfaAbi
        }
    }

    // SCFA_ANDROID_KEYSTORE names the key a release is signed with; without it, the debug key of this computer
    // (~/.android/debug.keystore, made by the build where there is none), which an installed app of another key
    // can't be updated with.
    val releaseKeystore: String? = System.getenv("SCFA_ANDROID_KEYSTORE")?.takeIf { it.isNotEmpty() }
    signingConfigs {
        if (releaseKeystore != null) {
            create("scfa") {
                storeFile = file(releaseKeystore)
                storePassword = System.getenv("SCFA_ANDROID_KEYSTORE_PASSWORD")
                keyAlias = System.getenv("SCFA_ANDROID_KEY_ALIAS")
                keyPassword = System.getenv("SCFA_ANDROID_KEY_PASSWORD")
            }
        }
    }

    buildTypes {
        release {
            isMinifyEnabled = false
            signingConfig = signingConfigs.getByName(if (releaseKeystore != null) "scfa" else "debug")
        }
    }

    compileOptions {
        sourceCompatibility = JavaVersion.toVersion(releaseOf("ALL java"))
        targetCompatibility = JavaVersion.toVersion(releaseOf("ALL java"))
    }

    sourceSets["main"].jniLibs.srcDir(layout.buildDirectory.dir("scfaNative"))
    sourceSets["main"].assets.srcDir(layout.buildDirectory.dir("scfaAssets"))
    if (scfaAppIdSuffix.isNotEmpty()) {
        sourceSets["release"].res.srcDir(layout.buildDirectory.dir("forkRes"))
        sourceSets["debug"].res.srcDir(layout.buildDirectory.dir("forkRes"))
    }
    // SDLActivity checks at its start that its Java half is the native half's release.
    sourceSets["main"].java.srcDir(repoRoot.resolve("dependencies/SDL3/android-project/app/src/main/java"))
    // The map generator starts the JVM launcher installed by Android, from nativeLibraryDir.
    packaging.jniLibs.useLegacyPackaging = true
}

// Keep the runtime out of engine/ so only a player who needs a generated map unpacks it.
val mapJava = layout.buildDirectory.dir("mapJava/$scfaAbi")
val ndk = androidComponents.sdkComponents.ndkDirectory
val prepareMapJava by tasks.registering(Exec::class) {
    val script = rootDir.resolve("map_java.py")
    inputs.file(script)
    inputs.file(repoRoot.resolve("cmake/settings/tools.cmake")) // names the archives
    inputs.property("abi", scfaAbi)
    inputs.property("ndk", engineNdkRevision)
    outputs.dir(mapJava)
    commandLine(if (File.separator == "\\") "python" else "python3", script, scfaAbi, mapJava.get().asFile)
}

dependencies {
    testImplementation("junit:junit:4.13.2")
}

val scfaNativeFiles = listOf("libscfa_client.so", "libdxcompiler.so", "libscfa_import.so")
val scfaEngineFiles = listOf("scfa", "scfa-lua.nx2")

fun requireBuilt(files: List<String>) {
    for (name in files) {
        if (!scfaBuildDir.resolve(name).exists()) {
            throw GradleException(
                "$scfaBuildDir/$name is missing: build the engine first (cmake --preset android-arm64-release " +
                    "-DSCFA_POSIX_CLIENT=ON, cmake --build --preset android-arm64-release --target scfa_client)")
        }
    }
    if (!repoRoot.resolve("dependencies/SDL3/android-project").isDirectory) {
        throw GradleException("dependencies/SDL3 is missing: the engine's configure downloads it")
    }
}

val stageScfaNative by tasks.registering(Sync::class) {
    description = "Copies the engine's Android libraries into the app's native libraries."
    into(layout.buildDirectory.dir("scfaNative/$scfaAbi"))
    from(scfaNativeFiles.map { scfaBuildDir.resolve(it) })
    dependsOn(prepareMapJava)
    from(mapJava.map { it.file("libscfa_java.so") })
    val triple = if (scfaAbi == "arm64-v8a") "aarch64-linux-android" else "x86_64-linux-android"
    from(ndk.map { it.dir("toolchains/llvm/prebuilt") }) {
        include("*/sysroot/usr/lib/$triple/libc++_shared.so")
        eachFile { path = name }
        includeEmptyDirs = false
    }
    doFirst { requireBuilt(scfaNativeFiles) }
}

val stageScfaAssets by tasks.registering(Sync::class) {
    description = "Copies the engine's own data (the scfa folder, scfa-lua.nx2, scfa-ui.nx2) into the app's assets."
    into(layout.buildDirectory.dir("scfaAssets/engine"))
    from(scfaBuildDir.resolve("scfa")) { into("scfa") }
    from(scfaBuildDir.resolve("scfa-lua.nx2"))
    // The remastered interface's textures and the launcher's Exo 2 faces (cmake/ScfaUiTextures.cmake), which the app
    // draws its interface with; the engine's build makes the archive when it can, and without it the app still runs.
    from(scfaBuildDir) { include("scfa-ui.nx2") }
    doFirst { requireBuilt(scfaEngineFiles) }
}

val stageMapJava by tasks.registering(Sync::class) {
    dependsOn(prepareMapJava)
    from(mapJava.map { it.dir("runtime") })
    from(ndk.map { it.file("NOTICE") }) { into("legal/android-ndk") }
    into(layout.buildDirectory.dir("scfaAssets/map-java"))
}

val stageForkShortcuts by tasks.registering {
    val src = file("src/main/res/xml/shortcuts.xml")
    val dst = layout.buildDirectory.file("forkRes/xml/shortcuts.xml")
    inputs.file(src)
    inputs.property("suffix", scfaAppIdSuffix)
    outputs.file(dst)
    doLast {
        val out = dst.get().asFile
        out.parentFile.mkdirs()
        out.writeText(
            src.readText().replace(
                "android:targetPackage=\"dev.draiget.scfare\"",
                "android:targetPackage=\"dev.draiget.scfare$scfaAppIdSuffix\""
            )
        )
    }
}

tasks.named("preBuild") {
    dependsOn(stageScfaNative, stageScfaAssets, stageMapJava)
    if (scfaAppIdSuffix.isNotEmpty()) {
        dependsOn(stageForkShortcuts)
    }
}
