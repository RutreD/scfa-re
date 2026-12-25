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
fun releaseOf(tool: String, kind: String = "scfa_tool"): String =
    repoRoot.resolve("cmake/settings/tools.cmake").useLines { lines ->
        lines.firstOrNull { it.startsWith("$kind($tool RELEASE ") }?.substringAfter(" RELEASE ")?.trim()
    } ?: throw GradleException("cmake/settings/tools.cmake has no row $tool")

fun git(vararg args: String): String =
    providers.exec {
        commandLine("git", *args)
        workingDir = repoRoot
    }.standardOutput.asText.get().trim()

// A value of the engine's build.
fun engineCache(name: String): String =
    scfaBuildDir.resolve("CMakeCache.txt").takeIf { it.isFile }
        ?.useLines { lines -> lines.firstOrNull { it.startsWith("$name:") } }?.substringAfter("=")
        ?: throw GradleException("$scfaBuildDir names no $name: build the engine first (scfa package)")

// The NDK that the engine was built with: AGP strips the libraries with its llvm-strip, and the app takes its libc++.
val engineNdk: File = File(engineCache("SCFA_ANDROID_NDK"))
val engineNdkRevision: String = engineNdk.resolve("source.properties").useLines { lines ->
    lines.first { it.startsWith("Pkg.Revision") }.substringAfter("=").trim()
}

// 37.2 is the second minor release of Android 17. An app targets the whole number alone.
val androidSdk: List<Int> = releaseOf("ANDROID sdk").split(".").map { it.toInt() }

android {
    namespace = "dev.draiget.scfare"
    compileSdk {
        version = release(androidSdk[0]) {
            minorApiLevel = androidSdk.getOrNull(1) ?: 0
        }
    }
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
        targetSdk = androidSdk[0]
        // Grows with every commit of a branch, so a newer build installs over an older one.
        versionCode = providers.gradleProperty("scfaVersionCode").orNull?.toInt()
            ?: git("rev-list", "--count", "HEAD").toInt()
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

    // Files, as the plugin takes no provider here. preBuild waits for the tasks below that fill them.
    sourceSets["main"].jniLibs.srcDir(layout.buildDirectory.dir("scfaNative").get().asFile)
    sourceSets["main"].assets.srcDir(layout.buildDirectory.dir("scfaAssets").get().asFile)
    if (scfaAppIdSuffix.isNotEmpty()) {
        sourceSets["release"].res.srcDir(layout.buildDirectory.dir("forkRes").get().asFile)
        sourceSets["debug"].res.srcDir(layout.buildDirectory.dir("forkRes").get().asFile)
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
    val script = repoRoot.resolve("cmake/ScfaMapJava.cmake")
    inputs.file(script)
    inputs.file(repoRoot.resolve("cmake/settings/tools.cmake")) // names the archives
    inputs.property("abi", scfaAbi)
    inputs.property("ndk", engineNdkRevision)
    outputs.dir(mapJava)
    commandLine(engineCache("CMAKE_COMMAND"), "-DABI=$scfaAbi", "-DFOLDER=${mapJava.get().asFile.invariantSeparatorsPath}",
        "-P", script)
}

dependencies {
    implementation("com.google.zxing:core:${releaseOf("zxing", "scfa_library")}")
    testImplementation("junit:junit:4.13.2")
}

val scfaNativeFiles = listOf("libscfa_client.so", "libdxcompiler.so", "libscfa_import.so")
val scfaEngineFiles = listOf("scfa", "scfa-lua.nx2", "scfa-ui.nx2")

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
    from(scfaBuildDir.resolve("scfa-ui.nx2")) // the interface's typeface and logo (cmake/ScfaUiArchive.cmake)
    doFirst { requireBuilt(scfaEngineFiles) }
}

val stageScfaLicences by tasks.registering(Sync::class) {
    description = "Copies the licences of the engine and its libraries (cmake/ScfaLicences.cmake) into the app's assets."
    into(layout.buildDirectory.dir("scfaAssets/licenses"))
    from(scfaBuildDir.resolve("licenses"))
    doFirst { requireBuilt(listOf("licenses")) }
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
    dependsOn(stageScfaNative, stageScfaAssets, stageScfaLicences, stageMapJava)
    if (scfaAppIdSuffix.isNotEmpty()) {
        dependsOn(stageForkShortcuts)
    }
}
