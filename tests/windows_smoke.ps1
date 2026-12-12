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

    public static IntPtr FindMainWindow(uint processId) {
        var found = IntPtr.Zero;
        var className = new StringBuilder(128);
        EnumWindows((window, context) => {
            GetWindowThreadProcessId(window, out uint owner);
            if (owner != processId)
                return true;
            if (GetClassName(window, className, className.Capacity) == 0 ||
                !className.ToString().StartsWith("Kapsel.Window.", StringComparison.Ordinal))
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
$config = Join-Path $Root 'kapsel.yml'
if (-not (Test-Path $config)) { throw 'Default YAML configuration is missing.' }
Add-Content -Path $config -Value 'iso: images/unused-installer.iso'
$app = Start-Process -FilePath $program -WorkingDirectory $Root -PassThru
$log = Join-Path $Root 'data/logs/kapsel.log'
$qemuLog = Join-Path $Root 'data/logs/qemu.log'
$vm = $null
try {
    $mainWindow = Wait-For {
        $window = [KapselWindow]::FindMainWindow($app.Id)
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
    if ((Get-Content -Raw $log) -notmatch 'Boot from disk:') { throw 'Disk did not take priority over ISO.' }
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

    Write-Host 'Verified unified Kapsel window, headless QEMU backend, YAML disk priority, and single-instance activation.'
} finally {
    foreach ($path in @($log, $qemuLog)) {
        if (Test-Path $path) { Get-Content $path }
    }
    if ($vm -and -not $vm.HasExited) { Stop-Process -Id $vm.Id -Force }
    if (-not $app.HasExited) { Stop-Process -Id $app.Id -Force }
}
