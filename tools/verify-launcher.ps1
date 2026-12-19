# SPDX-License-Identifier: GPL-3.0-only
# Use a trusted setup from the original build. Never execute a file under inspection.
[CmdletBinding()]
param(
    [ValidateNotNullOrEmpty()][string]$Setup,
    [ValidateNotNullOrEmpty()][string]$Directory
)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

try {
    if (!$Setup) { $Setup=Join-Path $PSScriptRoot '..\outputs\ChatGPTLauncherSetup.exe' }
    if (!$Directory) { $Directory=Join-Path $PSScriptRoot '..\outputs' }
    $reference = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Setup)
    $folder = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Directory)
    if (![IO.File]::Exists($reference)) { throw 'setup' }
    if (!('LauncherReference' -as [type])) {
        Add-Type -TypeDefinition @'
using System;
using System.IO;
using System.Security.Cryptography;
using System.Runtime.InteropServices;

public static class LauncherReference {
    [DllImport("kernel32", CharSet=CharSet.Unicode, ExactSpelling=true)]
    static extern IntPtr LoadLibraryExW(string path, IntPtr file, uint flags);
    [DllImport("kernel32", ExactSpelling=true)]
    static extern IntPtr FindResourceW(IntPtr image, IntPtr id, IntPtr type);
    [DllImport("kernel32")] static extern uint SizeofResource(IntPtr image, IntPtr resource);
    [DllImport("kernel32")] static extern IntPtr LoadResource(IntPtr image, IntPtr resource);
    [DllImport("kernel32")] static extern IntPtr LockResource(IntPtr bytes);
    [DllImport("kernel32")] static extern bool FreeLibrary(IntPtr module);
    // DATAFILE_EXCLUSIVE | IMAGE_RESOURCE. Read both resources from the same image.
    public static string[] Read(string setup) {
        IntPtr module = LoadLibraryExW(setup, IntPtr.Zero, 0x60);
        if (module == IntPtr.Zero) throw new InvalidDataException();
        try {
            return new string[] { Digest(module,101), Digest(module,103) };
        } finally { FreeLibrary(module); }
    }
    static string Digest(IntPtr module, int id) {
        IntPtr resource = FindResourceW(module, new IntPtr(id), new IntPtr(10));
        if (resource == IntPtr.Zero) throw new InvalidDataException();
        uint size = SizeofResource(module,resource);
        if (size == 0 || size > 8*1024*1024) throw new InvalidDataException();
        IntPtr handle = LoadResource(module,resource);
        if (handle == IntPtr.Zero) throw new InvalidDataException();
        IntPtr data = LockResource(handle);
        if (data == IntPtr.Zero) throw new InvalidDataException();
        byte[] bytes = new byte[size];
        Marshal.Copy(data,bytes,0,bytes.Length);
        using (SHA256 sha = SHA256.Create()) {
            return size + "/" + Convert.ToBase64String(sha.ComputeHash(bytes));
        }
    }
    public static string Check(string path, string expected) {
        try {
            using (var stream = File.Open(path, FileMode.Open, FileAccess.Read, FileShare.Read))
            using (SHA256 sha = SHA256.Create()) {
                if (stream.Length == 0 || stream.Length > 8*1024*1024) return "MISMATCH";
                return stream.Length + "/" + Convert.ToBase64String(sha.ComputeHash(stream)) == expected
                    ? "OK" : "MISMATCH";
            }
        } catch (FileNotFoundException) { return "MISSING"; }
          catch (DirectoryNotFoundException) { return "MISSING"; }
          catch (IOException) { return "UNREADABLE"; }
          catch (UnauthorizedAccessException) { return "UNREADABLE"; }
    }
}
'@
    }
    $expected = [LauncherReference]::Read($reference)
} catch {
    Write-Output 'REFERENCE  无法读取对照文件。请指定当初安装时用的可信配置器，确认它包含启动器和通知程序。'
    exit 2
}
$names = 'ChatGPTProxyLauncher.exe','ChatGPTLauncherNotice.exe'
$descriptions = @{
    OK = '文件与配置器内的副本一致。'
    MISSING = '找不到文件。请先确认选对了启动器所在的文件夹。'
    UNREADABLE = '无法读取。请检查读取权限，等占用文件的程序退出后再试。'
    MISMATCH = '文件内容不同。请先确认配置器和文件来自同一次构建。'
}
$failed = $false
for ($i=0; $i -lt $names.Count; $i++) {
    $status = [LauncherReference]::Check([IO.Path]::Combine($folder,$names[$i]),$expected[$i])
    Write-Output ('{0}  {1}  {2}' -f $status,$names[$i],$descriptions[$status])
    if ($status -ne 'OK') { $failed = $true }
}
if ($failed) {
    Write-Output '先别运行有问题的文件。请用可信配置器在空文件夹中重新部署。'
    exit 1
}
exit 0
