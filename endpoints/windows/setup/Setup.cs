// Windows 11 ships the .NET Framework used here. No runtime download or
// network installer. The release tool embeds the matching service bundle.
using Microsoft.Win32;
using System;
using System.Diagnostics;
using System.Drawing;
using System.Drawing.Drawing2D;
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

#if REMOVE_ONLY
[assembly: AssemblyTitle("Zephpane 卸载程序")]
#else
[assembly: AssemblyTitle("Zephpane 安装程序")]
#endif
[assembly: AssemblyProduct("Zephpane")]
[assembly: AssemblyCompany("Zephpane")]

internal static class Installer {
    internal const string App = @"SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\org.zephpane.Zephpane";
    internal const string Finish = @"SOFTWARE\ZephpaneSetup";
    internal const string Build = "@BUILD@";
#if REMOVE_ONLY
    internal static readonly bool RemoveOnly = true;
    const string ManagerHash = "@MANAGER@";
#else
    internal static readonly bool RemoveOnly = false;
    const string ArchiveHash = "@ZIP@";
    const string ScriptHash = "@SETUP@";
#endif

    static string Digest(Stream input) {
        using (var sha = SHA256.Create())
            return BitConverter.ToString(sha.ComputeHash(input)).Replace("-", "");
    }

    // Install only into a fresh administrator-owned directory. Zip members
    // become plain files with inherited permissions, never links.
    static void Extract(string dir) {
#if REMOVE_ONLY
        using (var manager = Assembly.GetExecutingAssembly().GetManifestResourceStream("manager.ps1")) {
            if (manager == null || Digest(manager) != ManagerHash)
                throw new InvalidDataException("卸载文件校验未通过。");
            if (dir == null) return;
            manager.Position = 0;
            using (var output = new FileStream(Path.Combine(dir, "Manage-ZephpaneService.ps1"),
                                                FileMode.CreateNew, FileAccess.Write))
                manager.CopyTo(output);
        }
#else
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
#endif
    }

