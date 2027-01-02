package pluteus

import android.test.InstrumentationTestCase
import java.io.File
import java.util.UUID

class NativeCatalogInstrumentedTest : InstrumentationTestCase() {
    fun testEmptyCatalogCanBeReopenedAndMissingItemIsAnExplicitReadError() {
        val directory = File(
            getInstrumentation().targetContext.cacheDir,
            "jni-catalog-é-${UUID.randomUUID()}",
        )
        assertTrue(directory.mkdir())
        try {
            val firstOpen = NativeCatalog.open(directory.absolutePath)
            try {
                assertTrue(firstOpen.itemSummaries().isEmpty())
                try {
                    firstOpen.item(1)
                    fail("Expected reading an unknown item to fail.")
                } catch (error: NativeCatalogException) {
                    assertTrue(error.message.orEmpty().contains("read catalog item"))
                }
            } finally {
                firstOpen.close()
            }

            val reopened = NativeCatalog.open(directory.absolutePath)
            try {
                assertTrue(reopened.itemSummaries().isEmpty())
            } finally {
                reopened.close()
            }
        } finally {
            assertTrue(directory.deleteRecursively())
        }
    }
}
