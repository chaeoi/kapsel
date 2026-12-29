param([Parameter(Mandatory)][string]$Root)

$ErrorActionPreference = 'Stop'
$Root = (Resolve-Path $Root).Path
$qemu = Join-Path $Root 'runtime/qemu-system-x86_64.exe'
& $qemu --version
if ($LASTEXITCODE -ne 0) { throw "Failed to load $qemu" }

Add-Type @'
using System;
using System.Runtime.InteropServices;
using System.Text;

public static class KapselWindow {
    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    public static extern bool PostMessage(IntPtr window, uint message, IntPtr wp, IntPtr lp);

    [DllImport("user32.dll")]
    public static extern bool IsWindowVisible(IntPtr window);

    [StructLayout(LayoutKind.Sequential)]
    private struct Rect {
        public int Left, Top, Right, Bottom;
    }

    [DllImport("user32.dll")]
    private static extern bool GetClientRect(IntPtr window, out Rect rect);

    [DllImport("user32.dll")]
    private static extern uint GetDpiForWindow(IntPtr window);

    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    private static extern IntPtr SendMessage(IntPtr window, uint message, IntPtr wp, IntPtr lp);

    [DllImport("user32.dll")]
    private static extern bool UpdateWindow(IntPtr window);

    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    public static extern IntPtr FindWindowEx(IntPtr parent, IntPtr after, string className, string title);

    public static void Enter(IntPtr window) {
        SendMessage(window, 0x0100, new IntPtr(13), new IntPtr(1));
    }

    public static void Click(IntPtr window, int x, int y) {
        UpdateWindow(window);
        if (!GetClientRect(window, out Rect client)) throw new Exception("Missing window");
        int dpi = (int)GetDpiForWindow(window);
        int px = x * dpi / 96 + (x < 0 ? client.Right : 0);
        var point = new IntPtr((y * dpi / 96 << 16) | px);
        SendMessage(window, 0x0201, new IntPtr(1), point);
        SendMessage(window, 0x0202, IntPtr.Zero, point);
    }

    private delegate bool WindowVisitor(IntPtr window, IntPtr context);

    [DllImport("user32.dll")]
    private static extern bool EnumWindows(WindowVisitor visitor, IntPtr context);

    [DllImport("user32.dll")]
    private static extern uint GetWindowThreadProcessId(IntPtr window, out uint processId);

    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    private static extern int GetClassName(IntPtr window, StringBuilder className, int capacity);

    public static IntPtr FindWindow(uint processId, string prefix) {
        var found = IntPtr.Zero;
        var className = new StringBuilder(128);
        EnumWindows((window, context) => {
            GetWindowThreadProcessId(window, out uint owner);
            if (owner != processId)
                return true;
            if (GetClassName(window, className, className.Capacity) == 0 ||
                !className.ToString().StartsWith(prefix, StringComparison.Ordinal))
                return true;
            found = window;
            return false;
        }, IntPtr.Zero);
        return found;
    }
}
'@

function Wait-For([scriptblock]$Condition, [string]$Failure) {
    $deadline = (Get-Date).AddSeconds(120)
    while ((Get-Date) -lt $deadline) {
        $result = & $Condition
        if ($result) { return $result }
        Start-Sleep -Milliseconds 150
    }
    throw $Failure
}

$program = Join-Path $Root 'Kapsel.exe'
if (Test-Path (Join-Path $Root 'kapsel.yml')) {
    throw 'Unexpected external kapsel.yml found in portable package root.'
}
if (Test-Path (Join-Path $Root 'data')) {
    throw 'Reinstallation tests require a freshly unpacked copy.'
}
if (Test-Path (Join-Path $Root 'runtime/qemu-img.exe')) {
    throw 'Unexpected disk creation tool in the Debian package.'
}

function Open-Settings {
    [KapselWindow]::Click($mainWindow, -165, 19)
    Wait-For {
        $window = [KapselWindow]::FindWindow($app.Id, 'Kapsel.SettingsWindow')
        if ([KapselWindow]::IsWindowVisible($window)) { $window }
    } 'Settings did not open.'
}

function Open-ReinstallSetup {
    $settings = Open-Settings
    [KapselWindow]::Click($settings, -82, 344)
    Wait-For {
        $window = [KapselWindow]::FindWindow($app.Id, 'Kapsel.SetupWindow')
        if ([KapselWindow]::IsWindowVisible($window)) { $window }
    } 'Reinstall setup did not open.'
}

