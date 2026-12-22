// Windows 11 ships the .NET Framework used here. No runtime download or
// network installer. The release tool embeds the matching service bundle.
using Microsoft.Win32;
using System;
using System.Diagnostics;
using System.Drawing;
using System.IO;
using System.IO.Compression;
using System.Reflection;
using System.Security.AccessControl;
using System.Security.Cryptography;
using System.Security.Principal;
using System.Text;
using System.Threading;
using System.Threading.Tasks;
using System.Windows.Forms;

[assembly: AssemblyTitle("Zephpane 安装程序")]
[assembly: AssemblyProduct("Zephpane")]
[assembly: AssemblyCompany("Zephpane")]

internal static class Installer {
    internal const string App = @"SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\org.zephpane.Zephpane";
    internal const string Finish = @"SOFTWARE\ZephpaneSetup";
    internal const string Build = "@BUILD@";
    const string ArchiveHash = "@ZIP@";
    const string ScriptHash = "@SETUP@";

    static string Digest(Stream input) {
        using (var sha = SHA256.Create())
            return BitConverter.ToString(sha.ComputeHash(input)).Replace("-", "");
    }

    // Install only into a fresh administrator-owned directory. Zip members
    // become plain files with inherited permissions, never links.
    static void Extract(string dir) {
        using (var stream = Assembly.GetExecutingAssembly().GetManifestResourceStream("payload.zip")) {
            if (stream == null || Digest(stream) != ArchiveHash)
                throw new InvalidDataException("安装包不完整，请重新获取。");
            stream.Position = 0;
            using (var zip = new ZipArchive(stream, ZipArchiveMode.Read)) {
                long left = 1024L * 1024 * 1024;
                if (zip.Entries.Count > 5000) throw new InvalidDataException();
                foreach (var entry in zip.Entries) {
                    var item = entry.FullName.Replace('/', '\\');
                    if (String.IsNullOrEmpty(item) || Path.IsPathRooted(item) ||
                        item.Contains(":") || item.Contains("..") ||
                        !Path.GetFullPath(Path.Combine(dir, item)).StartsWith(dir + "\\", StringComparison.OrdinalIgnoreCase))
                        throw new InvalidDataException("压缩包路径有误。");
                    if ((left -= entry.Length) < 0) throw new InvalidDataException();
                    var dest = Path.Combine(dir, item);
                    if (item.EndsWith("\\")) { Directory.CreateDirectory(dest); continue; }
                    Directory.CreateDirectory(Path.GetDirectoryName(dest));
                    entry.ExtractToFile(dest, false);
                }
            }
        }
        using (var setup = File.OpenRead(Path.Combine(dir, "Setup-ZephpaneService.ps1")))
            if (Digest(setup) != ScriptHash) throw new InvalidDataException("安装文件校验未通过。");
    }

    internal static void Apply(string operation) {
        var root = Environment.GetFolderPath(Environment.SpecialFolder.ProgramFiles);
        var dir = Path.Combine(root, "Zephpane.Stage." + Guid.NewGuid().ToString("N"));
        var acl = new DirectorySecurity();
        acl.SetSecurityDescriptorSddlForm("O:BAG:BAD:P(A;OICI;FA;;;BA)(A;OICI;FA;;;SY)");
        if (!Path.IsPathRooted(root) || Directory.Exists(dir)) throw new IOException();
        Directory.CreateDirectory(dir, acl);
        try {
            Extract(dir);
            var script = operation == "uninstall" ? "Manage-ZephpaneService.ps1" : "Setup-ZephpaneService.ps1";
            var options = operation == "verify" ? "" : operation == "uninstall" ? " -Action Uninstall" :
                " -Install -Wizard -ExpectedOwner " + WindowsIdentity.GetCurrent().User.Value;
            var start = new ProcessStartInfo(Path.Combine(Environment.SystemDirectory,
                    @"WindowsPowerShell\v1.0\powershell.exe"),
                    "-NoLogo -NoProfile -NonInteractive -File \"" + Path.Combine(dir,script) + "\"" + options);
            start.WorkingDirectory = dir;
            start.CreateNoWindow = true;
            start.UseShellExecute = false;
            start.RedirectStandardOutput = start.RedirectStandardError = true;
            // Do not consider binaries or Qt plugins from the download folder.
            start.EnvironmentVariables["PATH"] = Environment.SystemDirectory + ";" +
                Environment.GetFolderPath(Environment.SpecialFolder.Windows) + ";" +
                Path.GetDirectoryName(start.FileName);
            start.EnvironmentVariables.Remove("PSModulePath");
            var messages = new StringBuilder();
            using (var proc = new Process()) {
                proc.StartInfo = start;
                proc.OutputDataReceived += delegate { };
                proc.ErrorDataReceived += delegate(object sender, DataReceivedEventArgs evt) {
                    if (evt.Data != null && messages.Length < 1024) messages.AppendLine(evt.Data);
                };
                proc.Start();
                proc.BeginOutputReadLine();
                proc.BeginErrorReadLine();
                proc.WaitForExit();
                if (proc.ExitCode != 0) throw new InvalidOperationException(
                    messages.Length == 0 ? "Windows 未能完成操作，请检查应用及服务状态。" : messages.ToString());
            }
        } finally {
            Directory.Delete(dir, true);
        }
    }
    [STAThread]
    public static int Main(string[] args) {
        bool verify = args.Length == 1 && args[0] == "--verify";
        try {
            if ((!verify && args.Length != 0) || !Environment.Is64BitProcess) return 2;
            Application.EnableVisualStyles();
            Application.SetCompatibleTextRenderingDefault(false);
            using (var wizard = new Wizard()) {
                if (verify) {
                    // Initialize the real controls without opening any window,
                    // writing the finish choice or starting the service.
                    wizard.VerifyPages();
                    Apply("verify");
                } else Application.Run(wizard);
            }
            return 0;
        } catch (Exception ex) {
            if (verify) Console.Error.WriteLine(ex.Message);
            else MessageBox.Show(ex.Message, "Zephpane", MessageBoxButtons.OK, MessageBoxIcon.Error);
            return 1;
        }
    }
}

