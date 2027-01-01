// Puts Pocket Post Office on a PC, and takes it off again. No admin rights, and nothing outside its own folder except shortcuts,
// its line in Windows' list of apps and, when asked, the folder's place on the PATH.
// The same code makes both programs: with a payload inside it installs, without one it uninstalls.
//   /S no window   /D=folder   /noshortcuts also leaves Windows' list of apps alone   /desktop   /path   /open
using System;
using System.Collections.Generic;
using System.ComponentModel;
using System.Diagnostics;
using System.Drawing;
using System.IO;
using System.IO.Compression;
using System.Linq;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;
using System.Windows.Forms;
using Microsoft.Win32;

[assembly: AssemblyTitle("Pocket Post")]
[assembly: AssemblyProduct("Pocket Post")]
[assembly: AssemblyCompany("WillowToy")]

class Oops : Exception { public Oops(string s) : base(s) { } }

static class Work
{
    public const string List = "installed.txt";
    static string Apps = @"Software\Microsoft\Windows\CurrentVersion\Uninstall\PocketPost", Env = "Environment", Links;
    // The tests use stand-ins for the shortcuts and the registry, so they never touch the real ones.
    public static void Pretend(string links) { Links = links; Apps = @"Software\PocketPostSetupTest\App"; Env = @"Software\PocketPostSetupTest\Environment"; }
    public static string Folder = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), @"Programs\Pocket Post");
    public static bool Shortcuts = true, Desktop, OnPath;

    public static Stream Inside(string name) { return Assembly.GetExecutingAssembly().GetManifestResourceStream(name); }
    static string Start { get { return Path.Combine(Links ?? Environment.GetFolderPath(Environment.SpecialFolder.Programs), "Pocket Post Office.lnk"); } }
    static string OnDesktop { get { return Path.Combine(Links == null ? Environment.GetFolderPath(Environment.SpecialFolder.DesktopDirectory) : Links + "-desktop", "Pocket Post Office.lnk"); } }

    // A name from a list or a zip, as a full path that is certain to be inside the folder.
    static string At(string name)
    {
        string root = Path.GetFullPath(Folder).TrimEnd('\\') + "\\", full = Path.GetFullPath(Path.Combine(root, name.Replace('/', '\\')));
        if (name.Length == 0 || name.Contains(":") || !full.StartsWith(root, StringComparison.OrdinalIgnoreCase)) throw new Oops("There is a file name in the list that isn't safe: " + name);
        return full;
    }

    static string[] Installed()
    {
        string f = Path.Combine(Folder, List);
        return File.Exists(f) ? File.ReadAllLines(f, Encoding.UTF8).Where(x => x.Length > 0).ToArray() : null;
    }

    // Windows won't let a running program's file be opened for writing.
    public static bool Busy()
    {
        foreach (string n in new[] { @"python\python.exe", @"python\pythonw.exe" })
        {
            string f = Path.Combine(Folder, n);
            if (!File.Exists(f)) continue;
            try { using (File.Open(f, FileMode.Open, FileAccess.ReadWrite, FileShare.None)) { } }
            catch (IOException) { return true; }
            catch (UnauthorizedAccessException) { return true; }
        }
        return false;
    }

    public static void Install(Action<int> progress)
    {
        string[] old = Installed();
        if (old == null && Directory.Exists(Folder) && Directory.EnumerateFileSystemEntries(Folder).Any())
            throw new Oops("There is already something else in this folder, so nothing was changed:\n" + Folder);
        if (Busy()) throw new Oops("Pocket Post is open. Close its window, and any Claude chats that use it, then try again.");
        using (var zip = new ZipArchive(Inside("payload.zip"), ZipArchiveMode.Read))
        {
            var files = zip.Entries.Where(e => !e.FullName.EndsWith("/")).ToList();
            foreach (var e in files) At(e.FullName);
            Directory.CreateDirectory(Folder);
            // Written first, so that even a half-finished install can be removed or repaired.
            var names = files.Select(e => e.FullName).ToList();
            File.WriteAllLines(Path.Combine(Folder, List), names.Union(old ?? new string[0]), new UTF8Encoding(false));
            int n = 0;
            foreach (var e in files)
            {
                string to = At(e.FullName), part = to + ".new";
                Directory.CreateDirectory(Path.GetDirectoryName(to));
                using (Stream a = e.Open(), b = File.Create(part)) a.CopyTo(b);
                if (File.Exists(to)) File.Delete(to);
                File.Move(part, to);
                progress(++n * 100 / files.Count);
            }
            var now = new HashSet<string>(names, StringComparer.OrdinalIgnoreCase);
            foreach (string gone in (old ?? new string[0]).Where(x => !now.Contains(x))) File.Delete(At(gone));
            File.WriteAllLines(Path.Combine(Folder, List), names, new UTF8Encoding(false));
        }
        if (!Shortcuts) return;
        Link(Start);
        if (Desktop) Link(OnDesktop);
        using (var k = Registry.CurrentUser.CreateSubKey(Apps))
        {
            string un = "\"" + Path.Combine(Folder, "Uninstall.exe") + "\"";
            k.SetValue("DisplayName", "Pocket Post Office"); k.SetValue("Publisher", "WillowToy"); k.SetValue("InstallLocation", Folder);
            k.SetValue("DisplayIcon", Path.Combine(Folder, "Uninstall.exe")); k.SetValue("UninstallString", un); k.SetValue("QuietUninstallString", un + " /S");
            k.SetValue("NoModify", 1); k.SetValue("NoRepair", 1);
            k.SetValue("EstimatedSize", (int)(new DirectoryInfo(Folder).EnumerateFiles("*", SearchOption.AllDirectories).Sum(f => f.Length) / 1024));
        }
        if (OnPath) SetPath(true);
    }

    public static void Open()
    {
        Process.Start(new ProcessStartInfo(Path.Combine(Folder, @"python\pythonw.exe"), "\"" + Path.Combine(Folder, @"pc\office.py") + "\"") { UseShellExecute = false, WorkingDirectory = Folder });
    }

    static void Link(string at)
    {
        dynamic shell = Activator.CreateInstance(Type.GetTypeFromProgID("WScript.Shell"));
        dynamic l = shell.CreateShortcut(at);
        l.TargetPath = Path.Combine(Folder, @"python\pythonw.exe"); l.Arguments = "\"" + Path.Combine(Folder, @"pc\office.py") + "\"";
        l.WorkingDirectory = Folder; l.IconLocation = Path.Combine(Folder, "Uninstall.exe") + ",0"; l.Description = "Send games and files to your 3DS"; l.Save();
    }

    static bool Ours(string link)
    {
        if (!File.Exists(link)) return false;
        dynamic shell = Activator.CreateInstance(Type.GetTypeFromProgID("WScript.Shell"));
        return string.Equals((string)shell.CreateShortcut(link).TargetPath, Path.Combine(Folder, @"python\pythonw.exe"), StringComparison.OrdinalIgnoreCase);
    }

    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    static extern IntPtr SendMessageTimeout(IntPtr h, uint m, IntPtr w, string l, uint f, uint t, out IntPtr r);

    // Only ever adds or removes our own folder. Everything else on the PATH stays exactly as it was written.
    static void SetPath(bool on)
    {
        using (var k = Registry.CurrentUser.OpenSubKey(Env, true))
        {
            if (k == null) return;
            string was = (string)k.GetValue("Path", "", RegistryValueOptions.DoNotExpandEnvironmentNames);
            var kind = was == "" ? RegistryValueKind.ExpandString : k.GetValueKind("Path");
            var parts = was.Split(';').ToList();
            bool has = parts.Any(x => string.Equals(x.TrimEnd('\\'), Folder, StringComparison.OrdinalIgnoreCase));
            if (has == on) return;
            string now = on ? (was == "" || was.EndsWith(";") ? was : was + ";") + Folder : string.Join(";", parts.Where(x => !string.Equals(x.TrimEnd('\\'), Folder, StringComparison.OrdinalIgnoreCase)));
            k.SetValue("Path", now, kind);
        }
        if (Links != null) return;
        IntPtr r; SendMessageTimeout((IntPtr)0xffff, 0x1A, IntPtr.Zero, "Environment", 2, 2000, out r);
    }

    public static void Uninstall(Action<int> progress)
    {
        string[] files = Installed();
        if (files == null) throw new Oops("This folder has no list of what was installed, so nothing was removed:\n" + Folder);
        if (Busy()) throw new Oops("Pocket Post is open. Close its window, and any Claude chats that use it, then try again.");
        string me = Path.Combine(Folder, "Uninstall.exe"); var folders = new HashSet<string>(StringComparer.OrdinalIgnoreCase); int n = 0;
        var all = files.Select(At).ToList();        // checks every name before the first one goes
        string cache = Path.Combine(Folder, @"pc\__pycache__");
        if (Directory.Exists(cache)) { all.AddRange(Directory.GetFiles(cache, "*.pyc")); folders.Add(cache); }
        foreach (string f in all)
        {
            for (string d = Path.GetDirectoryName(f); d.Length > Folder.Length; d = Path.GetDirectoryName(d)) folders.Add(d);
            if (!string.Equals(f, me, StringComparison.OrdinalIgnoreCase)) File.Delete(f);
            progress(++n * 100 / all.Count);
        }
        foreach (string d in folders.OrderByDescending(x => x.Length)) if (Directory.Exists(d) && !Directory.EnumerateFileSystemEntries(d).Any()) Directory.Delete(d);
        foreach (string l in new[] { Start, OnDesktop }) if (Ours(l)) File.Delete(l);
        using (var k = Registry.CurrentUser.OpenSubKey(Apps))
            if (k != null && string.Equals(k.GetValue("InstallLocation") as string, Folder, StringComparison.OrdinalIgnoreCase)) Registry.CurrentUser.DeleteSubKeyTree(Apps, false);
        SetPath(false);
        File.Delete(Path.Combine(Folder, List));
        // This program can't delete itself while it runs. rmdir only removes the folder if it's empty.
        Process.Start(new ProcessStartInfo("cmd.exe", "/c \"ping -n 3 127.0.0.1 >nul & del /q \"" + me + "\" & rmdir \"" + Folder + "\"\"") { CreateNoWindow = true, UseShellExecute = false, WorkingDirectory = Path.GetTempPath() });
    }
}

