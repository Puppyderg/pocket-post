// Pocket Post Office as one program file: nothing to install. The first time it runs, and whenever it is newer than what it
// unpacked before, it unpacks itself into the person's own app folder, then opens the window from there.
// No admin rights, no shortcuts, nothing in the registry. Deleting this file and that folder removes it.
//   Anything after the name is passed on (send FILE, status, queue ...), and its exit code comes back.
//   POCKETPOST_PORTABLE=folder unpacks there instead, which is how the tests look at it.
using System;
using System.Collections.Generic;
using System.ComponentModel;
using System.Diagnostics;
using System.Drawing;
using System.IO;
using System.IO.Compression;
using System.Linq;
using System.Reflection;
using System.Text;
using System.Text.RegularExpressions;
using System.Windows.Forms;

[assembly: AssemblyTitle("Pocket Post Office")]
[assembly: AssemblyDescription("Sends games and files to your 3DS over Wi-Fi")]
[assembly: AssemblyProduct("Pocket Post")]
[assembly: AssemblyCompany("WillowToy")]

class Oops : Exception { public Oops(string s) : base(s) { } }

static class Work
{
    const string List = "portable.txt", Part = "portable.part";     // the list is written last, so a half-finished unpacking is done again
    public static string Folder = Environment.GetEnvironmentVariable("POCKETPOST_PORTABLE") ?? Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "Pocket Post Office");

    public static Stream Inside(string name) { return Assembly.GetExecutingAssembly().GetManifestResourceStream(name); }
    public static string Mine() { using (var r = new StreamReader(Inside("version.txt"))) return r.ReadToEnd().Trim(); }

    // A name from a list or a zip, as a full path that is certain to be inside the folder.
    static string At(string name)
    {
        string root = Path.GetFullPath(Folder).TrimEnd('\\') + "\\", full = Path.GetFullPath(Path.Combine(root, name.Replace('/', '\\')));
        if (name.Length == 0 || name.Contains(":") || !full.StartsWith(root, StringComparison.OrdinalIgnoreCase)) throw new Oops("There is a file name in the list that isn't safe: " + name);
        return full;
    }

    // The version that is unpacked and whole, or null. Pocket Post Office updates itself in place, so this can be newer than this file.
    public static string Has()
    {
        string f = Path.Combine(Folder, @"pc\pocket_post.py");
        if (!File.Exists(Path.Combine(Folder, List)) || !File.Exists(f)) return null;
        var m = Regex.Match(File.ReadAllText(f), "^VERSION = \"(\\d+\\.\\d+\\.\\d+)\"", RegexOptions.Multiline);
        return m.Success ? m.Groups[1].Value : null;
    }

    // Windows won't let a running program's file be opened for writing.
    public static bool Busy()
    {
        try { using (File.Open(Path.Combine(Folder, @"python\pythonw.exe"), FileMode.Open, FileAccess.ReadWrite, FileShare.None)) return false; }
        catch (IOException) { return true; }
        catch (UnauthorizedAccessException) { return true; }
    }

    public static bool Older(string a, string b)
    {
        int[] x = a.Split('.').Select(int.Parse).ToArray(), y = b.Split('.').Select(int.Parse).ToArray();
        for (int i = 0; i < 3; i++) if (x[i] != y[i]) return x[i] < y[i];
        return false;
    }

    public static void Unpack(Action<int> progress)
    {
        string list = Path.Combine(Folder, List), part0 = Path.Combine(Folder, Part);
        string[] old = File.Exists(list) ? File.ReadAllLines(list) : File.Exists(part0) ? File.ReadAllLines(part0) : null;
        if (old == null && Directory.Exists(Folder) && Directory.EnumerateFileSystemEntries(Folder).Any())
            throw new Oops("There is already something else in this folder, so nothing was changed:\n" + Folder);
        using (var zip = new ZipArchive(Inside("payload.zip"), ZipArchiveMode.Read))
        {
            var files = zip.Entries.Where(e => !e.FullName.EndsWith("/")).ToList();
            foreach (var e in files) At(e.FullName);            // checks every name before the first one is written
            Directory.CreateDirectory(Folder);
            // Says the folder is ours and unfinished, and remembers what an older version left.
            if (File.Exists(list)) { File.Delete(part0); File.Move(list, part0); } else if (old == null) File.WriteAllText(part0, "");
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
            var names = files.Select(e => e.FullName).ToList();
            var now = new HashSet<string>(names, StringComparer.OrdinalIgnoreCase);
            foreach (string gone in (old ?? new string[0]).Where(x => x.Length > 0 && !now.Contains(x))) File.Delete(At(gone));
            File.WriteAllLines(list, names, new UTF8Encoding(false));
            File.Delete(part0);
        }
    }

    public static int Run(string[] args)
    {
        string said = string.Join(" ", args.Select(a => "\"" + a.Replace("\"", "\\\"") + "\""));
        var p = Process.Start(new ProcessStartInfo(Path.Combine(Folder, @"python\pythonw.exe"), "\"" + Path.Combine(Folder, @"pc\office.py") + "\" " + said) { UseShellExecute = false });
        if (args.Length == 0) return 0;         // the window looks after itself
        p.WaitForExit(); return p.ExitCode;
    }
}

