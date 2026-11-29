param(
    [Parameter(Mandatory)][string]$DriverPath,
    [Parameter(Mandatory)][string]$ExePath
)

$ErrorActionPreference = "Stop"

$inputText = "dot entrypoint stdin"
$id = [guid]::NewGuid().ToString()
$scratch = Join-Path ([IO.Path]::GetTempPath()) "dot_entrypoint_$id"
$cmdlinePath = Join-Path $scratch "cmdline_$id.txt"
$framePath = Join-Path $scratch "frame_$id.txt"
$initPath = Join-Path $scratch "init_$id.lua"
$outputPath = Join-Path $scratch "buffer_$id.txt"

function Invoke-Entrypoint {
    param(
        [string[]]$Arguments,
        [string]$InputText = "",
        [string]$Path
    )

    $started = $false
    $process = [Diagnostics.Process]::new()
    $startInfo = [Diagnostics.ProcessStartInfo]::new($Path)
    foreach ($argument in $Arguments) {
        $startInfo.ArgumentList.Add($argument)
    }
    $startInfo.CreateNoWindow = $true
    $startInfo.Environment["DOT_BOOT_PROFILE"] = "1"
    [void]$startInfo.Environment.Remove("DOT_BOOT_PROFILE_FILE")
    $startInfo.Environment["DOT_PROFILE_PAINT"] = "1"
    $startInfo.Environment["DOT_TEST_CMDLINE"] = $cmdlinePath
    $startInfo.Environment["DOT_TEST_FRAME"] = $framePath
    $startInfo.Environment["DOT_TEST_OUTPUT"] = $outputPath
    $startInfo.Environment["QML_DISABLE_DISK_CACHE"] = "1"
    $startInfo.Environment["QT_FORCE_STDERR_LOGGING"] = "1"
    $startInfo.Environment["QT_LOGGING_RULES"] = "default.debug=true"
    $startInfo.Environment["QT_MESSAGE_PATTERN"] = "%{message}"
    $startInfo.Environment["QT_QPA_PLATFORM"] = "minimal"
    $startInfo.Environment["QT_QUICK_BACKEND"] = "software"
    foreach ($name in @("XDG_CACHE_HOME", "XDG_CONFIG_HOME", "XDG_DATA_HOME", "XDG_STATE_HOME")) {
        $startInfo.Environment[$name] = $scratch
    }
    $startInfo.RedirectStandardError = $true
    $startInfo.RedirectStandardInput = $true
    $startInfo.RedirectStandardOutput = $true
    $startInfo.UseShellExecute = $false
    $startInfo.WorkingDirectory = $scratch
    $process.StartInfo = $startInfo
    try {
        $started = $process.Start()
        if (-not $started) { throw "Could not start '$Path'." }
        $lineTask = $process.StandardError.ReadLineAsync()
        $stderr = [Text.StringBuilder]::new()
        $stdoutTask = $process.StandardOutput.ReadToEndAsync()
        $watch = [Diagnostics.Stopwatch]::StartNew()
        $process.StandardInput.Write($InputText)
        $process.StandardInput.Close()
        while ($true) {
            if ($watch.Elapsed -gt [TimeSpan]::FromSeconds(45)) {
                if (-not $process.HasExited) {
                    $process.Kill($true)
                    $process.WaitForExit()
                }
                [void]$stderr.AppendLine($lineTask.GetAwaiter().GetResult())
                [void]$stderr.Append($process.StandardError.ReadToEnd())
                $observed = if (Test-Path -LiteralPath $outputPath) {
                    [IO.File]::ReadAllText($outputPath)
                } else { "<no buffer sample>" }
                throw "Entrypoint timed out: '$Path'. Observed buffer: '$observed'.`n$stderr"
            }
            if (-not $lineTask.Wait(50)) { continue }
            $line = $lineTask.GetAwaiter().GetResult()
            if ($null -eq $line) {
                if ($process.WaitForExit(50)) { break }
                continue
            }
            [void]$stderr.AppendLine($line)
            if ($line -match "^\[boot\] first frame swapped ") {
                [IO.File]::WriteAllText($framePath, "ready")
            }
            $lineTask = $process.StandardError.ReadLineAsync()
        }
        $stdout = $stdoutTask.GetAwaiter().GetResult()
        if ($process.ExitCode -ne 0) {
            throw "Entrypoint exited with $($process.ExitCode):`n$stderr"
        }
        return [pscustomobject]@{ Stderr = $stderr.ToString(); Stdout = $stdout }
    } finally {
        if ($started -and -not $process.HasExited) {
            $process.Kill($true)
            $process.WaitForExit()
        }
        $process.Dispose()
    }
}

