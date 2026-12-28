plugins {
    id("com.android.application")
    id("org.jetbrains.kotlin.android")
    id("org.jetbrains.kotlin.plugin.compose")
}

val termux = file(System.getenv("WARP_TERMUX_DIR") ?: "../../.upstream/termux")
val tawc = file(System.getenv("WARP_TAWC_DIR") ?: "../../.upstream/tawc")
val revisions = rootProject.file("../upstream/revisions.env").readLines().associate { line ->
    line.substringBefore('=') to line.substringAfter('=')
}
val perfTest = providers.gradleProperty("warpPerfTest").orNull == "true"
val vkGpuTest = providers.gradleProperty("warpVkGpuTest").orNull == "true"
val waylandGpuTest = providers.gradleProperty("warpWaylandGpuTest").orNull == "true"
val waylandTest = providers.gradleProperty("warpWaylandTest").orNull == "true"
val gpu5Test = providers.gradleProperty("warpGpu5Test").orNull == "true"
val gpuTest = providers.gradleProperty("warpGpuTest").orNull == "true"
val isolatedTest = providers.gradleProperty("warpIsolatedTest").orNull == "true"
val debian = revisions.getValue("DEBIAN_REV")
val debianUrl = "https://raw.githubusercontent.com/debuerreotype/docker-debian-artifacts/$debian/trixie/slim/oci/blobs/rootfs.tar.gz"

android {
    namespace = "dev.warpterminal.mobile"
    compileSdk = 36
    buildToolsVersion = "36.0.0"
    ndkVersion = "27.2.12479018"

    defaultConfig {
        applicationId = "dev.warpterminal.mobile"
        manifestPlaceholders["appLabel"] = "@string/app_name"
        minSdk = 29
        targetSdk = 36
        versionCode = 53
        versionName = "2.0.10"
        ndk.abiFilters.add("arm64-v8a")
        buildConfigField("String", "DEBIAN_URL", "\"$debianUrl\"")
        buildConfigField("String", "DEBIAN_SHA256", "\"${revisions.getValue("DEBIAN_SHA256")}\"")
        buildConfigField("long", "DEBIAN_BYTES", "${revisions.getValue("DEBIAN_BYTES")}L")
        revisions.filterKeys { it.startsWith("WINLATOR_") || it.startsWith("WINE4OFFICE_") || it.startsWith("WINE_RUNNER_") }.forEach { (key, value) ->
            buildConfigField("String", key, "\"$value\"")
        }
        testInstrumentationRunner = "androidx.test.runner.AndroidJUnitRunner"
    }

    buildTypes.named("release") {
        isMinifyEnabled = true
        isShrinkResources = true
        proguardFiles(getDefaultProguardFile("proguard-android-optimize.txt"), "proguard-rules.pro")
    }

    buildTypes.named("debug") {
        applicationIdSuffix = ".beta"
        manifestPlaceholders["appLabel"] = "@string/app_name_beta"
        if (perfTest) {
            applicationIdSuffix = ".beta.perfqa"
            manifestPlaceholders["appLabel"] = "@string/app_name_preview"
        } else if (vkGpuTest) {
            applicationIdSuffix = ".beta.vkqa"
            manifestPlaceholders["appLabel"] = "@string/app_name_vk_gpu_test"
        } else if (waylandGpuTest) {
            applicationIdSuffix = ".beta.wgpu"
            manifestPlaceholders["appLabel"] = "@string/app_name_wayland_gpu_test"
        } else if (waylandTest) {
            applicationIdSuffix = ".beta.wayqa"
            manifestPlaceholders["appLabel"] = "@string/app_name_wayland_test"
        } else if (gpu5Test) {
            applicationIdSuffix = ".beta.gpu5"
            manifestPlaceholders["appLabel"] = "@string/app_name_gpu5_test"
        } else if (gpuTest) {
            applicationIdSuffix = ".beta.gpuqa"
            manifestPlaceholders["appLabel"] = "@string/app_name_gpu_test"
        } else if (isolatedTest) {
            applicationIdSuffix = ".beta.preview"
            manifestPlaceholders["appLabel"] = "@string/app_name_preview"
        }
    }

    sourceSets.named("main") {
        java.srcDir(termux.resolve("terminal-emulator/src/main/java"))
        java.srcDir(layout.buildDirectory.dir("generated/terminal-renderer"))
        java.srcDir(layout.buildDirectory.dir("generated/tawc-input"))
        System.getenv("WARP_ANDROID_ASSETS")?.let { assets.srcDir(it) }
        System.getenv("WARP_ANDROID_LIBS")?.let { jniLibs.srcDir(it) }
    }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }
    kotlinOptions.jvmTarget = "17"
    buildFeatures {
        compose = true
        buildConfig = true
    }
    androidResources.noCompress += listOf("imgz", "tzst")
    packaging {
        jniLibs.useLegacyPackaging = true
        listOf("tawcroot", "uml", "uml16k", "stub", "stub16k", "umnetx", "umlconsole", "virgl", "vulkan_freedreno", "waypipe").forEach {
            jniLibs.keepDebugSymbols.add("**/lib$it.so")
        }
    }
}

val stageTerminalRenderer by tasks.registering(Copy::class) {
    from(termux.resolve("terminal-view/src/main/java")) { include("**/TerminalRenderer.java") }
    into(layout.buildDirectory.dir("generated/terminal-renderer"))
}
val stageTawcInput by tasks.registering(Copy::class) {
    from(tawc.resolve("app/src/main/java")) {
        include("**/compositor/TawcInputConnection.kt", "**/compositor/ImeOutput.kt")
    }
    into(layout.buildDirectory.dir("generated/tawc-input"))
}
tasks.named("preBuild") { dependsOn(stageTerminalRenderer, stageTawcInput) }

dependencies {
    implementation(platform("androidx.compose:compose-bom:2025.05.01"))
    implementation("androidx.activity:activity-compose:1.10.1")
    implementation("androidx.compose.foundation:foundation")
    implementation("androidx.compose.material3:material3")
    implementation("androidx.compose.material:material-icons-core:1.7.8")
    implementation("androidx.lifecycle:lifecycle-runtime-compose:2.9.0")
    implementation("androidx.profileinstaller:profileinstaller:1.4.0")
    implementation("androidx.core:core-ktx:1.16.0")
    implementation("org.apache.commons:commons-compress:1.27.1")
    implementation("org.tukaani:xz:1.10")
    implementation("com.github.luben:zstd-jni:1.5.7-4@aar")
    testImplementation("junit:junit:4.13.2")
    androidTestImplementation("androidx.test:runner:1.6.2")
    androidTestImplementation("androidx.test.ext:junit:1.2.1")
}
