plugins { id("com.android.application"); id("org.jetbrains.kotlin.android") }
val publicRelease = providers.gradleProperty("fit3PublicRelease").orNull == "true"
require(!publicRelease || System.getenv("FIT3_PROVISION_DIR").isNullOrEmpty()) {
    "Public builds cannot use FIT3_PROVISION_DIR"
}
val personalDirectory = if (publicRelease) null else System.getenv("FIT3_PROVISION_DIR")?.let { file(it) }
// Maker edition (band app maker tab, own application id): gradle -Pfit3Maker. A property and not a productFlavor, so the standard build keeps its task names and output paths.
val maker = providers.gradleProperty("fit3Maker").isPresent
val unicornDir = rootProject.projectDir.parentFile.resolve(".cache/unicorn-android")
providers.gradleProperty("fit3HarnessBuildDir").orNull?.let { layout.buildDirectory.set(file(it)) }
if (maker && !providers.gradleProperty("fit3HarnessBuildDir").isPresent) layout.buildDirectory.set(file("build-maker"))
android {
    namespace = "dev.fit3.home"
    compileSdk = 35
    buildToolsVersion = "35.0.0"
    defaultConfig { applicationId = if (maker) "dev.fit3.home.maker" else "dev.fit3.home"; minSdk = 26; targetSdk = 35; testInstrumentationRunner = providers.gradleProperty("fit3TestRunner").getOrElse("dev.fit3.home.SafePingInstrumentation"); manifestPlaceholders["appLabel"] = if (maker) "Fit 3 Maker" else "@string/app_name"; versionCode = 5; versionName = "0.5.0" }
    if (personalDirectory != null) {
        require(personalDirectory.isDirectory) { "Private provisioning directory is missing" }
        // Only the private Tuya cloud asset (imported once into encrypted storage on first launch).
        sourceSets.getByName("main").assets.srcDir(personalDirectory.resolve("assets"))
    }
    // Band apps bundled by scripts/bundle-f3x (assets/f3x/*.f3x + index.json); the directory is optional, the card says when it is missing.
    sourceSets.getByName("main").assets.srcDir(file("build-f3x/assets"))
    if (publicRelease) {
        require(file("build-firmware/assets/firmware").isDirectory) { "Run scripts/build-public-apk to stage the release firmware" }
        sourceSets.getByName("release").assets.srcDir(file("build-firmware/assets"))
        sourceSets.getByName("main").assets.srcDir(file("build-public-info/assets"))
    }
    sourceSets.getByName("main").java.srcDir(file(if (maker) "src/maker/java" else "src/standard/java"))
    if (maker) {
        require(unicornDir.resolve("jni").isDirectory) { "Run scripts/dev scripts/build-unicorn-android first (libunicorn.so for the Maker edition)" }
        sourceSets.getByName("main").res.srcDir(file("src/maker/res"))
        sourceSets.getByName("main").jniLibs.srcDir(unicornDir.resolve("jni"))
    }
    ndkVersion = "27.2.12479018"
    externalNativeBuild { cmake { path = file("src/main/cpp/CMakeLists.txt"); version = "3.22.1" } }
    if (maker) defaultConfig { ndk { abiFilters += listOf("arm64-v8a", "x86_64") }; externalNativeBuild { cmake { arguments += "-DFIT3_MAKER=ON" } } }
    buildFeatures { buildConfig = true }
    // Google Routes API key from the ignored file .cache/google-routes-key (empty when absent, e.g. in unit-test builds).
    defaultConfig { buildConfigField("String", "GOOGLE_ROUTES_KEY", "\"" + (if (publicRelease) "" else rootProject.projectDir.parentFile.resolve(".cache/google-routes-key").takeIf { it.isFile }?.readText()?.trim().orEmpty()) + "\"") }
    // The opt-in read-any probe is never enabled in public releases.
    defaultConfig { buildConfigField("boolean", "PROBE_READ_ANY", (!publicRelease && rootProject.projectDir.parentFile.resolve(".cache/probe-read-any").takeIf { it.isFile }?.readText()?.trim() == "on").toString()) }
    compileOptions { sourceCompatibility = JavaVersion.VERSION_17; targetCompatibility = JavaVersion.VERSION_17 }
    kotlinOptions { jvmTarget = "17" }
}
dependencies { testImplementation("junit:junit:4.13.2"); testImplementation("org.json:json:20240303") }
