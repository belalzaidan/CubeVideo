plugins {
    id("com.android.application")
}

android {
    namespace = "com.example.cubevideo"
    compileSdk = 34
    ndkVersion = "27.2.12479018"

    defaultConfig {
        applicationId = "com.example.cubevideo"
        minSdk = 29          // Quest OS is Android 12+ (API 32); 29 keeps older Quest 2 firmware working
        targetSdk = 32       // Meta Horizon OS expects targetSdk <= 32
        versionCode = 1
        versionName = "0.1"

        ndk { abiFilters += "arm64-v8a" }

        externalNativeBuild {
            cmake {
                arguments += listOf("-DANDROID_STL=c++_shared")   // required by Prefab packages
                cppFlags += "-std=c++17"
            }
        }
    }

    buildFeatures {
        prefab = true        // pulls the OpenXR loader + headers out of the AAR for CMake
    }

    externalNativeBuild {
        cmake {
            path = file("src/main/cpp/CMakeLists.txt")
            version = "3.22.1"
        }
    }

    buildTypes {
        release {
            isMinifyEnabled = false
            signingConfig = signingConfigs.getByName("debug")   // replace for store builds
        }
    }
}

dependencies {
    // Khronos OpenXR loader for Android (works with the Meta Quest runtime).
    implementation("org.khronos.openxr:openxr_loader_for_android:1.1.38")
}
