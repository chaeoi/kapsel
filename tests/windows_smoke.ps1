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

    [StructLayout(LayoutKind.Sequential)]
    private struct Point {
        public int X, Y;
    }

    [DllImport("user32.dll")]
    private static extern bool GetClientRect(IntPtr window, out Rect rect);

    [DllImport("user32.dll")]
    private static extern bool ClientToScreen(IntPtr window, ref Point point);

    [DllImport("user32.dll")]
    private static extern uint GetDpiForWindow(IntPtr window);

    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    private static extern IntPtr SendMessage(IntPtr window, uint message, IntPtr wp, IntPtr lp);

    [DllImport("user32.dll")]
    private static extern bool UpdateWindow(IntPtr window);

    public static void Click(IntPtr window, int x, int y) {
        UpdateWindow(window);
        if (!GetClientRect(window, out Rect client)) throw new Exception("Missing window");
        int dpi = (int)GetDpiForWindow(window);
        int px = x * dpi / 96 + (x < 0 ? client.Right : 0);
        var point = new IntPtr((y * dpi / 96 << 16) | px);
        SendMessage(window, 0x0201, new IntPtr(1), point);
        SendMessage(window, 0x0202, IntPtr.Zero, point);
    }

    public static bool HasIntegratedChrome(IntPtr window) {
        if (!GetClientRect(window, out Rect client)) return false;
        int dpi = (int)GetDpiForWindow(window);
        var origin = new Point();
        if (dpi == 0 || !ClientToScreen(window, ref origin)) return false;
        int y = origin.Y + 19 * dpi / 96;
        int dragX = origin.X + (client.Right * 45 / 100);
        int settingsX = origin.X + client.Right - 165 * dpi / 96;
        int closeX = origin.X + client.Right - 23 * dpi / 96;
        return Hit(window, dragX, y) == 2 &&
            Hit(window, settingsX - 42 * dpi / 96, y) == 2 &&
            Hit(window, settingsX, y) == 1 &&
            Hit(window, closeX, y) == 1;
    }

    private static long Hit(IntPtr window, int x, int y) {
        var point = new IntPtr((y << 16) | (x & 0xFFFF));
        return SendMessage(window, 0x0084, IntPtr.Zero, point).ToInt64();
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
    $deadline = (Get-Date).AddSeconds(30)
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

function Open-ReinstallSettings {
    [KapselWindow]::Click($mainWindow, -165, 19)
    $settings = Wait-For {
        $window = [KapselWindow]::FindWindow($app.Id, 'Kapsel.SettingsWindow')
        if ([KapselWindow]::IsWindowVisible($window)) { $window }
    } 'Settings did not open.'
    [KapselWindow]::Click($settings, -82, 344)
    return $settings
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

$app = Start-Process -FilePath $program -WorkingDirectory $Root -PassThru
$log = Join-Path $Root 'data/logs/kapsel.log'
$qemuLog = Join-Path $Root 'data/logs/qemu.log'
$vm = $null
try {
    $mainWindow = Wait-For {
        $window = [KapselWindow]::FindWindow($app.Id, 'Kapsel.Window.')
        if ($window -ne [IntPtr]::Zero -and [KapselWindow]::IsWindowVisible($window)) { $window }
    } "Unified Kapsel window did not appear for process $($app.Id)."

    $vm = Wait-For {
        Get-Process 'qemu-system-x86_64' -ErrorAction SilentlyContinue |
            Where-Object { $_.Path -eq $qemu } |
            Select-Object -First 1
    } 'Kapsel did not launch the headless QEMU backend.'

    $null = Wait-For {
        (Test-Path $log) -and ((Get-Content -Raw $log) -match '\[INFO\] QEMU ready')
    } 'The VM did not complete startup.'

    if (-not (Test-Path (Join-Path $Root 'data/system.qcow2'))) { throw 'VM disk is missing.' }
    if ((Get-Content -Raw $log) -notmatch 'Boot from disk:') { throw 'Default disk boot did not run.' }
    if ($vm.MainWindowHandle -ne [IntPtr]::Zero) {
        throw 'QEMU opened a separate window instead of running headless inside Kapsel.'
    }
    if (-not [KapselWindow]::HasIntegratedChrome($mainWindow)) {
        throw 'Integrated title bar chrome was not detected on the Kapsel window.'
    }

    $duplicate = Start-Process -FilePath $program -WorkingDirectory $Root -PassThru
    if (-not $duplicate.WaitForExit(5000)) { throw 'Opening the app again started a second session.' }
    if (-not [KapselWindow]::IsWindowVisible($mainWindow)) {
        throw 'Main window was not visible after activating the existing session.'
    }

    Close-KapselWindow

    $config = Join-Path $Root 'data/config.ini'
    $disk = Join-Path $Root 'data/system.qcow2'
    $legacy = Join-Path $Root 'data/legacy.qcow2'
    $seed = Join-Path $Root 'images/debian.qcow2'
    Set-Content $legacy 'untouched' -Encoding ascii
    Set-Content $config "[vm]`nname=Custom`ndisplay=screen`ndisk=data/legacy.qcow2`nseed=missing`niso=missing`n[terminal]`nfont_size=14" -Encoding ascii
    $app = Start-Process -FilePath $program -WorkingDirectory $Root -PassThru
    $mainWindow = Wait-For {
        $window = [KapselWindow]::FindWindow($app.Id, 'Kapsel.Window.')
        if ([KapselWindow]::IsWindowVisible($window)) { $window }
    } 'Kapsel did not reopen.'
    $vm = Wait-For {
        Get-Process 'qemu-system-x86_64' -ErrorAction SilentlyContinue |
            Where-Object { $_.Path -eq $qemu -and (Get-Content -Raw $log).Contains("QEMU ready (pid=$($_.Id))") }
    } 'Legacy settings interfered with Debian startup.'
    if ($app.MainWindowTitle -ne 'Kapsel - Debian 13') { throw 'Legacy title was used.' }

    $settings = Open-ReinstallSettings
    [KapselWindow]::Click($settings, -204, 422)
    if ($vm.HasExited -or -not [KapselWindow]::IsWindowVisible($settings)) {
        throw 'Cancelling reinstallation ended the session.'
    }

    Move-Item $seed "$seed.original"
    try {
        [IO.File]::WriteAllBytes($seed, [byte[]](81,70,73,251,0))
        [KapselWindow]::Click($settings, -82, 344)
        [KapselWindow]::Click($settings, -82, 422)
        $null = Wait-For {
            $vm.HasExited -and (Get-Content -Raw $log).Contains('Session failed (code=23)')
        } 'Corrupt Debian copy was not rejected.'
        if ((Get-Item $disk).Length -lt 1MB -or -not (Test-Path $config) -or
            (Get-ChildItem (Join-Path $Root 'data') -Filter '*.partial')) {
            throw 'Failed reinstallation damaged the existing data or left a partial file.'
        }
    } finally {
        Move-Item "$seed.original" $seed -Force
    }

    $settings = Open-ReinstallSettings
    [KapselWindow]::Click($settings, -82, 422)
    $vm = Wait-For {
        Get-Process 'qemu-system-x86_64' -ErrorAction SilentlyContinue |
            Where-Object { $_.Path -eq $qemu -and (Get-Content -Raw $log).Contains("QEMU ready (pid=$($_.Id))") }
    } 'Reinstallation did not restart QEMU.'
    if ((Test-Path $config) -or (Get-Content $legacy) -ne 'untouched' -or
        (Get-Content -Raw $log) -notmatch 'Debian reinstalled with default settings') {
        throw 'Reinstallation did not restore the expected defaults.'
    }
    Close-KapselWindow
    Write-Host 'Verified Debian startup, single instance, immediate close, and reinstallation.'
} finally {
    foreach ($path in @($log, $qemuLog)) {
        if (Test-Path $path) { Get-Content $path }
    }
    Get-Process 'qemu-system-x86_64' -ErrorAction SilentlyContinue |
        Where-Object { $_.Path -eq $qemu } | Stop-Process -Force
    if (-not $app.HasExited) { Stop-Process -Id $app.Id -Force }
}
