package pluteus

import android.graphics.Color
import android.os.Bundle
import androidx.activity.ComponentActivity
import androidx.activity.SystemBarStyle
import androidx.activity.compose.setContent
import androidx.activity.enableEdgeToEdge
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawingPadding
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Button
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.mutableStateOf
import androidx.compose.ui.Modifier
import androidx.compose.ui.unit.dp

private sealed interface CatalogScreenState {
    data object Loading : CatalogScreenState
    data class Browsing(val items: List<NativeItemSummary>) : CatalogScreenState
    data class Details(val item: NativeCatalogItem) : CatalogScreenState
    data class OpenError(val message: String) : CatalogScreenState
    data class ReadError(val message: String, val canGoBack: Boolean) : CatalogScreenState
}

class MainActivity : ComponentActivity() {
    private var catalog: NativeCatalog? = null
    private var items: List<NativeItemSummary> = emptyList()
    private val screenState = mutableStateOf<CatalogScreenState>(CatalogScreenState.Loading)

    override fun onCreate(savedInstanceState: Bundle?) {
        val lightBars = SystemBarStyle.light(Color.TRANSPARENT, Color.BLACK)
        enableEdgeToEdge(statusBarStyle = lightBars, navigationBarStyle = lightBars)
        super.onCreate(savedInstanceState)
        openCatalog()
        setContent {
            MaterialTheme {
                Surface(modifier = Modifier.fillMaxSize()) {
                    CatalogScreen(
                        state = screenState.value,
                        onOpenItem = ::openItem,
                        onRetry = ::retry,
                        onBack = ::showItems,
                    )
                }
            }
        }
    }

    override fun onDestroy() {
        catalog?.close()
        catalog = null
        super.onDestroy()
    }

    private fun openCatalog() {
        catalog?.close()
        catalog = null
        try {
            catalog = NativeCatalog.open(filesDir.resolve("catalog").absolutePath)
            loadItems()
        } catch (error: NativeCatalogException) {
            screenState.value = CatalogScreenState.OpenError(error.message.orEmpty())
        }
    }

    private fun loadItems() {
        val openCatalog = catalog ?: return
        try {
            items = openCatalog.itemSummaries()
            screenState.value = CatalogScreenState.Browsing(items)
        } catch (error: NativeCatalogException) {
            screenState.value =
                CatalogScreenState.ReadError(error.message.orEmpty(), canGoBack = false)
        }
    }

    private fun openItem(id: Long) {
        val openCatalog = catalog ?: return
        try {
            screenState.value = CatalogScreenState.Details(openCatalog.item(id))
        } catch (error: NativeCatalogException) {
            screenState.value = CatalogScreenState.ReadError(error.message.orEmpty(), canGoBack = true)
        }
    }

    private fun retry() {
        if (screenState.value is CatalogScreenState.OpenError) {
            openCatalog()
        } else {
            loadItems()
        }
    }

    private fun showItems() {
        screenState.value = CatalogScreenState.Browsing(items)
    }
}

@Composable
private fun CatalogScreen(
    state: CatalogScreenState,
    onOpenItem: (Long) -> Unit,
    onRetry: () -> Unit,
    onBack: () -> Unit,
) {
    Column(
        modifier = Modifier
            .fillMaxSize()
            .safeDrawingPadding()
            .padding(16.dp),
        verticalArrangement = Arrangement.spacedBy(8.dp),
    ) {
        when (state) {
            CatalogScreenState.Loading -> Text("Loading catalog…")
            is CatalogScreenState.Browsing -> {
                Text("Catalog", style = MaterialTheme.typography.headlineMedium)
                if (state.items.isEmpty()) {
                    Text("No catalog items yet.")
                } else {
                    LazyColumn {
                        items(state.items, key = NativeItemSummary::id) { item ->
                            TextButton(
                                modifier = Modifier.fillMaxWidth(),
                                onClick = { onOpenItem(item.id) },
                            ) {
                                Column(modifier = Modifier.fillMaxWidth()) {
                                    Text(item.title, style = MaterialTheme.typography.titleMedium)
                                    Text("${mediaTypeName(item.type)} · ${item.creator}")
                                }
                            }
                        }
                    }
                }
            }
            is CatalogScreenState.Details -> {
                TextButton(onClick = onBack) {
                    Text("Back to catalog")
                }
                Column(
                    modifier = Modifier.verticalScroll(rememberScrollState()),
                    verticalArrangement = Arrangement.spacedBy(8.dp),
                ) {
                    Text(state.item.title, style = MaterialTheme.typography.headlineMedium)
                    Text("Type: ${mediaTypeName(state.item.type)}")
                    Text("Creator: ${state.item.creator}")
                    if (state.item.releaseYear != 0) {
                        Text("Release year: ${state.item.releaseYear}")
                    }
                    if (state.item.externalId.isNotEmpty()) {
                        Text("External ID: ${state.item.externalId}")
                    }
                    if (state.item.notes.isNotEmpty()) {
                        Text("Notes: ${state.item.notes}")
                    }
                }
            }
            is CatalogScreenState.OpenError -> {
                Text("Could not open the catalog.", style = MaterialTheme.typography.titleLarge)
                Text(state.message)
                Button(onClick = onRetry) {
                    Text("Retry")
                }
            }
            is CatalogScreenState.ReadError -> {
                Text("Could not read the catalog.", style = MaterialTheme.typography.titleLarge)
                Text(state.message)
                Button(onClick = if (state.canGoBack) onBack else onRetry) {
                    Text(if (state.canGoBack) "Back to catalog" else "Retry")
                }
            }
        }
    }
}

private fun mediaTypeName(type: Int): String = when (type) {
    0 -> "Book"
    1 -> "CD"
    2 -> "DVD"
    else -> "Unknown media type"
}
