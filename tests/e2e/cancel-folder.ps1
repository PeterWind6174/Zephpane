# Interactive Windows session. No network, selection, consent or credentials.
param([Parameter(Mandatory)][string]$HostExe)
$ErrorActionPreference='Stop'
Add-Type @'
using System;
using System.Runtime.InteropServices;
using System.Text;
public static class WorkspaceProbe {
    delegate bool Callback(IntPtr h, IntPtr unused);
    [DllImport("user32.dll")] static extern bool EnumWindows(Callback cb, IntPtr data);
    [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr h, out uint id);
    [DllImport("user32.dll")] static extern IntPtr GetDlgItem(IntPtr h, int id);
    [DllImport("user32.dll")] static extern IntPtr GetWindow(IntPtr h, uint what);
    [DllImport("user32.dll")] static extern bool IsWindowVisible(IntPtr h);
    [DllImport("user32.dll")] static extern bool IsWindowEnabled(IntPtr h);
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] static extern int GetWindowText(IntPtr h, StringBuilder b, int n);
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] static extern IntPtr SendMessageTimeout(IntPtr h, uint msg, IntPtr w, StringBuilder l, uint flags, uint ms, out IntPtr result);
    [DllImport("user32.dll")] static extern bool PostMessage(IntPtr h, uint m, IntPtr w, IntPtr l);
    static bool Owner(IntPtr h, int pid) {
        uint id;
        return h!=IntPtr.Zero && GetWindowThreadProcessId(h,out id)!=0 && id==pid && IsWindowVisible(h);
    }
    public static IntPtr Find(int pid, IntPtr home) {
        IntPtr result=IntPtr.Zero;
        EnumWindows((h,_)=>{
            if (!Owner(h,pid) || !IsWindowEnabled(h)) return true;
            if (home==IntPtr.Zero) {
                foreach (int id in new int[]{301,313,317,320,346,347,348})
                    if (GetDlgItem(h,id)==IntPtr.Zero) return true;
            } else {
                if (!Owner(home,pid) || GetWindow(h,4)!=home || IsWindowEnabled(home)) return true;
                var b=new StringBuilder(128);
                GetWindowText(h,b,b.Capacity);
                var title=b.ToString();
                if (title!="仅本次连接的共享目录" && title!="僅本次連線的共享目錄" && title!="Shared folder for this connection only") return true;
            }
            result=h;
            return false;
        },IntPtr.Zero);
        return result;
    }
    public static bool CheckAndClick(int pid, IntPtr h, int id) {
        if ((id!=346 && id!=320) || Find(pid,IntPtr.Zero)!=h || h==IntPtr.Zero) return false;
        var b=new StringBuilder(64);
        IntPtr n;
        return !IsWindowEnabled(GetDlgItem(h,348))
            && SendMessageTimeout(GetDlgItem(h,347),13,(IntPtr)b.Capacity,b,2,1000,out n)!=IntPtr.Zero
            && b.ToString()=="Exchange" && PostMessage(GetDlgItem(h,id),0xf5,IntPtr.Zero,IntPtr.Zero);
    }
    public static bool Cancel(int pid, IntPtr h) {
        IntPtr picker=Find(pid,h);
        return picker!=IntPtr.Zero && PostMessage(picker,16,IntPtr.Zero,IntPtr.Zero);
    }
}
'@
$exe=(Resolve-Path -LiteralPath $HostExe).Path
$dir=Join-Path ([IO.Path]::GetTempPath()) ("zephpane-picker-"+[guid]::NewGuid())
New-Item -ItemType Directory $dir | Out-Null
$process=Start-Process -PassThru -FilePath $exe -ArgumentList @('--workspace','test-settings') -WorkingDirectory $dir
try {
    function Wait-Workspace([scriptblock]$check) {
        $end=(Get-Date).AddSeconds(9)
        do {
            if ($process.HasExited) { throw 'Workspace exited early' }
            Start-Sleep -Milliseconds 100
            if (& $check) { return }
        } while ((Get-Date) -lt $end)
        throw "Timeout waiting for $check"
    }
    Wait-Workspace { [WorkspaceProbe]::Find($process.Id,[IntPtr]::Zero) -ne [IntPtr]::Zero }
    $workspaceHandle=[WorkspaceProbe]::Find($process.Id,[IntPtr]::Zero)
    if (![WorkspaceProbe]::CheckAndClick($process.Id,$workspaceHandle,346)) { throw 'Unexpected initial workspace state' }
    Wait-Workspace { [WorkspaceProbe]::Cancel($process.Id,$workspaceHandle) }
    Wait-Workspace { [WorkspaceProbe]::Find($process.Id,[IntPtr]::Zero) -eq $workspaceHandle }
    if (![WorkspaceProbe]::CheckAndClick($process.Id,$workspaceHandle,320)) { throw 'Folder changed after cancel' }
    if (!$process.WaitForExit(4000) -or $process.ExitCode -ne 0) { throw 'Workspace did not exit cleanly' }
    Write-Output 'workspace=ok picker=canceled root=Exchange quit=ok'
} finally {
    if (!$process.HasExited) { $process.Kill(); $process.WaitForExit() }
    $settings=Join-Path $dir 'test-settings'
    if (Test-Path -LiteralPath $settings) { [IO.Directory]::Delete($settings) }
    [IO.Directory]::Delete($dir)
}
