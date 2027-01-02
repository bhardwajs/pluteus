package pluteus

data class NativeItemSummary(
    val id: Long,
    val type: Int,
    val releaseYear: Int,
    val title: String,
    val creator: String,
)

data class NativeCatalogItem(
    val id: Long,
    val type: Int,
    val releaseYear: Int,
    val title: String,
    val creator: String,
    val externalId: String,
    val notes: String,
)

class NativeCatalogException(message: String) : RuntimeException(message)

internal class NativeCatalog private constructor(private var handle: Long) : AutoCloseable {
    companion object {
        fun open(libraryPath: String): NativeCatalog =
            NativeCatalog(PluteusNative.openCatalog(libraryPath))
    }

    fun itemSummaries(): List<NativeItemSummary> =
        PluteusNative.listItemSummaries(requireOpen()).toList()

    fun item(id: Long): NativeCatalogItem = PluteusNative.getItem(requireOpen(), id)

    override fun close() {
        val openHandle = handle
        handle = 0
        if (openHandle != 0L) {
            PluteusNative.closeCatalog(openHandle)
        }
    }

    private fun requireOpen(): Long {
        check(handle != 0L) { "Catalog handle is closed." }
        return handle
    }
}

object PluteusNative {
    init {
        System.loadLibrary("pluteus_jni")
    }

    external fun openCatalog(libraryPath: String): Long
    external fun closeCatalog(handle: Long)
    external fun listItemSummaries(handle: Long): Array<NativeItemSummary>
    external fun getItem(handle: Long, itemId: Long): NativeCatalogItem
}