class Window : Form
{
    readonly bool install; readonly Button go = new Button(), no = new Button(); readonly Label say = new Label(); readonly ProgressBar bar = new ProgressBar();
    readonly CheckBox desk = new CheckBox(), path = new CheckBox(); bool done;
    static readonly Color Cream = Color.FromArgb(255, 246, 227), Ink = Color.FromArgb(43, 33, 69), Green = Color.FromArgb(37, 115, 105);

    public Window(bool install)
    {
        this.install = install; Text = install ? "Set up Pocket Post" : "Remove Pocket Post"; Font = new Font("Segoe UI", 10f); BackColor = Cream; ForeColor = Ink;
        AutoScaleDimensions = new SizeF(96, 96); AutoScaleMode = AutoScaleMode.Dpi; ClientSize = new Size(480, 400); FormBorderStyle = FormBorderStyle.FixedDialog; MaximizeBox = false; StartPosition = FormStartPosition.CenterScreen;
        Icon = Icon.ExtractAssociatedIcon(Application.ExecutablePath);
        var pic = new PictureBox { Image = Image.FromStream(Work.Inside("top.png")), SizeMode = PictureBoxSizeMode.StretchImage, Bounds = new Rectangle(0, 0, 480, 140) };
        var title = new Label { Text = install ? "Pocket Post Office" : "Remove Pocket Post?", Font = new Font("Segoe UI Semibold", 16f), Bounds = new Rectangle(20, 152, 440, 34) };
        say.Bounds = new Rectangle(22, 190, 436, 72);
        say.Text = install ? "Sends games and files to your 3DS over Wi-Fi. It brings everything it needs, and it's only for your Windows account.\n" + Work.Folder
                           : "Your pairing, settings and anything you copied off your 3DS stay on this PC. Nothing changes on the 3DS.";
        desk.Text = "Put it on the desktop too"; desk.Bounds = new Rectangle(24, 266, 436, 26); desk.Checked = true;
        path.Text = "Let me type pocketpost in a terminal (for build scripts)"; path.Bounds = new Rectangle(24, 294, 436, 26);
        desk.Visible = path.Visible = install;
        bar.Bounds = new Rectangle(24, 290, 432, 14); bar.Visible = false;
        go.Text = install ? "Install" : "Remove"; go.Bounds = new Rectangle(340, 346, 120, 38); go.BackColor = Green; go.ForeColor = Color.White; go.FlatStyle = FlatStyle.Flat; go.FlatAppearance.BorderSize = 0;
        no.Text = "Cancel"; no.Bounds = new Rectangle(228, 346, 100, 38); no.FlatStyle = FlatStyle.Flat; no.BackColor = Color.White;
        Controls.AddRange(new Control[] { pic, title, say, desk, path, bar, go, no }); AcceptButton = go; CancelButton = no;
        no.Click += delegate { Close(); };
        go.Click += delegate
        {
            if (done) { if (install) Work.Open(); Close(); return; }
            Work.Desktop = desk.Checked; Work.OnPath = path.Checked; desk.Visible = path.Visible = false; bar.Visible = true; go.Enabled = no.Enabled = ControlBox = false;
            say.Text = install ? "Unpacking" : "Removing";
            var w = new BackgroundWorker { WorkerReportsProgress = true };
            w.DoWork += delegate { if (install) Work.Install(w.ReportProgress); else Work.Uninstall(w.ReportProgress); };
            w.ProgressChanged += (s, e) => bar.Value = e.ProgressPercentage;
            w.RunWorkerCompleted += (s, e) =>
            {
                go.Enabled = no.Enabled = ControlBox = true; bar.Visible = false;
                if (e.Error != null) { say.Text = e.Error is Oops ? e.Error.Message : "That didn't work: " + e.Error.Message; go.Text = "Try again"; desk.Visible = path.Visible = install; return; }
                done = true; no.Visible = false; go.Text = install ? "Open it" : "Close";
                say.Text = install ? "All set. Open Pocket Post on your 3DS, then type its six digits here to pair them." : "Pocket Post is off this PC.";
            };
            w.RunWorkerAsync();
        };
    }
    protected override void OnFormClosing(FormClosingEventArgs e) { if (!go.Enabled) e.Cancel = true; base.OnFormClosing(e); }
}

