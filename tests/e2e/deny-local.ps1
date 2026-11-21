# Run in the interactive Windows desktop. The companion viewer must already be listening.
param([Parameter(Mandatory)][string]$HostExe,[Parameter(Mandatory)][string]$MacAddress)
$ErrorActionPreference='Stop'
Add-Type @'
using System;
using System.Runtime.InteropServices;
using System.Text;
public class ZephpaneDeny {
    public delegate bool Window(IntPtr hwnd, IntPtr data);
    [DllImport("user32.dll")] static extern bool EnumWindows(Window cb, IntPtr data);
    [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr h,out uint id);
    [DllImport("user32.dll",CharSet=CharSet.Unicode)] static extern int GetWindowText(IntPtr h,StringBuilder s,int n);
    [DllImport("user32.dll")] static extern IntPtr GetDlgItem(IntPtr h,int id);
    [DllImport("user32.dll")] static extern bool PostMessage(IntPtr h,uint m,IntPtr w,IntPtr l);
    public static bool Refuse(int pid) {
        bool refused=false;
        EnumWindows((h,_)=>{
            uint id;GetWindowThreadProcessId(h,out id);
            if (id!=pid) return true;
            var title=new StringBuilder(128);GetWindowText(h,title,128);
            if (!title.ToString().StartsWith("Zephpane") || GetDlgItem(h,7)==IntPtr.Zero) return true;
            // IDNO in the new test process's consent dialog.
            refused=PostMessage(h,0x0111,(IntPtr)7,IntPtr.Zero);
            return !refused;
        },IntPtr.Zero);
        return refused;
    }
}
'@
$dir=Join-Path ([IO.Path]::GetTempPath()) ("zephpane-deny-"+[guid]::NewGuid())
New-Item -ItemType Directory $dir|Out-Null
$exe=(Resolve-Path $HostExe).Path
$process=Start-Process -PassThru -FilePath $exe -ArgumentList ("dial@"+$MacAddress) -WorkingDirectory $dir
try {
    $deadline=(Get-Date).AddSeconds(30)
    do {
        if ($process.HasExited) { throw "Host exited before its consent dialog" }
        Start-Sleep -Milliseconds 200
        $refused=[ZephpaneDeny]::Refuse($process.Id)
    } until ($refused -or (Get-Date) -gt $deadline)
    if (!$refused -or !$process.WaitForExit(6000) -or $process.ExitCode -ne 0) { throw 'Host did not exit on denial' }
    Write-Output 'Production host displayed consent; IDNO ended session.'
} finally {
    if (!$process.HasExited) { $process.Kill(); $process.WaitForExit() }
    if(Test-Path "$dir/device-id.txt"){[IO.File]::Delete("$dir/device-id.txt")}
    [IO.Directory]::Delete($dir)
}