    internal static void Apply(string operation, IProgress<string> progress = null) {
#if REMOVE_ONLY
        if (operation == "verify") { Extract(null); return; }
        if (operation != "uninstall") throw new InvalidOperationException();
#endif
        var root = Environment.GetFolderPath(Environment.SpecialFolder.ProgramFiles);
        var dir = Path.Combine(root, "Zephpane.Stage." + Guid.NewGuid().ToString("N"));
        var acl = new DirectorySecurity();
        acl.SetSecurityDescriptorSddlForm("O:BAG:BAD:P(A;OICI;FA;;;BA)(A;OICI;FA;;;SY)");
        if (!Path.IsPathRooted(root) || Directory.Exists(dir)) throw new IOException();
        Directory.CreateDirectory(dir, acl);
        try {
            if (progress != null) progress.Report("正在核对安装文件");
            Extract(dir);
            if (progress != null) progress.Report(operation == "uninstall" ? "正在移除应用与后台服务" : "正在配置应用、服务和快捷方式");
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

// Use native focus, keyboard and accessibility behaviour with the shared
// workspace palette. All geometry is in DIPs at the current system DPI.
internal sealed class Wizard : Form {
    enum Page { Install, Manage, Update, Repair, Remove }
    readonly Color ink, blue, muted, panel, border, wash, red, green, heroStart, heroEnd;
    readonly float scale;
    readonly Font small, normal, bold, heading, symbols;
    readonly Bitmap logo;
    readonly Card[] rows = new Card[3];
    readonly ActionButton main, back;
    readonly Switch consent;
    readonly ProgressBar progress = new ProgressBar();
    readonly Label footer = new Label();
    readonly TextBox errors = new TextBox();
    readonly bool installed;
    readonly string current = "";
    string headline, version, failure;
    Page page;
    bool working, finished, failed, returning;
    Choice choice;
    int S(int value) { return (int)Math.Round(value * scale); }
    Rectangle R(int x, int y, int w, int h) { return new Rectangle(S(x), S(y), S(w), S(h)); }
    Font Face(float px, bool strong) {
        return new Font("Microsoft YaHei UI", px * scale, strong ? FontStyle.Bold : FontStyle.Regular, GraphicsUnit.Pixel);
    }
    static Color C(string rgb) { return ColorTranslator.FromHtml("#" + rgb); }
    static GraphicsPath Round(Rectangle r, int radius) {
        var path = new GraphicsPath();
        int d = Math.Min(Math.Min(r.Width, r.Height), 2 * radius);
        path.AddArc(r.Left, r.Top, d, d, 180, 90);
        path.AddArc(r.Right - d, r.Top, d, d, 270, 90);
        path.AddArc(r.Right - d, r.Bottom - d, d, d, 0, 90);
        path.AddArc(r.Left, r.Bottom - d, d, d, 90, 90);
        path.CloseFigure();
        return path;
    }
    static void Fill(Graphics g, Rectangle r, int radius, Color bg, Color line) {
        using (var path = Round(r, radius))
        using (var b = new SolidBrush(bg))
        using (var p = new Pen(line)) {
            g.FillPath(b, path);
            if (line.A != 0) g.DrawPath(p, path);
        }
    }
    static void Write(Graphics g, string text, Font font, Rectangle r, Color color, bool middle) {
        TextRenderer.DrawText(g, text, font, r, color, TextFormatFlags.VerticalCenter |
            TextFormatFlags.NoPadding | TextFormatFlags.NoPrefix | TextFormatFlags.SingleLine |
            TextFormatFlags.EndEllipsis | (middle ? TextFormatFlags.HorizontalCenter : TextFormatFlags.Left));
    }
    class ActionButton : Button {
        protected readonly Wizard ui;
        protected bool hovering;
        public bool primary, danger;
        public ActionButton(Wizard form) {
            ui = form;
            Font = ui.bold; BackColor = ui.panel; ForeColor = ui.ink;
            FlatStyle = FlatStyle.Flat;
            Cursor = Cursors.Hand;
            DoubleBuffered = true;
            SetStyle(ControlStyles.ResizeRedraw, true);
            ui.Controls.Add(this);
        }
        protected override void OnMouseEnter(EventArgs e) { base.OnMouseEnter(e); hovering = true; Invalidate(); }
        protected override void OnMouseLeave(EventArgs e) { base.OnMouseLeave(e); hovering = false; Invalidate(); }
        protected override void OnPaint(PaintEventArgs e) {
            var g = e.Graphics;
            g.SmoothingMode = SmoothingMode.AntiAlias;
            var r = Rectangle.Inflate(ClientRectangle,-2,-2);
            var tone = danger ? ui.red : ui.blue;
            var color = primary ? (Enabled ? tone : ui.muted) : hovering ? ui.wash : ui.panel;
            if (Enabled && primary && hovering && !SystemInformation.HighContrast)
                color = Color.FromArgb(tone.R * 9 / 10, tone.G * 9 / 10, tone.B * 9 / 10);
            Fill(g,r,ui.S(9),color,primary ? color : ui.border);
            Write(g,Text,Font,r,primary ? Color.White : ui.ink,true);
            if (Focused && ShowFocusCues) ControlPaint.DrawFocusRectangle(g,Rectangle.Inflate(r,-5,-5));
        }
    }
    sealed class Card : ActionButton {
        public string glyph, caption;
        public Color tone;
        public Action proceed;
        public Card(Wizard form) : base(form) {}
        public void ShowInfo(string icon, string title, string description, Color color, Action action) {
            Text = title; caption = description; glyph = icon; tone = color;
            proceed = action; Enabled = TabStop = action != null;
            AccessibleRole = Enabled ? AccessibleRole.PushButton : AccessibleRole.StaticText;
            AccessibleName = title; AccessibleDescription = description;
            Cursor = Enabled ? Cursors.Hand : Cursors.Default;
            Visible = true; Invalidate();
        }
        protected override void OnClick(EventArgs e) {
            if (proceed != null && !ui.working) proceed();
        }
        protected override void OnPaint(PaintEventArgs e) {
            Graphics g = e.Graphics;
            g.SmoothingMode = SmoothingMode.AntiAlias;
            var area = Rectangle.Inflate(ClientRectangle,-2,-2);
            if (Enabled) Fill(g,area,ui.S(12),hovering ? ui.wash : ui.panel,
                              Focused && ShowFocusCues ? ui.blue : ui.border);
            var tile = ui.R(11,14,36,36);
            Fill(g,tile,ui.S(10),ui.wash,Color.Transparent);
            Write(g,glyph,ui.symbols,tile,tone,true);
            Write(g,Text,ui.bold,ui.R(60,9,Enabled ? 398 : 433,22),ui.ink,false);
            Write(g,caption,ui.small,ui.R(60,32,Enabled ? 412 : 442,22),ui.muted,false);
            if (Enabled) Write(g,"\uE76C",ui.symbols,ui.R(477,16,28,32),ui.muted,true);
        }
    }
    sealed class Switch : CheckBox {
        readonly Wizard ui;
        public Switch(Wizard form) {
            ui = form; Cursor = Cursors.Hand; DoubleBuffered = true;
            Text = "允许本机被控"; AccessibleName = Text;
            ui.Controls.Add(this);
        }
        protected override void OnPaint(PaintEventArgs e) {
            var g = e.Graphics; g.SmoothingMode = SmoothingMode.AntiAlias;
            var r = ui.R(0,0,508,64);
            Write(g,Text,ui.bold,ui.R(10,9,390,22),ui.ink,false);
            Write(g,AccessibleDescription,ui.small,ui.R(10,33,405,22),ui.muted,false);
            Fill(g,ui.R(452,20,41,24),ui.S(12),Checked ? ui.blue : ui.border,Color.Transparent);
            g.FillEllipse(Brushes.White,ui.R(Checked ? 471 : 454,22,20,20));
            if (Focused && ShowFocusCues) ControlPaint.DrawFocusRectangle(g,Rectangle.Inflate(r,-3,-3));
        }
        protected override void OnCheckedChanged(EventArgs e) { base.OnCheckedChanged(e); Invalidate(); }
    }

    public Wizard() {
        using (var g = Graphics.FromHwnd(IntPtr.Zero)) {
            Rectangle room = Screen.PrimaryScreen.WorkingArea;
            scale = Math.Max(.75f,Math.Min(g.DpiX / 96f,Math.Min((room.Width-24)/566f,(room.Height-65)/456f)));
        }
        bool dark = false;
        try {
            dark = (int)Registry.GetValue(@"HKEY_CURRENT_USER\Software\Microsoft\Windows\CurrentVersion\Themes\Personalize",
                                          "AppsUseLightTheme",1) == 0;
        } catch (Exception) { }
        ink = C(dark ? "EDF3FF" : "192638"); muted = C(dark ? "B3C0D3" : "53657C");
        panel = C(dark ? "202734" : "FFFFFF"); border = C(dark ? "364152" : "DEE5EE");
        wash = C(dark ? "1F3B60" : "EAF2FE"); blue = C("0969E8");
        red = C(dark ? "C44353" : "C43648"); green = C(dark ? "56DDB7" : "118665");
        heroStart = C(dark ? "254565" : "E3F0FF"); heroEnd = C(dark ? "1E343C" : "E3F8F7");
        if (SystemInformation.HighContrast) {
            ink = muted = SystemColors.WindowText; panel = wash = heroStart = heroEnd = SystemColors.Window;
            blue = SystemColors.Highlight; green = red = border = ink;
        }
        small = Face(12.7f,false); bold = Face(14,true); normal = Face(14,false); heading = Face(24,true);
        symbols = new Font("Segoe MDL2 Assets",17*scale,GraphicsUnit.Pixel);
        AutoScaleMode = AutoScaleMode.None; Font = normal;
        BackColor = panel; ForeColor = ink; DoubleBuffered = true;
        ClientSize = new Size(S(566),S(456));
        StartPosition = FormStartPosition.CenterScreen;
        FormBorderStyle = FormBorderStyle.FixedDialog; MaximizeBox = false;
        Icon = Icon.ExtractAssociatedIcon(Application.ExecutablePath) ?? SystemIcons.Application;
        using (var image = Assembly.GetExecutingAssembly().GetManifestResourceStream("brand.ico")) {
            if (image == null) logo = Icon.ToBitmap();
            else using (var large = new Icon(image,256,256)) logo = large.ToBitmap();
        }
        using (var registered = Registry.LocalMachine.OpenSubKey(Installer.App)) {
            installed = registered != null;
            if (installed) current = Convert.ToString(registered.GetValue("DisplayVersion",""));
        }
        for (int i=0;i<3;i++) { rows[i] = new Card(this); rows[i].Bounds = R(24,144+i*73,518,64); }
        consent = new Switch(this); consent.Bounds = R(24,226,518,64);
        progress.Bounds = R(36,244,494,6); progress.Style = ProgressBarStyle.Marquee;
        AddControl(progress,3);
        errors.ReadOnly = errors.Multiline = true;
        errors.BackColor = wash; errors.ForeColor = ink; errors.Font = small;
        errors.ScrollBars = ScrollBars.Vertical; errors.AccessibleName = "错误详情"; errors.Bounds = R(34,216,498,134);
        AddControl(errors,4);
        footer.Bounds = R(32,393,260,54); footer.Font = small; footer.ForeColor = muted;
        footer.TextAlign = ContentAlignment.MiddleLeft; AddControl(footer,7);
        back = new ActionButton(this) { Bounds = R(302,400,88,40), TabIndex = 5 };
        main = new ActionButton(this) { Bounds = R(398,400,140,40), TabIndex = 6, primary = true };
        CancelButton = back;
        back.Click += delegate { if (!working && returning && !finished) ShowPage(Page.Manage); else Close(); };
        main.Click += async delegate {
            if (working) return;
            if (finished) await Complete();
            else if (page == Page.Manage) Close();
            else await Run();
        };
        FormClosing += (s,e) => { if (working) e.Cancel = true; };
        ShowPage(Installer.RemoveOnly ? Page.Remove : installed ? Page.Manage : Page.Install);
        if (Installer.RemoveOnly && !installed) {
            FinishPage(true,false);
            Row(0,"\uE73E","没有检测到已安装的 Zephpane","此次未更改任何文件。",green,null);
        }
    }
    void AddControl(Control c, int index) { c.TabIndex = index; Controls.Add(c); }
    protected override void Dispose(bool disposing) {
        if (disposing) {
            if (choice != null) { choice.Dispose(); choice = null; }
            foreach (var face in new [] { small,normal,bold,heading,symbols }) if (face != null) face.Dispose();
            if (logo != null) logo.Dispose();
        }
        base.Dispose(disposing);
    }

    protected override void OnPaint(PaintEventArgs e) {
        base.OnPaint(e);
        var g = e.Graphics; g.SmoothingMode = SmoothingMode.AntiAlias;
        var band = R(0,0,566,128);
        using (var grad = new LinearGradientBrush(band,heroStart,heroEnd,18f)) g.FillRectangle(grad,band);
        var state = g.Save(); g.SetClip(band);
        using (var line = new Pen(Color.FromArgb(108,Color.White),scale)) {
            g.DrawEllipse(line,R(374,-10,148,148)); g.DrawEllipse(line,R(339,-45,218,218));
        }
        g.Restore(state);
        g.InterpolationMode = InterpolationMode.HighQualityBicubic;
        g.DrawImage(logo,R(414,30,68,68));
        var badge = R(461,75,29,29);
        Fill(g,badge,S(15),finished ? green : panel,panel);
        Write(g,failed ? "\uE7BA" : finished ? "\uE73E" : page == Page.Remove ? "\uE74D" :
              page == Page.Repair ? "\uE90F" : page == Page.Manage ? "\uE713" :
              page == Page.Update ? "\uE74A" : "\uE896",symbols,badge,
              finished ? Color.White : failed || page == Page.Remove ? red : blue,true);
        Write(g,"Windows  ·  x64",small,R(32,17,320,21),muted,false);
        Write(g,headline,heading,R(31,41,368,38),ink,false);
        Write(g,version,small,R(32,84,363,24),muted,false);
        using (var p = new Pen(border)) g.DrawLine(p,0,S(383),Width,S(383));
    }


    void Row(int index, string symbol, string title, string description, Color tone, Action action) {
        rows[index].ShowInfo(symbol,title,description,tone,action);
    }
    void Header(string text) {
        headline = text;
        AccessibleName = text;
        version = (page == Page.Remove || page == Page.Manage) && installed ? current :
            installed && current != Installer.Build && !finished ? current + "   →   " + Installer.Build : Installer.Build;
        AccessibleDescription = "Windows x64 · " + version;
        Invalidate();
    }
    string Verb() {
        switch (page) {
        case Page.Manage: return "维护";
        case Page.Update: return "升级";
        case Page.Remove: return "卸载";
        case Page.Repair: return "修复";
        default: return "安装";
        }
    }
    void ResetContent() {
        foreach (var row in rows) { row.Visible = false; row.proceed = null; }
        consent.Visible = consent.Enabled = consent.Checked = false;
        errors.Visible = progress.Visible = false;
    }
    void ShowPage(Page next) {
        ResetContent();
        page = next; finished = failed = false;
        returning = installed && !Installer.RemoveOnly && page != Page.Manage;
        Text = "Zephpane " + Verb() + "程序";
        Header((page == Page.Manage ? "管理" : Verb()) + " Zephpane");
        footer.Text = page == Page.Install ? "仅在此电脑上安装" : "保留个人设置与文件";
        back.Text = returning ? "返回" : "取消";
        back.Visible = page != Page.Manage;
        main.danger = page == Page.Remove;
        main.Text = main.danger ? "确认卸载" : page == Page.Update ? "立即升级" : Verb();
        AcceptButton = main.danger ? null : main;
        CancelButton = page == Page.Manage ? main : back;
        main.DialogResult = back.DialogResult = DialogResult.None;
        switch (page) {
        case Page.Install:
            Row(0,"\uE8B7","安装到此电脑",Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ProgramFiles),"Zephpane"),blue,null);
            Row(1,"\uE737","添加应用与后台服务","创建开始菜单入口，注册随 Windows 启动的后台服务。",blue,null);
            Row(2,"\uE72E","由你决定何时允许接入","默认关闭被控。仅为本地子网配置专用和公用网络规则。",green,null);
            break;
        case Page.Manage:
            main.Text = "关闭";
            if (Installer.Build == current) {
                Row(0,"\uE73E","已安装此版本",current,green,null);
                Row(1,"\uE90F","修复安装","核对现有文件并恢复接入规则、快捷方式和工作台。",blue,() => ShowPage(Page.Repair));
            } else {
                Row(0,"\uE74A","更新至此版本",Installer.Build + "   ·   查看更新选项",blue,() => ShowPage(Page.Update));
                Row(1,"\uE90F","修复当前版本","请使用与当前安装版本相同的安装包进行修复。",muted,null);
            }
            Row(2,"\uE74D","卸载 Zephpane","查看卸载范围和保留内容。",red,() => ShowPage(Page.Remove));
            break;
        case Page.Update:
            Row(0,"\uE8F1","替换应用与后台服务","使用当前安装包中的版本，保留上一版用于回退。",blue,null);
            Row(1,"\uE73E","保留设备与个人设置","继续使用已配对设备，无需重新配对。",green,null);
            Row(2,"\uE7BA","请先保存工作","更新期间会断开当前共享并中止传输。",red,null);
            break;
        case Page.Repair:
            Row(0,"\uE8F1","检查现有安装","核对版本和文件完整性，不覆盖已被改动的文件。",blue,null);
            Row(1,"\uE90F","修复快捷方式和接入规则","重新配置 Zephpane 的开始菜单入口及防火墙规则。",blue,null);
            Row(2,"\uE777","重新启动服务","会断开当前共享。保留配对、个人设置和接收文件。",green,null);
            break;
        case Page.Remove:
            Row(0,"\uE711","结束远程连接","当前会话和正在进行的传输将停止，请先保存工作。",red,null);
            Row(1,"\uE74D","移除应用与后台服务","同时移除开始菜单入口和 Zephpane 的防火墙规则。",red,null);
            Row(2,"\uE8B7","保留个人文件","个人设置、配对记录、接收目录和本机文档将保留。",green,null);
            break;
        }
        if (main.danger) back.Select();
        else if (page == Page.Manage) rows[current == Installer.Build ? 1 : 0].Select();
        else main.Select();
        main.Invalidate();
    }
    void Working(bool value) {
        working = progress.Visible = value;
        main.Enabled = back.Enabled = !value;
        UseWaitCursor = value;
        if (value) { AcceptButton = CancelButton = null; back.Visible = false; main.Text = "处理中…"; }
    }
    void Report(string phase) {
        if (working && !failed && !finished)
            Row(0,"\uE777",phase,"请保持窗口打开，完成后会自动显示结果。",blue,null);
    }
    async Task Run() {
        if (page == Page.Manage || (Installer.RemoveOnly && page != Page.Remove)) return;
        bool remove = page == Page.Remove;
        ResetContent(); failed = false; Working(true);
        Header("正在" + Verb() + " Zephpane");
        footer.Text = "请稍候";
        Report("正在准备" + Verb() + "文件");
        var progressText = new Progress<string>(Report);
        try {
            if (!remove) choice = new Choice();
            await Task.Run(() => Installer.Apply(remove ? "uninstall" : "install",progressText));
            if (!remove) Report("正在等待工作台启动");
            bool ready = remove || await Task.Run(() => choice.Ready());
            FinishPage(remove,ready);
        } catch (Exception ex) {
            if (choice != null) { choice.Dispose(); choice = null; }
            Failure(ex.Message);
        } finally {
            Working(false);
            if (failed && main.danger) back.Focus(); else main.Focus();
        }
    }
    void Failure(string message) {
        ResetContent(); failed = true; Header("操作未完成");
        failure = message ?? "";
        bool portable = failure.IndexOf("Quit the other Zephpane",StringComparison.OrdinalIgnoreCase) >= 0;
        Row(0,"\uE7BA",portable ? "便携版正在运行" : "Windows 未能完成" + Verb(),
            portable ? "请先从系统托盘退出便携版 Zephpane，再重试。" : "请检查应用和服务状态，或在主界面打开「连接体检」。",red,null);
        Row(1,"\uE737","个人文件仍保留","重试不会清空配对记录、个人设置或接收目录。",blue,null);
        Row(2,"\uE946","查看错误详情","展开本次操作的错误信息。",blue,delegate {
            rows[1].Visible = rows[2].Visible = false;
            errors.Text = failure; errors.Visible = true;
            errors.Focus(); errors.Select(0,0);
        });
        back.Visible = true; back.Text = returning ? "返回" : "关闭";
        main.Text = page == Page.Remove ? "重试卸载" : "重试";
        footer.Text = "检查后可以重试";
        AcceptButton = main.danger ? null : main; CancelButton = back; back.DialogResult = DialogResult.None;
    }
    void FinishPage(bool remove, bool ready) {
        ResetContent(); finished = true; failed = false;
        Header(remove ? "卸载完成" : Verb() + "完成");
        Row(0,ready ? "\uE73E" : "\uE946",remove ? "Zephpane 已卸载" : ready ? "Zephpane 已就绪" : "工作台尚未就绪",
            remove ? "应用与后台服务已移除。个人设置与文件已保留。" :
            ready ? "可从开始菜单打开 Zephpane，登录账号或配对附近的设备。" :
                "请从开始菜单打开 Zephpane，在「设备」中确认接入状态。",ready ? green : blue,null);
        consent.Visible = !remove && page != Page.Repair;
        consent.Enabled = !remove && page != Page.Repair && ready;
        consent.AccessibleDescription = !ready ? "工作台就绪后可在设备页开启。" :
            installed ? "勾选可立即开启。未勾选将保留原有设置。" : "默认关闭，也可以稍后在设备页开启。";
        if (!remove && page == Page.Repair)
            Row(1,"\uE90F","已核对应用组件","接入偏好和已配对的设备已保留。",blue,null);
        main.Text = "完成"; main.danger = false; back.Visible = false;
        footer.Text = "可以关闭此窗口"; AcceptButton = main; CancelButton = null;
        main.Invalidate();
    }
    internal void VerifyPages() {
        foreach (Page kind in new[] {Page.Install,Page.Manage,Page.Update,Page.Repair,Page.Remove}) {
            ShowPage(kind);
            if (finished || consent.Checked || String.IsNullOrEmpty(main.Text) ||
                (kind == Page.Remove && AcceptButton != null))
                throw new InvalidOperationException("页面初始化失败。");
            Failure("Quit the other Zephpane workspace from the tray before installing.");
            if (!failed || main.Text.Length == 0 || rows[2].proceed == null)
                throw new InvalidOperationException("无法显示失败详情。");
            FinishPage(kind == Page.Remove,true);
            if (consent.Checked || consent.Enabled != (kind != Page.Remove && kind != Page.Repair) ||
                !finished || AcceptButton != main)
                throw new InvalidOperationException("完成页的接入选项异常。");
            FinishPage(kind == Page.Remove,false);
            if (consent.Enabled || consent.Checked)
                throw new InvalidOperationException("工作台尚未准备好，不能开启接入。");
        }
    }
    async Task Complete() {
        if (choice != null && consent.Enabled && consent.Checked) {
            consent.Visible = false; Working(true);
            bool applied = false;
            try { applied = await Task.Run(() => choice.Enable()); }
            catch (Exception) { applied = false; }
            finally { Working(false); }
            if (!applied) {
                Row(1,"\uE946","尚未确认接入状态","请在 Zephpane 的「设备」页核对开关。",red,null);
                main.Text = "关闭"; consent.Enabled = false; main.Focus();
                return;
            }
        }
        Close();
    }
}