static class Program
{
    [STAThread]
    static int Main(string[] args)
    {
        bool install = Work.Inside("payload.zip") != null, quiet = false, open = false; string picture = null;
        if (!install) Work.Folder = Path.GetDirectoryName(Application.ExecutablePath);
        foreach (string a in args)
        {
            string l = a.ToLowerInvariant();
            if (l == "/s") quiet = true;
            else if (install && l.StartsWith("/d=") && Path.IsPathRooted(a.Substring(3))) Work.Folder = Path.GetFullPath(a.Substring(3)).TrimEnd('\\');
            else if (l == "/noshortcuts") Work.Shortcuts = false;
            else if (l.StartsWith("/pretend=")) Work.Pretend(a.Substring(9));
            else if (l == "/desktop") Work.Desktop = true;
            else if (l == "/path") Work.OnPath = true;
            else if (l == "/open") open = true;
            else if (l.StartsWith("/picture=")) picture = a.Substring(9);       // how the tests look at the window
            else return 2;
        }
        bool first; using (new Mutex(true, @"Local\PocketPostSetup", out first))
        {
            if (!first) return 3;
            if (quiet)
            {
                try { if (install) Work.Install(x => { }); else Work.Uninstall(x => { }); if (open) Work.Open(); return 0; }
                catch (Exception e) { Console.Error.WriteLine(e.Message); return 1; }
            }
            Application.EnableVisualStyles(); Application.SetCompatibleTextRenderingDefault(false);
            var w = new Window(install);
            if (picture != null) { w.Shown += delegate { w.Refresh(); using (var b = new Bitmap(w.Width, w.Height)) { w.DrawToBitmap(b, new Rectangle(0, 0, w.Width, w.Height)); b.Save(picture); } w.Close(); }; }
            Application.Run(w); return 0;
        }
    }
}