if (Test-Path -LiteralPath $scratch) { throw "Test directory already exists: '$scratch'." }
[IO.Directory]::CreateDirectory($scratch) | Out-Null
try {
    [IO.File]::WriteAllText($initPath, @"
vim.opt.swapfile = false
vim.opt.guifont = "Consolas:h12"
local function ui()
  return vim.api.nvim_list_uis()[1]
end
local attach_state
vim.api.nvim_create_autocmd("UIEnter", { once = true, callback = function()
  attach_state = { tostring(ui().ext_cmdline), tostring(ui().ext_popupmenu) }
end })
-- Records which g: names dot's startup globals read looks up. dot answers channel
-- messages in order, so once it replies to dot_test_sync it has applied that snapshot.
local looked_up = {}
local sync_state
local g_meta = getmetatable(vim.g)
local g_index = g_meta.__index
g_meta.__index = function(t, k)
  looked_up[k] = true
  if k == "dot_rounded_highlights" and sync_state == nil then
    sync_state = false
    vim.schedule(function()
      local ok, err = pcall(vim.rpcrequest, ui().chan, "dot_test_sync")
      local message = ok and "<no error>" or tostring(err):gsub("%s+", " ")
      sync_state = {
        tostring(ui().ext_cmdline),
        tostring(not ok and message:find("Unsupported RPC method: dot_test_sync", 1, true) ~= nil),
        message,
      }
    end)
  end
  if type(g_index) == "function" then return g_index(t, k) end
  return g_index[k]
end
local previous
local timer = vim.uv.new_timer()
timer:start(50, 50, vim.schedule_wrap(function()
  if vim.fn.filereadable(vim.env.DOT_TEST_FRAME) ~= 1 then return end
  local lines = vim.api.nvim_buf_get_lines(0, 0, -1, false)
  local text = table.concat(lines, "\n")
  if text ~= previous then
    vim.fn.writefile(lines, vim.env.DOT_TEST_OUTPUT)
    previous = text
  end
  if text == "$inputText" and attach_state and sync_state then
    timer:stop()
    timer:close()
    vim.fn.writefile({
      "attach=" .. attach_state[1] .. "," .. attach_state[2],
      "after_sync=" .. sync_state[1],
      "sync_rejected=" .. sync_state[2],
      "looked_up=" .. tostring(looked_up.dot_rounded_highlights == true) .. "," ..
        tostring(looked_up.dot_ext_cmdline == true),
      "sync_error=" .. sync_state[3],
    }, vim.env.DOT_TEST_CMDLINE)
    vim.cmd("qa!")
  end
end))
"@.Replace("`r`n", "`n"))

    $help = Invoke-Entrypoint -Path $ExePath -Arguments @("--help")
    if ($help.Stdout -notmatch "^Usage: dot " -or $help.Stdout -notmatch "--dot-rounded_highlights" -or
        $help.Stdout -match "--dot-ext_cmdline") {
        throw "The executable did not print the expected dot help: $($help.Stdout)"
    }
    $rounded = "--dot-rounded_highlights=ErrorMsg"
    $expected = @("attach=true,false", "after_sync=true", "sync_rejected=true", "looked_up=true,false")
    foreach ($case in @(
        @{ Args = @(); Name = "plain launch" }
        @{ Args = @($rounded, "--dot-ext_cmdline"); Name = "--dot-ext_cmdline" }
        @{ Args = @($rounded, "--dot-ext_cmdline=false"); Name = "--dot-ext_cmdline=false" }
        @{ Args = @($rounded, "--cmd", "let g:dot_ext_cmdline = v:false"); Name = "g:dot_ext_cmdline" }
    )) {
        $arguments = @("--clean", "-u", $initPath) + $case.Args + "-"
        $run = Invoke-Entrypoint -Path $DriverPath -Arguments $arguments -InputText $inputText
        if ($run.Stdout -notmatch "(?m)^application=dot\r?$" -or
            $run.Stdout -notmatch "(?m)^organization=dot\r?$") {
            throw "Unexpected application identity: $($run.Stdout)"
        }
        if ($run.Stderr -notmatch "dot paint: [0-9]+ us") {
            throw "The paint profiling path did not run: $($run.Stderr)"
        }
        if ([IO.File]::ReadAllText($outputPath).TrimEnd() -ne $inputText) {
            throw "Neovim did not receive the redirected stdin."
        }
        $states = [IO.File]::ReadAllLines($cmdlinePath)
        if (Compare-Object $expected ($states | Select-Object -First $expected.Count) -SyncWindow 0) {
            throw "$($case.Name): expected '$($expected -join "; ")', got '$($states -join "; ")'."
        }
        Remove-Item -LiteralPath $cmdlinePath, $framePath, $outputPath
    }
    Write-Host "PASS: dot help, identity, first frame, paint profiling, stdin and ext_cmdline attach."
} finally {
    Remove-Item -LiteralPath $scratch -Recurse -Force
}
