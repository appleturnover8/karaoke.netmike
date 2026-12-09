// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 appleturnover8
import org.jetbrains.kotlin.gradle.dsl.JvmTarget

plugins {
    alias(libs.plugins.kotlin.multiplatform)
    alias(libs.plugins.compose.multiplatform)
    alias(libs.plugins.compose.compiler)
    alias(libs.plugins.android.kotlin.multiplatform.library)
}

kotlin {
    compilerOptions {
        // NetMikeNative is an expect object
        freeCompilerArgs.add("-Xexpect-actual-classes")
    }

    android {
        namespace = "io.github.appleturnover8.netmike"
        compileSdk = 37
        minSdk = 26
        compilerOptions {
            jvmTarget.set(JvmTarget.JVM_17)
        }
    }

    jvm("desktop")

    sourceSets {
        commonMain.dependencies {
            implementation(libs.compose.runtime)
            implementation(libs.compose.foundation)
            implementation(libs.compose.material3)
            implementation(libs.compose.ui)
            implementation(libs.kotlinx.coroutines.core)
        }
        androidMain.dependencies {
            implementation(libs.kotlinx.coroutines.android)
            implementation(libs.androidx.activity.compose)
            implementation(libs.androidx.core)
            implementation(libs.androidx.camera.camera2)
            implementation(libs.androidx.camera.lifecycle)
            implementation(libs.androidx.camera.view)
            implementation(libs.zxing.core)
        }
        getByName("desktopMain") {
            dependencies {
                implementation(compose.desktop.currentOs)
                implementation(libs.kotlinx.coroutines.swing)
            }
            // The window's icon, art/netmike-icon.svg, straight from the one copy of it
            resources.srcDir(rootProject.layout.projectDirectory.dir("art"))
        }
    }
}

// The desktop app's native library (../native), built with the system CMake. Android builds the same CMake
// project through androidApp's externalNativeBuild.
val nativeSource = rootProject.layout.projectDirectory.dir("native")
val nativeBuild = layout.buildDirectory.dir("native-desktop")
// Verified dependency archives, shared with the Android build so each is downloaded once
val nativeDownloads = rootProject.layout.projectDirectory.dir(".netmike-downloads")

val configureDesktopNative = tasks.register<Exec>("configureDesktopNative") {
    group = "build"
    description = "Configures the native library for the desktop JVM."
    inputs.file(nativeSource.file("CMakeLists.txt"))
    outputs.file(nativeBuild.map { it.file("CMakeCache.txt") })
    commandLine(
        "cmake", "-S", nativeSource.asFile.path, "-B", nativeBuild.get().asFile.path, "-G", "Ninja",
        "-DCMAKE_BUILD_TYPE=Release", "-DNETMIKE_DOWNLOAD_DIR=${nativeDownloads.asFile.path}",
    )
}

val buildDesktopNative = tasks.register<Exec>("buildDesktopNative") {
    group = "build"
    description = "Builds the native library (pitch analysis + Net Mike protocol) for the desktop JVM."
    dependsOn(configureDesktopNative)
    outputs.upToDateWhen { false }  // CMake knows what is out of date
    commandLine("cmake", "--build", nativeBuild.get().asFile.path)
}

compose.desktop {
    application {
        mainClass = "io.github.appleturnover8.netmike.MainKt"
        jvmArgs += "-Dnetmike.native.dir=${nativeBuild.get().asFile.path}"
    }
}

tasks.matching { it.name == "run" }.configureEach { dependsOn(buildDesktopNative) }
