# SPDX-License-Identifier: GPL-3.0-only
param([string]$Setup = (Join-Path (Split-Path $PSScriptRoot) 'outputs\ChatGPTLauncherSetup.exe'))
$ErrorActionPreference = 'Stop'
$exe = (Resolve-Path -LiteralPath $Setup).Path
$work = Join-Path (Split-Path $PSScriptRoot) 'work'
$root = Join-Path $work ("mcp-proxy test-" + [Guid]::NewGuid().ToString('N'))
$null = [IO.Directory]::CreateDirectory($root)
$config = Join-Path $root 'config.toml'
$utf8 = [Text.UTF8Encoding]::new($false)
function Invoke-ProxyCheck([int]$Expected, [string[]]$Options) {
    $start = [Diagnostics.ProcessStartInfo]::new($exe)
    $start.UseShellExecute = $false
    $start.CreateNoWindow = $true
    $start.EnvironmentVariables['CODEX_HOME'] = $root
    $start.Arguments = '--mcp-proxy ' + ($Options -join ' ')
    $p = [Diagnostics.Process]::Start($start)
    try {
        if (!$p.WaitForExit(10000)) { throw 'setup timeout' }
        if ($p.ExitCode -ne $Expected) { throw "$Options expected $Expected got $($p.ExitCode)" }
    } finally { $p.Dispose() }
}
function Assert-ProxyTest([bool]$Condition, [string]$Message) {
    if (!$Condition) { throw $Message }
}
function Write-ProxyFixture([string]$Data) { [IO.File]::WriteAllText($config,$Data,$utf8) }
function Read-ProxyFixture { [IO.File]::ReadAllText($config,$utf8) }
$original = @'
# keep this comment
[mcp_servers."sample.a"]
command = 'node'
env_vars = ["BASE", { name = "HTTPS_PROXY", source = "local" }] # keep me
[mcp_servers.plain]
command = "python"
[mcp_servers.plain.env]
HOME = 'keep'
[mcp_servers.explicit]
command = "python"
env = { https_proxy = "http://127.0.0.1:1234" }
[mcp_servers.off]
command = "test"
enabled = false
[mcp_servers.remote]
url = "https://invalid.invalid/mcp"
[mcp_servers.nested]
command = "app"
environment_id = "external"
'@
$original = $original.Replace("$([char]13)$([char]10)",[string][char]10).Replace([string][char]10,"$([char]13)$([char]10)")
Write-ProxyFixture $original
Invoke-ProxyCheck 21 @('restore')
Invoke-ProxyCheck 20 @('enable','--other')
Invoke-ProxyCheck 10 @('check')
Invoke-ProxyCheck 23 @('enable','--meetings')
Assert-ProxyTest ((Read-ProxyFixture) -ceq $original) 'check or failure wrote to disk'
Invoke-ProxyCheck 0 @('enable')
$active = Read-ProxyFixture
Assert-ProxyTest ($active.Contains('# keep me') -and $active.Contains("HOME = 'keep'")) 'lost unrelated settings'
Assert-ProxyTest (([regex]::Matches($active,'NODE_USE_ENV_PROXY')).Count -eq 2) 'wrong server selection'
Assert-ProxyTest (([regex]::Matches($active,'"HTTPS_PROXY"')).Count -eq 2) 'duplicate proxy variable'
Assert-ProxyTest ($active -notmatch '(?<!\r)\n') 'changed CRLF'
$backup = @(Get-ChildItem -LiteralPath $root -Filter 'config.toml.launcher-*.bak')
Assert-ProxyTest ($backup.Count -eq 1 -and [IO.File]::ReadAllText($backup[0].FullName,$utf8) -ceq $original) 'backup mismatch'
[IO.File]::AppendAllText($backup[0].FullName,'# edit',$utf8)
Invoke-ProxyCheck 21 @('restore')
Assert-ProxyTest ((Read-ProxyFixture) -ceq $active) 'restored a changed backup'
[IO.File]::WriteAllText($backup[0].FullName,$original,$utf8)
Invoke-ProxyCheck 0 @('check')
Invoke-ProxyCheck 0 @('enable')
Assert-ProxyTest ((Read-ProxyFixture) -ceq $active) 'not idempotent'
Write-ProxyFixture ($active + '# new change')
Invoke-ProxyCheck 0 @('check')
Assert-ProxyTest ((Read-ProxyFixture) -ceq ($active + '# new change')) 'check changed the file'
Invoke-ProxyCheck 0 @('restore')
Assert-ProxyTest ((Read-ProxyFixture).EndsWith('# new change')) 'lost external change'
Assert-ProxyTest (!(Read-ProxyFixture).Contains('NODE_USE_ENV_PROXY')) 'did not remove owned variables'
Write-ProxyFixture ($active.Replace('"NODE_USE_ENV_PROXY"', '"OTHER"'))
Invoke-ProxyCheck 21 @('restore')
Assert-ProxyTest ((Read-ProxyFixture).Contains('"OTHER"')) 'overwrote conflicting local change'
Write-ProxyFixture $active
Invoke-ProxyCheck 0 @('restore')
Assert-ProxyTest ((Read-ProxyFixture) -ceq $original) 'restore did not preserve all original bytes'
Write-ProxyFixture '[mcp_servers.bad'
Invoke-ProxyCheck 22 @('enable')
Write-ProxyFixture $original
$package = Join-Path $root 'plugins\cache\openai-curated-remote\chatgpt-meetings\1.2.3'
$files = @{
    '.codex-plugin/plugin.json' = '{"name":"chatgpt-meetings","version":"1.2.3","mcpServers":"./.mcp.json"}'
    '.mcp.json' = '{"mcpServers":{"chatgpt-meetings":{"command":"./scripts/launch_meetings_mcp","cwd":".","args":["./scripts/start_bundled_meetings_mcp.mjs","--profile","production"],"env_vars":["CODEX_HOME"],"startup_timeout_sec":35}}}'
    'scripts/launch_meetings_mcp.cmd' = 'exit /b 99'
    'scripts/start_bundled_meetings_mcp.mjs' = 'fixture'
    'scripts/start_meetings_mcp.mjs' = 'fixture'
    'scripts/meetings_mcp_entrypoint.py' = 'fixture'
    'scripts/meetings_api_client_transport.py' = 'fixture'
}
$entries = foreach ($name in $files.Keys) {
    $file = Join-Path $package $name
    $null = [IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($file))
    [IO.File]::WriteAllText($file,$files[$name],$utf8)
    @{path = $name; sha256 = (Get-FileHash -LiteralPath $file).Hash.ToLowerInvariant()}
}
[IO.File]::WriteAllText((Join-Path $package 'integrity.json'), (ConvertTo-Json -Depth 5 -InputObject @{files=$entries}), $utf8)
Write-ProxyFixture ($original + "`r`n[mcp_servers.chatgpt-meetings]`r`ncommand = 'own-program'")
Invoke-ProxyCheck 23 @('enable','--meetings')
Write-ProxyFixture ($original + "`r`n[plugins.'chatgpt-meetings@openai-curated-remote']`r`nenabled = false")
Invoke-ProxyCheck 23 @('enable','--meetings')
Write-ProxyFixture $original
Invoke-ProxyCheck 10 @('check','--meetings')
$inline = "mcp_servers = { sample = { command = 'node' } }"
Write-ProxyFixture $inline
Invoke-ProxyCheck 0 @('enable','--meetings')
$inlineActive = Read-ProxyFixture
Assert-ProxyTest ($inlineActive.Contains('chatgpt-meetings') -and $inlineActive.Contains('NODE_USE_ENV_PROXY')) 'missing inline proxy settings'
Invoke-ProxyCheck 0 @('check')
Invoke-ProxyCheck 0 @('check','--meetings')
Invoke-ProxyCheck 0 @('restore')
Assert-ProxyTest ((Read-ProxyFixture) -ceq $inline) 'inline config changed after restore'
Write-ProxyFixture $original
Invoke-ProxyCheck 0 @('enable','--meetings')
$active = Read-ProxyFixture
Assert-ProxyTest ($active.Contains('[mcp_servers.chatgpt-meetings]') -and $active.Contains('"CODEX_HOME", "HTTPS_PROXY", "NO_PROXY"')) 'incorrect Meetings declaration'
Invoke-ProxyCheck 0 @('check','--meetings')
Write-ProxyFixture ($active.Replace('launch_meetings_mcp.cmd', 'custom.cmd'))
Invoke-ProxyCheck 21 @('check','--meetings')
Invoke-ProxyCheck 21 @('restore')
Assert-ProxyTest ((Read-ProxyFixture).Contains('custom.cmd')) 'overwrote modified Meetings'
# A desktop update refreshed a command and reset both local variable lists.
$marker = $active.Substring(0, $active.IndexOf("`n", [StringComparison]::Ordinal) + 1)
$updated = $original.Replace("command = 'node'", "command = 'new-node'") + "`r`n"
$meetingStart = $active.IndexOf('[mcp_servers.chatgpt-meetings]', [StringComparison]::Ordinal)
$refreshed = $marker + $updated + "`r`n" + $active.Substring($meetingStart)
Write-ProxyFixture $refreshed
Invoke-ProxyCheck 10 @('check')
Invoke-ProxyCheck 10 @('check','--meetings')
Assert-ProxyTest ((Read-ProxyFixture) -ceq $refreshed) 'update check changed config'
Invoke-ProxyCheck 0 @('enable')
Invoke-ProxyCheck 0 @('check','--meetings')
Invoke-ProxyCheck 0 @('restore')
Assert-ProxyTest ((Read-ProxyFixture) -ceq $updated) 'restore lost the updated runtime or retained proxy edits'
Write-ProxyFixture $active
Invoke-ProxyCheck 0 @('enable')
Assert-ProxyTest ((Read-ProxyFixture) -ceq $active) 'local-only enable removed Meetings'
[IO.File]::AppendAllText((Join-Path $package '.mcp.json'),' ',$utf8)
Invoke-ProxyCheck 0 @('check')
Invoke-ProxyCheck 0 @('enable')
Assert-ProxyTest ((Read-ProxyFixture) -ceq $active) 'local-only operation changed an existing override'
Invoke-ProxyCheck 23 @('enable','--meetings')
Assert-ProxyTest ((Read-ProxyFixture) -ceq $active) 'changed settings on plugin mismatch'
Invoke-ProxyCheck 0 @('restore')
Assert-ProxyTest ((Read-ProxyFixture) -ceq $original) 'could not restore without plugin'
Write-Output 'PASS isolated MCP proxy selection, preservation, backup, conflict, restore, Meetings manifest validation'
