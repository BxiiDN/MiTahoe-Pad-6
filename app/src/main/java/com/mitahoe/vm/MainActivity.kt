package com.mitahoe.vm

import android.Manifest
import android.app.Application
import android.os.Build
import android.os.Bundle
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.compose.foundation.Image
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Add
import androidx.compose.material.icons.filled.BugReport
import androidx.compose.material.icons.filled.CloudDownload
import androidx.compose.material.icons.filled.Computer
import androidx.compose.material.icons.filled.DeveloperBoard
import androidx.compose.material.icons.filled.FileOpen
import androidx.compose.material.icons.filled.Info
import androidx.compose.material.icons.filled.Settings
import androidx.compose.material.icons.filled.Speed
import androidx.compose.material.icons.filled.Storage
import androidx.compose.material3.Icon
import androidx.compose.material3.NavigationRail
import androidx.compose.material3.NavigationRailItem
import androidx.compose.material3.NavigationRailItemDefaults
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.mitahoe.vm.ui.BlueDeep
import com.mitahoe.vm.ui.Ink
import com.mitahoe.vm.ui.Muted
import com.mitahoe.vm.ui.MiTahoeTheme
import com.mitahoe.vm.ui.Panel
import com.mitahoe.vm.ui.Snow
import com.mitahoe.vm.ui.screens.AboutScreen
import com.mitahoe.vm.ui.screens.CreateVmScreen
import com.mitahoe.vm.ui.screens.DiagnosticsScreen
import com.mitahoe.vm.ui.screens.DownloadScreen
import com.mitahoe.vm.ui.screens.GpuScreen
import com.mitahoe.vm.ui.screens.ImportScreen
import com.mitahoe.vm.ui.screens.PerformanceScreen
import com.mitahoe.vm.ui.screens.SettingsScreen
import com.mitahoe.vm.ui.screens.StorageScreen
import com.mitahoe.vm.ui.screens.VmListScreen

class MiTahoeApp : Application() {
    override fun onCreate() {
        super.onCreate()
        // A Java crash's stack trace and which threads use the CPU, kept for Diagnostics (no ADB needed).
        com.mitahoe.vm.service.HealthLog.install(this)
    }
}

enum class Dest(val label: String, val icon: ImageVector) {
    Machines("My Virtual Machines", Icons.Filled.Computer),
    Create("Create Virtual Machine", Icons.Filled.Add),
    Download("Download macOS", Icons.Filled.CloudDownload),
    Import("Import macOS", Icons.Filled.FileOpen),
    Storage("Storage Manager", Icons.Filled.Storage),
    Gpu("GPU Manager", Icons.Filled.DeveloperBoard),
    Performance("Performance Monitor", Icons.Filled.Speed),
    Settings("Settings", Icons.Filled.Settings),
    Diagnostics("Diagnostics", Icons.Filled.BugReport),
    About("About MiTahoe", Icons.Filled.Info),
}

class MainActivity : ComponentActivity() {
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        if (Build.VERSION.SDK_INT >= 33) requestPermissions(arrayOf(Manifest.permission.POST_NOTIFICATIONS), 1)
        setContent { MiTahoeTheme { App() } }
    }
}

@Composable
fun App() {
    var dest by rememberSaveable { mutableStateOf(Dest.Machines) }
    Surface(color = Ink, modifier = Modifier.fillMaxSize()) {
        Row(Modifier.fillMaxSize()) {
            NavigationRail(containerColor = Panel, modifier = Modifier.fillMaxHeight()) {
                Image(
                    painterResource(R.drawable.logo), contentDescription = "MiTahoe",
                    modifier = Modifier.padding(vertical = 14.dp).size(44.dp),
                )
                Column(Modifier.verticalScroll(rememberScrollState())) {
                    Dest.entries.forEach { d ->
                        NavigationRailItem(
                            selected = d == dest,
                            onClick = { dest = d },
                            icon = { Icon(d.icon, contentDescription = d.label) },
                            label = { Text(d.label.substringBefore(' ').let { if (d == Dest.Machines) "Machines" else it }, fontSize = 11.sp) },
                            colors = NavigationRailItemDefaults.colors(
                                selectedIconColor = Snow, indicatorColor = BlueDeep, unselectedIconColor = Muted,
                                selectedTextColor = Snow, unselectedTextColor = Muted,
                            ),
                        )
                    }
                }
            }
            Box(Modifier.fillMaxSize().padding(horizontal = 24.dp, vertical = 16.dp)) {
                when (dest) {
                    Dest.Machines -> VmListScreen(onCreate = { dest = Dest.Create }, onDownload = { dest = Dest.Download })
                    Dest.Create -> CreateVmScreen(onCreated = { dest = Dest.Machines })
                    Dest.Download -> DownloadScreen()
                    Dest.Import -> ImportScreen(onDone = { dest = Dest.Machines })
                    Dest.Storage -> StorageScreen()
                    Dest.Gpu -> GpuScreen()
                    Dest.Performance -> PerformanceScreen()
                    Dest.Settings -> SettingsScreen()
                    Dest.Diagnostics -> DiagnosticsScreen()
                    Dest.About -> AboutScreen()
                }
            }
        }
    }
}
