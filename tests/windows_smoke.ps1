param([Parameter(Mandatory)][string]$Root)

$ErrorActionPreference = 'Stop'
$Root = (Resolve-Path $Root).Path
$qemu = Join-Path $Root 'runtime/qemu-system-x86_64.exe'
$tabby = Join-Path $Root 'runtime/tabby/Tabby.exe'
$program = Join-Path $Root 'Kapsel.exe'
$config = Join-Path $Root 'kapsel.yml'
$log = Join-Path $Root 'data/logs/kapsel.log'
$qemuLog = Join-Path $Root 'data/logs/qemu.log'
& $qemu --version
if ($LASTEXITCODE -ne 0) { throw "Failed to load $qemu" }
if (-not (Test-Path $tabby)) { throw 'Bundled Tabby is missing.' }

function Wait-For([scriptblock]$Condition, [string]$Failure, [int]$Seconds = 45) {
    $deadline = (Get-Date).AddSeconds($Seconds)
    while ((Get-Date) -lt $deadline) {
        $result = & $Condition
        if ($result) { return $result }
        Start-Sleep -Milliseconds 150
    }
    throw $Failure
}

function Find-Program([string]$Path) {
    $name = [IO.Path]::GetFileNameWithoutExtension($Path)
    Get-Process -Name $name -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq $Path }
}

function Start-Controller([string]$Arguments) {
    $info = [Diagnostics.ProcessStartInfo]::new($program, $Arguments)
    $info.UseShellExecute = $false
    $info.RedirectStandardInput = $true
    $info.RedirectStandardOutput = $true
    [Diagnostics.Process]::Start($info)
}

function Read-Until($Stream, [string]$Pattern) {
    $buffer = [byte[]]::new(4096)
    $output = [Text.StringBuilder]::new()
    $timeout = [Threading.CancellationTokenSource]::new(60000)
    try {
        while ($true) {
            $read = $Stream.ReadAsync($buffer, 0, $buffer.Length, $timeout.Token).GetAwaiter().GetResult()
            if ($read -eq 0) { break }
            $null = $output.Append([Text.Encoding]::ASCII.GetString($buffer, 0, $read))
            if ($output.ToString() -match $Pattern) { return }
        }
    } catch [OperationCanceledException] {
        # Report the guest output below.
    } finally {
        $timeout.Dispose()
    }
    throw "Console did not produce '$Pattern'. Received: $output"
}

function Send-Guest($Stream, [string]$Command) {
    $bytes = [Text.Encoding]::ASCII.GetBytes($Command + "`r")
    $Stream.Write($bytes, 0, $bytes.Length)
    $Stream.Flush()
}

if (-not (Test-Path $config)) { throw 'Default YAML configuration is missing.' }
Add-Content -Path $config -Value 'iso: images/unused-installer.iso'
$pipe = $null
try {
    $launch = Start-Process -FilePath $program -WorkingDirectory $Root -PassThru
    if (-not $launch.WaitForExit(10000) -or $launch.ExitCode -ne 0) {
        throw 'Kapsel did not hand off to Tabby.'
    }
    $windowedTabby = Wait-For {
        Find-Program $tabby | Where-Object { $_.MainWindowHandle -ne [IntPtr]::Zero } |
            Select-Object -First 1
    } 'Tabby did not open a window.'
    $null = Wait-For {
        (Test-Path $log) -and ((Get-Content -Raw $log) -match '\[INFO\] QEMU ready')
    } 'The bundled Tabby profile did not start a VM.'

    $vms = @(Find-Program $qemu)
    if ($vms.Count -ne 1 -or $vms[0].MainWindowHandle -ne [IntPtr]::Zero) {
        throw 'The terminal profile must run one QEMU process without an SDL window.'
    }
    if ((Get-Content -Raw $log) -notmatch 'Boot from disk:') { throw 'Disk did not take priority over ISO.' }
    if (-not (Test-Path (Join-Path $Root 'data/system.qcow2'))) { throw 'VM disk is missing.' }

    $duplicate = Start-Process -FilePath $program -WorkingDirectory $Root -PassThru
    if (-not $duplicate.WaitForExit(10000) -or $duplicate.ExitCode -ne 0) {
        throw 'Opening the app again did not return to Tabby.'
    }
    Start-Sleep -Milliseconds 500
    if (@(Find-Program $qemu).Count -ne 1) { throw 'Opening the app again started another VM.' }

    # QEMU opens its pipes before Debian starts listening for the ACPI power button.
    Start-Sleep -Seconds 30
    if (-not $windowedTabby.CloseMainWindow()) { throw 'Could not close the Tabby window.' }
    if (-not $windowedTabby.WaitForExit(30000)) { throw 'Tabby did not exit.' }
    $null = Wait-For { -not (Find-Program $qemu) } 'Closing Tabby did not stop the VM.' 40
    $null = Wait-For { -not (Find-Program $program) } 'The VM controller stayed alive.'

    $token = [Guid]::NewGuid().ToString('N')
    $controller = Start-Controller "--console $token"
    $pipe = [IO.Pipes.NamedPipeClientStream]::new('.', "kapsel-console-$token",
        [IO.Pipes.PipeDirection]::InOut, [IO.Pipes.PipeOptions]::Asynchronous)
    $pipe.Connect(30000)
    Read-Until $pipe 'root@debian'
    $controller.StandardInput.WriteLine([string](120 * 65536 + 34))
    $controller.StandardInput.Flush()
    Start-Sleep -Milliseconds 750
    Send-Guest $pipe "stty size; printf 'KAPSEL-%s\n' OK"
    Read-Until $pipe '34 120[\s\S]*KAPSEL-OK'
    Send-Guest $pipe 'poweroff'
    if (-not $controller.WaitForExit(40000) -or $controller.ExitCode -ne 0) {
        throw 'The VM did not shut down cleanly.'
    }
    Write-Host 'Verified bundled Tabby startup, disk priority, one VM, console I/O, resize, and shutdown.'
} finally {
    if ($pipe) { $pipe.Dispose() }
    foreach ($path in @($log, $qemuLog)) {
        if (Test-Path $path) { Get-Content $path }
    }
    foreach ($path in @($qemu, $program, $tabby)) {
        Find-Program $path | Stop-Process -Force -ErrorAction SilentlyContinue
    }
}
