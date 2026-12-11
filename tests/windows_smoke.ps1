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

    public static bool HasIntegratedTitleBar(IntPtr window) {
        if (!GetClientRect(window, out Rect client)) return false;
        int dpi = (int)GetDpiForWindow(window);
        var clientOrigin = new Point();
        if (dpi == 0 || !ClientToScreen(window, ref clientOrigin)) return false;
        int width = (46 * dpi + 48) / 96;
        int y = clientOrigin.Y - 18 * dpi / 96;
        int right = clientOrigin.X + client.Right;
        return Hit(window, clientOrigin.X + width / 2, y) == 100 &&
            Hit(window, clientOrigin.X + width * 3 / 2, y) == 101 &&
            Hit(window, clientOrigin.X + client.Right / 2, y) == 2 &&
            Hit(window, right - width * 7 / 2, y) == 102 &&
            Hit(window, right - width / 2, y) == 20;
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

    public static IntPtr FindLauncher(uint processId) {
        var launcher = IntPtr.Zero;
        var className = new StringBuilder(128);
        EnumWindows((window, context) => {
            GetWindowThreadProcessId(window, out uint owner);
            if (owner != processId)
                return true;
            if (GetClassName(window, className, className.Capacity) == 0 ||
                !className.ToString().StartsWith("Kapsel.Launcher.", StringComparison.Ordinal))
                return true;
            launcher = window;
            return false;
        }, IntPtr.Zero);
        return launcher;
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
    $vm = Wait-For {
        Get-Process 'qemu-system-x86_64' -ErrorAction SilentlyContinue |
            Where-Object { $_.Path -eq $qemu -and $_.MainWindowHandle -ne [IntPtr]::Zero } |
            Select-Object -First 1
    } 'Double-click did not open the QEMU window.'
    $null = Wait-For {
        (Test-Path $log) -and ((Get-Content -Raw $log) -match '\[INFO\] QEMU ready')
    } 'The VM did not complete startup.'
    if (-not (Test-Path (Join-Path $Root 'data/system.qcow2'))) { throw 'VM disk is missing.' }
    if ((Get-Content -Raw $log) -notmatch 'Boot from disk:') { throw 'Disk did not take priority over ISO.' }

    $launcher = Wait-For {
        $window = [KapselWindow]::FindLauncher($app.Id)
        if ($window -ne [IntPtr]::Zero) { $window }
    } "Session controller was not found for Kapsel process $($app.Id)."
    $null = Wait-For { -not [KapselWindow]::IsWindowVisible($launcher) } 'Launcher did not hide after startup.'
    if (-not [KapselWindow]::HasIntegratedTitleBar($vm.MainWindowHandle)) {
        throw 'Session controls were not found in the QEMU window frame.'
    }
    $duplicate = Start-Process -FilePath $program -WorkingDirectory $Root -PassThru
    if (-not $duplicate.WaitForExit(5000)) { throw 'Opening the app again started a second session.' }
    if ([KapselWindow]::IsWindowVisible($launcher)) { throw 'Opening the app again raised the launcher.' }

    if (-not [KapselWindow]::PostMessage($launcher, 0x8002, [IntPtr]::Zero, [IntPtr]::Zero)) {
        throw 'Could not open the session controls.'
    }
    $null = Wait-For { [KapselWindow]::IsWindowVisible($launcher) } 'Session controls did not open.'

    if (-not [KapselWindow]::PostMessage($launcher, 0x0010, [IntPtr]::Zero, [IntPtr]::Zero)) {
        throw 'Could not close the launcher.'
    }
    $null = Wait-For { -not [KapselWindow]::IsWindowVisible($launcher) } 'Launcher stayed visible.'
    $vm.Refresh()
    if ($vm.HasExited) { throw 'Closing the launcher stopped QEMU.' }
    Write-Host 'Verified YAML disk priority, direct QEMU startup, and controls integrated into the QEMU title bar.'
} finally {
    foreach ($path in @($log, $qemuLog)) {
        if (Test-Path $path) { Get-Content $path }
    }
    if ($vm -and -not $vm.HasExited) { Stop-Process -Id $vm.Id -Force }
    if (-not $app.HasExited) { Stop-Process -Id $app.Id -Force }
}
