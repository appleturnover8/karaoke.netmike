// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 appleturnover8
plugins {
    alias(libs.plugins.kotlin.multiplatform) apply false
    alias(libs.plugins.compose.multiplatform) apply false
    alias(libs.plugins.compose.compiler) apply false
    alias(libs.plugins.android.application) apply false
    alias(libs.plugins.android.kotlin.multiplatform.library) apply false
}

// ./gradlew clean: deletes everything the builds made or downloaded, here and in the repository's CMake builds
// (testhub), leaving only what is kept in the repository and local.properties (the SDK path). The modules' own clean
// tasks delete their build directories; this does the rest, after them (the native clean works in .cxx). .gradle stays:
// Gradle holds it open while it runs.
val repoDir: File = rootDir.parentFile
tasks.register<Delete>("clean") {
    group = "build"
    description = "Deletes all build outputs, native build trees and downloaded dependencies, also of the CMake builds."
    delete(
        layout.buildDirectory, ".kotlin", ".netmike-downloads", "androidApp/.cxx",
        // The repository's CMake build directories, as its .gitignore names them, and BUILD; testhub's log
        File(repoDir, "build"), File(repoDir, "BUILD"), File(repoDir, "testhub.log"),
        repoDir.listFiles { f -> f.isDirectory && f.name.startsWith("build-") }.orEmpty(),
    )
    mustRunAfter(subprojects.map { "${it.path}:clean" })
}