function Wait-ErrorView {
    Wait-For {
        $view = [KapselWindow]::FindWindowEx($mainWindow, [IntPtr]::Zero, 'Kapsel.ErrorView', $null)
        if ([KapselWindow]::IsWindowVisible($view)) { $view }
    } 'The expected error view did not appear.'
}

function Close-KapselWindow {
    $timer = [Diagnostics.Stopwatch]::StartNew()
    [KapselWindow]::Click($mainWindow, -23, 19)
    if ([KapselWindow]::IsWindowVisible($mainWindow) -or $timer.ElapsedMilliseconds -gt 1000) {
        throw 'Close did not immediately dismiss the window.'
    }
    if (-not $app.WaitForExit(5000) -or $app.ExitCode -ne 0 -or -not $vm.WaitForExit(1000)) {
        throw 'Kapsel or its backend failed to exit.'
    }
}

foreach ($file in @('runtime/setup.cpio', 'runtime/firmware/linuxboot_dma.bin')) {
    if (-not (Test-Path (Join-Path $Root $file))) { throw "Missing $file" }
}
if (Test-Path (Join-Path $Root 'images/debian.qcow2')) {
    throw 'The program should not bundle an installed operating system.'
}

function Wait-Installer {
    $process = Wait-For {
        Get-Process 'qemu-system-x86_64' -ErrorAction SilentlyContinue |
            Where-Object { $_.Path -eq $qemu } | Select-Object -First 1
    } 'No installer process appeared.'
    $null = Wait-For {
        (Test-Path $installLog) -and (Get-Item $installLog).Length -gt 0
    } 'The official installer did not boot.'
    return $process
}