class Window : Form
{
    readonly Label say = new Label(); readonly ProgressBar bar = new ProgressBar(); bool busy = true;
    public Exception Wrong;

    public Window(string version)
    {
        Text = "Pocket Post Office"; Font = new Font("Segoe UI", 10f); BackColor = Color.FromArgb(255, 246, 227); ForeColor = Color.FromArgb(43, 33, 69);
        AutoScaleDimensions = new SizeF(96, 96); AutoScaleMode = AutoScaleMode.Dpi; ClientSize = new Size(480, 250); FormBorderStyle = FormBorderStyle.FixedDialog; MaximizeBox = MinimizeBox = false; StartPosition = FormStartPosition.CenterScreen;
        Icon = Icon.ExtractAssociatedIcon(Application.ExecutablePath);
        var pic = new PictureBox { Image = Image.FromStream(Work.Inside("top.png")), SizeMode = PictureBoxSizeMode.StretchImage, Bounds = new Rectangle(0, 0, 480, 140) };
        var title = new Label { Text = "Getting Pocket Post Office " + version + " ready", Font = new Font("Segoe UI Semibold", 13f), Bounds = new Rectangle(20, 152, 440, 30) };
        say.Bounds = new Rectangle(22, 184, 436, 24); say.Text = "This takes a few seconds, the first time only.";
        bar.Bounds = new Rectangle(24, 216, 432, 14);
        Controls.AddRange(new Control[] { pic, title, say, bar });
        Shown += delegate
        {
            var w = new BackgroundWorker { WorkerReportsProgress = true };
            w.DoWork += delegate { Work.Unpack(w.ReportProgress); };
            w.ProgressChanged += (s, e) => bar.Value = e.ProgressPercentage;
            w.RunWorkerCompleted += (s, e) => { Wrong = e.Error; busy = false; Close(); };
            w.RunWorkerAsync();
        };
    }
    protected override void OnFormClosing(FormClosingEventArgs e) { if (busy) e.Cancel = true; base.OnFormClosing(e); }
}

static class Program
{
    [STAThread]
    static int Main(string[] args)
    {
        bool quiet = args.Length > 0;           // a build script is calling: no windows
        try
        {
            string mine = Work.Mine(), has = Work.Has();
            // An older copy that is open can't be replaced. It still works, so it is the one that answers.
            if (has == null || Work.Older(has, mine) && !Work.Busy())
            {
                if (quiet) Work.Unpack(delegate { });
                else { Application.EnableVisualStyles(); var w = new Window(mine); Application.Run(w); if (w.Wrong != null) throw w.Wrong; }
            }
            return Work.Run(args);
        }
        catch (Exception e)
        {
            if (quiet) return 3;
            MessageBox.Show(e is Oops ? e.Message : "Pocket Post Office couldn't start: " + e.Message, "Pocket Post Office", MessageBoxButtons.OK, MessageBoxIcon.Warning);
            return 1;
        }
    }
}
