package pluteus

object PluteusNative {
    init {
        System.loadLibrary("pluteus_jni")
    }

    external fun emptyCatalogCount(): Long
}