// No executable path or arbitrary command ever enters the finish-page
// handshake. Only the current interactive workspace reads this short-lived
// machine marker. The event is an acknowledgement, not authorization.
internal sealed class Choice : IDisposable {
    readonly RegistryKey key;
    EventWaitHandle acknowledged;
    readonly string id = Guid.NewGuid().ToString("N");
    public Choice() {
        key = Registry.LocalMachine.CreateSubKey(Installer.Finish,
            RegistryKeyPermissionCheck.ReadWriteSubTree, RegistryOptions.Volatile);
        key.SetValue("Choice", 0);
        key.SetValue("Build", Installer.Build);
        key.SetValue("Session", Process.GetCurrentProcess().SessionId);
        key.SetValue("Created", DateTimeOffset.UtcNow.ToUnixTimeSeconds(), RegistryValueKind.QWord);
        key.SetValue("Id", id);
    }
    public bool Ready() {
        // The workspace owns the acknowledgement object. A normal user never
        // needs to modify a kernel object owned by the elevated installer.
        var timer = Stopwatch.StartNew();
        while (timer.ElapsedMilliseconds < 8500) {
            if (EventWaitHandle.TryOpenExisting(@"Local\Zephpane.Setup." + id,
                                                EventWaitHandleRights.Synchronize, out acknowledged))
                return acknowledged.WaitOne(500);
            Thread.Sleep(120);
        }
        return false;
    }
    public bool Enable() {
        if (acknowledged == null || (string)key.GetValue("Id") != id) return false;
        key.SetValue("Choice", 1);
        return acknowledged.WaitOne(6000);
    }
    public void Dispose() {
        try {
            if ((string)key.GetValue("Id") == id) {
                foreach (var name in new []{"Choice","Id","Build","Session","Created"})
                    key.DeleteValue(name, false);
                if (key.SubKeyCount == 0 && key.ValueCount == 0)
                    Registry.LocalMachine.DeleteSubKey(Installer.Finish, false);
            }
        } finally {
            if (acknowledged != null) acknowledged.Dispose();
            key.Dispose();
        }
    }
}

internal sealed class Wizard : Form {
    readonly Label title = new Label(), detail = new Label(), version = new Label();
    readonly Button main = new Button(), other = new Button(), close = new Button();
    readonly CheckBox consent = new CheckBox();
    readonly ProgressBar progress = new ProgressBar();
    readonly bool installed;
    bool busy, finished;
    Choice choice;
    readonly Color ink = Color.FromArgb(25,37,56), blue = Color.FromArgb(35,97,222);

    void Place(Control c, int x, int y, int w, int h, string text) {
        c.SetBounds(x,y,w,h);
        c.Text = text;
        c.ForeColor = ink;
        c.BackColor = Color.White;
        Controls.Add(c);
    }
    void ActionButton(Button b, int x, int w, string text, bool primary) {
        Place(b,x,293,w,38,text);
        b.FlatStyle = FlatStyle.Flat;
        b.FlatAppearance.BorderColor = primary ? blue : Color.FromArgb(217,226,239);
        b.BackColor = primary ? blue : Color.White;
        b.ForeColor = primary ? Color.White : ink;
        b.Cursor = Cursors.Hand;
    }