$app = Start-Process -FilePath $program -WorkingDirectory $Root -PassThru
$log = Join-Path $Root 'data/logs/kapsel.log'
$qemuLog = Join-Path $Root 'data/logs/qemu.log'
$installLog = Join-Path $Root 'data/logs/install.log'
$disk = Join-Path $Root 'data/system.qcow2'
$config = Join-Path $Root 'data/config.ini'
$vm = $null
try {
    $mainWindow = Wait-For {
        $window = [KapselWindow]::FindWindow($app.Id, 'Kapsel.Window.')
        if ($window -ne [IntPtr]::Zero -and [KapselWindow]::IsWindowVisible($window)) { $window }
    } 'Kapsel did not open.'

    $setupWindow = Wait-For {
        $window = [KapselWindow]::FindWindow($app.Id, 'Kapsel.SetupWindow')
        if ([KapselWindow]::IsWindowVisible($window)) { $window }
    } 'Initial setup did not open.'
    # An unwritable configuration must stop the install before any download.
    $null = New-Item -ItemType Directory -Path $config -Force
    [KapselWindow]::Click($setupWindow, 531, 152)
    [KapselWindow]::Click($setupWindow, 531, 292)
    [KapselWindow]::Click($setupWindow, 484, 517)
    $errorView = Wait-ErrorView
    if ((Get-Content -Raw $log).Contains('Starting official Debian network installer')) {
        throw 'Installer started without saving settings.'
    }
    Remove-Item -LiteralPath $config
    [KapselWindow]::Enter($errorView)
    $vm = Wait-Installer
    if ((Get-Content -Raw $config) -notmatch 'cpus=2' -or (Get-Content -Raw $config) -notmatch 'disk_gib=18') {
        throw 'Retry discarded the initial hardware settings.'
    }
    if (Test-Path $disk) { throw 'Unfinished installation was committed.' }
    if ($vm.MainWindowHandle -ne [IntPtr]::Zero) { throw 'Unexpected standalone QEMU window.' }

    $duplicate = Start-Process -FilePath $program -WorkingDirectory $Root -PassThru
    if (-not $duplicate.WaitForExit(5000)) { throw 'Opening the app again started a second session.' }
    if (-not [KapselWindow]::IsWindowVisible($mainWindow)) {
        throw 'Main window was not visible after activating the existing session.'
    }

    Close-KapselWindow

    if ((Test-Path $disk) -or (Get-ChildItem (Join-Path $Root 'data') -Filter '*.partial*')) {
        throw 'Cancelling initial installation left a disk behind.'
    }

    # Cancelling the confirmation is safe. Confirming deletes the disk before download.
    Set-Content $disk 'preserve-me' -Encoding ascii
    Set-Content $config "[hardware]`ncpus=3`n[terminal]`nfont_size=14" -Encoding ascii
    $backup = Join-Path $Root 'data/backup.qcow2'
    Set-Content $backup 'unrelated' -Encoding ascii
    $app = Start-Process -FilePath $program -WorkingDirectory $Root -PassThru
    $mainWindow = Wait-For {
        $window = [KapselWindow]::FindWindow($app.Id, 'Kapsel.Window.')
        if ([KapselWindow]::IsWindowVisible($window)) { $window }
    } 'Kapsel did not reopen.'
    $null = Wait-For { (Get-Content -Raw $log).Contains('Session failed (code=11)') } 'Invalid disk was accepted.'
    if ($app.MainWindowTitle -ne 'Kapsel') { throw 'Unexpected window title.' }
    $setupWindow = Open-ReinstallSetup
    [KapselWindow]::Click($setupWindow, 531, 292)
    [KapselWindow]::Enter($setupWindow)
    if ([KapselWindow]::IsWindowVisible($setupWindow) -or (Get-Content $disk) -ne 'preserve-me') {
        throw 'Enter did not safely cancel reinstallation.'
    }
    $setupWindow = Open-ReinstallSetup
    [KapselWindow]::Click($setupWindow, 362, 517)
    if ((Get-Content -Raw $config) -notmatch 'cpus=3' -or (Get-Content $disk) -ne 'preserve-me') {
        throw 'Cancelling reinstallation changed the disk or settings.'
    }
    $setupWindow = Open-ReinstallSetup
    [KapselWindow]::Click($setupWindow, 484, 517)
    $null = Wait-For {
        (Get-Content -Raw $log) -match '(?s)Reinstalling Debian.*Reset: no previous system disk.*Starting official Debian network installer'
    } 'Reinstall did not reset the VM before initialization.'
    if ((Test-Path $disk) -or (Test-Path $config)) { throw 'Reset kept the previous disk or settings.' }
    [KapselWindow]::Click($mainWindow, -23, 19)
    if (-not $app.WaitForExit(60000)) { throw 'Failed to cancel the download.' }
    if ((Test-Path $disk) -or (Get-Content $backup) -ne 'unrelated') {
        throw 'Interrupted reinstall restored the old disk or affected an unrelated file.'
    }
    # Block config replacement after deleting a disposable disk. Retry must not delete twice.
    Set-Content $disk 'old-disk' -Encoding ascii
    Set-Content $config "[hardware]`ndisk_gib=42" -Encoding ascii
    $app = Start-Process -FilePath $program -WorkingDirectory $Root -PassThru
    $mainWindow = Wait-For {
        $window = [KapselWindow]::FindWindow($app.Id, 'Kapsel.Window.')
        if ([KapselWindow]::IsWindowVisible($window)) { $window }
    } 'Kapsel did not reopen with the old hardware settings.'
    $null = Wait-ErrorView
    $setupWindow = Open-ReinstallSetup
    $hold = [IO.File]::Open($config, 'Open', 'Read', 'Read')
    try {
        [KapselWindow]::Click($setupWindow, 531, 292)
        [KapselWindow]::Click($setupWindow, 484, 517)
        $errorView = Wait-ErrorView
        if (Test-Path $disk) { throw 'The reset did not remove the disposable disk.' }
    } finally {
        $hold.Dispose()
    }
    $resets = ([regex]::Matches((Get-Content -Raw $log), 'Reset: no previous system disk')).Count
    if (Test-Path $installLog) { Remove-Item -LiteralPath $installLog }
    [KapselWindow]::Enter($errorView)
    $vm = Wait-Installer
    if ((Get-Content -Raw $config) -notmatch 'disk_gib=18' -or
        ([regex]::Matches((Get-Content -Raw $log), 'Reset: no previous system disk')).Count -ne $resets) {
        throw 'Retry changed disk capacity or repeated the destructive reset.'
    }
    Stop-Process -Id $app.Id -Force
    if (-not $app.WaitForExit(5000) -or -not $vm.WaitForExit(5000)) {
        throw 'Installer outlived the parent process.'
    }
    $lock = [IO.File]::Open((Join-Path $Root 'data/session.lock'), 'OpenOrCreate', 'ReadWrite', 'None')
    $lock.Dispose()
    Write-Host 'Verified installer, persistence, cancellation, single instance, reset, retry and process cleanup.'
} finally {
    foreach ($path in @($log, $qemuLog)) {
        if (Test-Path $path) { Get-Content $path }
    }
    Get-Process 'qemu-system-x86_64' -ErrorAction SilentlyContinue |
        Where-Object { $_.Path -eq $qemu } | Stop-Process -Force
    if (-not $app.HasExited) { Stop-Process -Id $app.Id -Force }
}
