plugins {
    id("com.android.application") version "8.9.2"
    id("org.jetbrains.kotlin.android") version "2.1.20"
    id("org.jetbrains.kotlin.plugin.compose") version "2.1.20"
}

val jniLibsDir = providers.gradleProperty("pluteusJniLibs").orNull?.let { file(it) }
val validateBuck2JniLibs by tasks.registering {
    val nativeLibrary = jniLibsDir?.resolve("arm64-v8a/libpluteus_jni.so")
    doLast {
        val library = checkNotNull(nativeLibrary) {
            "Stage //ui/android:jni_libs with Buck2 and pass -PpluteusJniLibs=<absolute path>."
        }
        check(library.isFile) { "Buck2-staged JNI library is missing: $library" }
    }
}

android {
    namespace = "pluteus"
    compileSdk = 35
    useLibrary("android.test.runner")
    useLibrary("android.test.base")

    defaultConfig {
        applicationId = "pluteus.catalog"
        minSdk = 24
        targetSdk = 35
        versionCode = 1
        versionName = "0.1.0"
        ndk.abiFilters += "arm64-v8a"
        testInstrumentationRunner = "android.test.InstrumentationTestRunner"
    }

    buildFeatures {
        compose = true
    }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }

    if (jniLibsDir != null) {
        sourceSets["main"].jniLibs.setSrcDirs(listOf(jniLibsDir))
    }
}

androidComponents {
    onVariants { variant ->
        val mergeJniLibFolders = "merge${variant.name.replaceFirstChar { it.uppercaseChar() }}JniLibFolders"
        tasks.matching { it.name == mergeJniLibFolders }.configureEach {
            dependsOn(validateBuck2JniLibs)
        }
    }
}

kotlin {
    jvmToolchain(17)
}

dependencies {
    implementation("androidx.activity:activity-compose:1.10.1")
    implementation("androidx.compose.material3:material3:1.3.2")
}
