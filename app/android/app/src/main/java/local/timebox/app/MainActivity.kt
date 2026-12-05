package local.timebox.app

import android.os.Bundle
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.activity.enableEdgeToEdge
import androidx.activity.result.contract.ActivityResultContracts
import androidx.activity.viewModels
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import local.timebox.app.ui.TimeboxApp
import local.timebox.app.ui.TimeboxTheme

/** Hosts the UI; the unit's state and the link live in [TimeboxViewModel]. */
class MainActivity : ComponentActivity() {
    private val vm: TimeboxViewModel by viewModels()

    private val permissions = registerForActivityResult(ActivityResultContracts.RequestMultiplePermissions()) { result ->
        vm.onPermissionsResult(result.isNotEmpty() && result.values.all { it })
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        enableEdgeToEdge()
        super.onCreate(savedInstanceState)
        setContent {
            TimeboxTheme {
                val ask by vm.askPermissions.collectAsStateWithLifecycle()
                LaunchedEffect(ask) { if (ask) permissions.launch(TimeboxViewModel.PERMISSIONS) }
                TimeboxApp(vm)
            }
        }
    }

    override fun onStart() {
        super.onStart()
        vm.onStart()
    }

    override fun onStop() {
        super.onStop()
        vm.onStop(isChangingConfigurations)
    }
}