    public Wizard() {
        Text = "Zephpane";
        Font = new Font("Microsoft YaHei UI", 10f);
        Icon = Icon.ExtractAssociatedIcon(Application.ExecutablePath);
        AutoScaleDimensions = new SizeF(96,96);
        AutoScaleMode = AutoScaleMode.Dpi;
        BackColor = Color.White;
        ClientSize = new Size(560,358);
        StartPosition = FormStartPosition.CenterScreen;
        FormBorderStyle = FormBorderStyle.FixedDialog;
        MinimizeBox = MaximizeBox = false;
        string current = "";
        using (var registered = Registry.LocalMachine.OpenSubKey(Installer.App)) {
            installed = registered != null;
            if (installed) current = registered.GetValue("DisplayVersion", "").ToString();
        }
        var mark = new PictureBox { Image = new Icon(Icon, 48,48).ToBitmap(),
                                    SizeMode = PictureBoxSizeMode.Zoom };
        Place(mark,30,26,46,46,"");
        Place(title,90,30,435,39,installed ? "管理 Zephpane" : "安装 Zephpane");
        title.Font = new Font(Font.FontFamily, 17f, FontStyle.Bold);
        Place(version,32,93,500,25, (installed ? current + "  →  " : "") + Installer.Build);
        version.ForeColor = Color.FromArgb(86,104,130);
        Place(detail,32,130,495,86,(installed ? "升级会断开当前共享，保留已配对设备，可回退到上一版。" :
            "安装到此电脑，添加开始菜单入口，并注册开机服务。") +
            "\r\n允许本地子网通过专用和公用网络的防火墙。\r\n安装后默认关闭接入，可在完成页选择开启。");
        Place(consent,32,222,492,34,"安装后立即开启「允许本机被控」");
        consent.Visible = consent.Checked = false;
        progress.SetBounds(32,239,496,5);
        progress.Style = ProgressBarStyle.Marquee;
        progress.Visible = false;
        Controls.Add(progress);
        ActionButton(other,32,102,"卸载",false);
        other.Visible = installed;
        ActionButton(close,298,92,"取消",false);
        ActionButton(main,402,126,installed ? (current == Installer.Build ? "修复" : "升级") : "安装",true);
        AcceptButton = main;
        CancelButton = close;
        main.Click += async delegate { if (finished) await Complete(); else await Run(false); };
        other.Click += async delegate {
            if (MessageBox.Show("移除应用、服务、开始菜单入口和本应用的防火墙规则？\n个人设置及接收的文件会保留。",
                    "卸载 Zephpane", MessageBoxButtons.YesNo, MessageBoxIcon.Question,
                    MessageBoxDefaultButton.Button2) == DialogResult.Yes)
                await Run(true);
        };
        close.Click += delegate { Close(); };
        FormClosing += (s,e) => { if (busy) e.Cancel = true; };
        FormClosed += (s,e) => { if (choice != null) choice.Dispose(); };
    }
    void Working(bool value) {
        busy = progress.Visible = value;
        main.Enabled = close.Enabled = other.Enabled = !value;
        UseWaitCursor = value;
    }
    async Task Run(bool remove) {
        Working(true);
        title.Text = remove ? "正在卸载" : installed ? "正在更新" : "正在安装";
        detail.Text = "正在核对文件和服务状态，请稍候…";
        try {
            if (!remove) choice = new Choice();
            await Task.Run(() => Installer.Apply(remove ? "uninstall" : "install"));
            bool ready = remove || await Task.Run(() => choice.Ready());
            FinishPage(remove, ready);
            Activate();
            BringToFront();
            main.Focus();
        } catch (Exception ex) {
            if (choice != null) { choice.Dispose(); choice = null; }
            title.Text = "操作未完成";
            detail.Text = "如有便携版在运行，请先从托盘退出，再重试。\r\n如需帮助，请在主界面打开「连接体检」。";
            MessageBox.Show(ex.Message, Text, MessageBoxButtons.OK, MessageBoxIcon.Warning);
            main.Text = remove ? "安装或升级" : "重试";
        } finally { Working(false); }
    }
    void FinishPage(bool remove, bool ready) {
        finished = true;
        title.Text = remove ? "卸载完成" : "安装完成";
        detail.Text = remove ? "应用与后台服务已移除，个人文件和设置已保留。" :
            "可以在开始菜单打开 Zephpane。\r\n只有开启接入后，已获授权的设备才能直接连接。\r\n随时可在「设备」页更改。";
        consent.Checked = false;
        consent.Visible = !remove;
        consent.Enabled = !remove && ready;
        if (!remove && !ready) detail.Text = "还没有收到工作台的回应。请在开始菜单打开 Zephpane，在「设备」页确认接入开关。";
        main.Text = "完成";
        other.Visible = close.Visible = false;
    }
    internal void VerifyPages() {
        if (finished || consent.Checked || String.IsNullOrEmpty(main.Text))
            throw new InvalidOperationException("安装页面初始化失败。");
        FinishPage(false, true);
        if (!finished || consent.Checked || !consent.Enabled || AcceptButton != main)
            throw new InvalidOperationException("安装完成页的接入选项异常。");
        FinishPage(false, false);
        if (consent.Enabled || consent.Checked)
            throw new InvalidOperationException("工作台尚未准备好，不能开启接入。");
        FinishPage(true, true);
        if (consent.Enabled) throw new InvalidOperationException("卸载页不应开启接入。");
    }
    async Task Complete() {
        if (choice != null && consent.Checked) {
            consent.Visible = false;
            Working(true);
            bool applied = false;
            try { applied = await Task.Run(() => choice.Enable()); }
            catch (Exception) { applied = false; }
            finally { Working(false); }
            if (!applied) MessageBox.Show("尚未确认接入状态。请在 Zephpane「设备」页核对开关。",
                                         Text, MessageBoxButtons.OK, MessageBoxIcon.Information);
        }
        Close();
    }
}
