// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 appleturnover8
// The Android application is a thin shell: the Kotlin code, including MainActivity, lives in the multiplatform
// :composeApp module (AGP 9 no longer applies the application plugin to a Kotlin Multiplatform module). The native
// library is built here because only application and library modules support externalNativeBuild.
import com.android.build.api.artifact.SingleArtifact

plugins {
    alias(libs.plugins.android.application)
}

// Net Mike's version, x.y.z, from the one place it is kept (../VERSION; the native build reads it too).
// The version code Android compares is x * 10000 + y * 100 + z, so y and z stay below 100.
val netMikeVersion: String = rootProject.file("../VERSION").readText().trim()
val netMikeVersionCode: Int = netMikeVersion.split(".").map { it.toInt() }
    .also { require(it.size == 3 && it[1] < 100 && it[2] < 100) { "VERSION must be x.y.z, not $netMikeVersion" } }
    .let { (x, y, z) -> x * 10000 + y * 100 + z }

android {
    namespace = "org.performous.netmike.android"
    // androidx.compose 1.12 (pulled in by Compose Multiplatform 1.12) must be compiled against API 37
    compileSdk = 37
    ndkVersion = "29.0.14206865"

    defaultConfig {
        applicationId = "org.performous.netmike"
        minSdk = 26
        targetSdk = 35
        versionCode = netMikeVersionCode
        versionName = netMikeVersion

        ndk {
            // 64-bit ARM covers current phones and tablets; add "x86_64" for the emulator
            abiFilters += listOf("arm64-v8a")
        }
        externalNativeBuild {
            cmake {
                // Only the JNI library: building everything would also package libdatachannel's own shared library
                targets += "netmike"
                arguments += listOf(
                    "-DANDROID_STL=c++_static",
                    // Verified dependency archives, shared between ABIs and with the desktop build
                    "-DNETMIKE_DOWNLOAD_DIR=${rootProject.layout.projectDirectory.dir(".netmike-downloads").asFile.path}",
                )
            }
        }
    }

    externalNativeBuild {
        cmake {
            path = file("../native/CMakeLists.txt")
            // The SDK's newest CMake is 3.22; this project needs 3.28+, so use one from PATH or cmake.dir
            version = "3.31.6"
        }
    }

    buildTypes {
        getByName("release") {
            // Fully optimised native code (AGP's default for release is RelWithDebInfo)
            externalNativeBuild { cmake { arguments += "-DCMAKE_BUILD_TYPE=Release" } }
            isMinifyEnabled = true
            isShrinkResources = true
            proguardFiles(getDefaultProguardFile("proguard-android-optimize.txt"), "proguard-rules.pro")
            // Debug-signed so `adb install` works; use a real keystore before distributing
            signingConfig = signingConfigs.getByName("debug")
        }
    }

    lint {
        checkDependencies = true
    }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }
}

dependencies {
    implementation(project(":composeApp"))
}

// Says where the APK is when an assemble task (assembleRelease) finishes. The path comes from AGP, so
// it stays right if AGP moves its outputs.
androidComponents {
    // Release builds only: the debug variant compiles the native pitch analysis unoptimised, too slow to sing with.
    // The release build is debug-signed, so `adb install` takes it without a release key.
    beforeVariants(selector().withBuildType("debug")) { it.enable = false }
    onVariants { variant ->
        val apkDir = variant.artifacts.get(SingleArtifact.APK)
        val assemble = "assemble" + variant.name.replaceFirstChar { it.uppercase() }
        tasks.matching { it.name == assemble }.configureEach {
            doLast {
                apkDir.get().asFile.listFiles { f -> f.extension == "apk" }.orEmpty().sorted()
                    .forEach { println("Android APK at ${it.path}") }
            }
        }
    }
}
