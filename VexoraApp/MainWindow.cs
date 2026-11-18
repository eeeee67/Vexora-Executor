using System.Drawing.Drawing2D;
using System.Runtime.InteropServices;

namespace VexoraApp;

public class MainWindow : Form
{
    private static readonly string[] SectionKeys = ["Executor", "Library", "Logs", "Settings", "Themes", "About"];
    private static readonly string[] SectionNames = ["Script workspace", "Script library", "Logs", "Settings", "Themes", "About"];
    [DllImport("user32.dll")]
    private static extern IntPtr SendMessage(IntPtr handle, int message, IntPtr wParam, IntPtr lParam);

    [DllImport("user32.dll")]
    private static extern bool ReleaseCapture();

    private readonly SettingsManager _settings = new();
    private readonly Panel _content = new() { Dock = DockStyle.Fill, BackColor = Theme.Obsidian };
    private readonly Panel _sidebar = new() { Dock = DockStyle.Left, Width = 178, BackColor = Theme.Graphite };
    private readonly Dictionary<string, Button> _navigation = new();
    private readonly Dictionary<string, Panel> _sections = new();
    private readonly ConsolePanel _console;
    private readonly ExecutorPanel _editor;
    private readonly Button _maximize;
    private readonly Label _sectionTitle = new() { Dock = DockStyle.Fill, Font = Theme.TitleFont,
        ForeColor = Theme.SoftSilver, TextAlign = ContentAlignment.MiddleLeft, AutoEllipsis = true };
    private readonly ToolTip _tips = new();
    private bool _collapsed;
    private string _activeSection = "Executor";

    public MainWindow(string? recoveryDirectory = null)
    {
        SuspendLayout();
        AutoScaleDimensions = new SizeF(96, 96);
        AutoScaleMode = AutoScaleMode.Dpi;
        Text = "Vexora";
        MinimumSize = new Size(900, 600);
        BackColor = Theme.Obsidian;
        StartPosition = FormStartPosition.CenterScreen;
        FormBorderStyle = FormBorderStyle.None;
        DoubleBuffered = true;

        _settings.Load();
        Size = new Size((int)Math.Clamp(_settings.Settings.WindowWidth, 900, 2560),
            (int)Math.Clamp(_settings.Settings.WindowHeight, 600, 1440));

        _console = new ConsolePanel { Dock = DockStyle.Bottom, Height = 142 };
        _editor = new ExecutorPanel(_console, recoveryDirectory);
        _editor.ApplySettings(_settings.Settings);
        _sections.Add("Executor", _editor);
        var workspace = new Panel { Dock = DockStyle.Fill, Padding = new Padding(12) };
        var sectionHeader = new Panel { Dock = DockStyle.Top, Height = 52, BackColor = Theme.Obsidian };
        var jump = ChromeButton("Jump to…", "Jump to a section", OpenNavigationMenu);
        jump.Width = 108;
        jump.BackColor = Theme.SurfaceHover;
        jump.Font = Theme.NavFont;
        _tips.SetToolTip(jump, "Jump to a section (Ctrl+K)");
        sectionHeader.Controls.Add(_sectionTitle);
        sectionHeader.Controls.Add(jump);
        workspace.Controls.Add(_content);
        workspace.Controls.Add(_console);
        workspace.Controls.Add(sectionHeader);
        Controls.Add(workspace);
        BuildSidebar();
        Controls.Add(_sidebar);

        var header = new Panel { Dock = DockStyle.Top, Height = 49, BackColor = Theme.Obsidian };
        var brand = new Label
        {
            Text = "VEXORA", Font = Theme.TitleFont, ForeColor = Theme.SoftSilver,
            Location = new Point(55, 6), Size = new Size(170, 34),
            TextAlign = ContentAlignment.MiddleLeft,
        };
        var mark = new PictureBox { Location = new Point(14, 6), Size = new Size(33, 33) };
        mark.Paint += (_, e) => Theme.DrawVLogo(e.Graphics, mark.ClientRectangle, Theme.ElectricViolet, Theme.CyanGlow, 2.5f);
        foreach (Control drag in new Control[] { header, brand, mark })
        {
            drag.MouseDown += (_, e) =>
            {
                if (e.Button != MouseButtons.Left) return;
                ReleaseCapture();
                SendMessage(Handle, 0xA1, (IntPtr)2, IntPtr.Zero);
            };
        }
        header.Paint += (_, e) =>
        {
            using var accent = new LinearGradientBrush(header.ClientRectangle,
                Theme.CyanGlow, Theme.ElectricViolet, LinearGradientMode.Horizontal);
            e.Graphics.FillRectangle(accent, 0, header.Height - 2, header.Width, 2);
        };
        var close = ChromeButton("✕", "Close window", Close);
        close.FlatAppearance.MouseOverBackColor = Color.FromArgb(151, 34, 57);
        _maximize = ChromeButton("□", "Maximize or restore", ToggleMaximize);
        var minimize = ChromeButton("—", "Minimize", () => WindowState = FormWindowState.Minimized);
        header.Controls.AddRange([mark, brand, minimize, _maximize, close]);
        Controls.Add(header);
        Resize += (_, _) => _maximize.Text = WindowState == FormWindowState.Maximized ? "❐" : "□";
        FormClosing += (_, _) =>
        {
            _editor.FlushDrafts();
            _editor.CancelExecution();
            var bounds = WindowState == FormWindowState.Normal ? Bounds : RestoreBounds;
            if (bounds.Width > 0 && bounds.Height > 0)
            {
                _settings.Settings.WindowWidth = bounds.Width * 96.0 / DeviceDpi;
                _settings.Settings.WindowHeight = bounds.Height * 96.0 / DeviceDpi;
            }
            _settings.Save();
        };
        ShowSection("Executor");
        ResumeLayout(true);
        _console.LogInfo("Standalone Luau workspace ready.");
    }

    private static Button ChromeButton(string symbol, string name, Action action)
    {
        var button = new Button
        {
            Text = symbol, AccessibleName = name, Dock = DockStyle.Right, Width = 45,
            ForeColor = Theme.SoftSilver, BackColor = Theme.Obsidian, FlatStyle = FlatStyle.Flat,
            FlatAppearance = { BorderSize = 0, MouseOverBackColor = Theme.SurfaceHover },
        };
        button.Click += (_, _) => action();
        return button;
    }

    private void BuildSidebar()
    {
        _sidebar.Padding = new Padding(8, 10, 8, 8);
        var toggle = new Button
        {
            Text = "‹", AccessibleName = "Collapse sidebar", Dock = DockStyle.Bottom,
            Height = 36, ForeColor = Theme.CyanGlow, BackColor = Theme.SurfaceHover,
            FlatStyle = FlatStyle.Flat, FlatAppearance = { BorderSize = 0 },
        };
        toggle.Click += (_, _) =>
        {
            _collapsed = !_collapsed;
            _sidebar.Width = LogicalToDeviceUnits(_collapsed ? 58 : 178);
            toggle.Text = _collapsed ? "›" : "‹";
            toggle.AccessibleName = _collapsed ? "Expand sidebar" : "Collapse sidebar";
            UpdateNavigation();
        };
        for (int i = 0; i < SectionKeys.Length; i++)
        {
            string key = SectionKeys[i];
            var button = new Button
            {
                Tag = key, AccessibleName = SectionNames[i],
                Dock = DockStyle.Top, Height = 43, Font = Theme.NavFont, AutoEllipsis = true,
                FlatStyle = FlatStyle.Flat, Cursor = Cursors.Hand,
                FlatAppearance = { BorderSize = 0, MouseOverBackColor = Theme.SurfaceHover },
            };
            _tips.SetToolTip(button, $"{SectionNames[i]} (Ctrl+{i + 1})");
            button.Click += (_, _) => ShowSection(key);
            button.Paint += (_, e) =>
            {
                if (key == _activeSection)
                    e.Graphics.FillRectangle(Theme.CyanGlowBrush, 0, 3, LogicalToDeviceUnits(2), button.Height - 6);
            };
            _sidebar.Controls.Add(button);
            button.BringToFront();
            _navigation.Add(key, button);
        }
        _sidebar.Controls.Add(toggle);
        UpdateNavigation();
    }

    private void UpdateNavigation()
    {
        foreach (var (key, button) in _navigation)
        {
            var icon = key switch
            {
                "Executor" => "▷", "Library" => "▤", "Settings" => "⚙",
                "Themes" => "◈", "Logs" => "☷", _ => "ⓘ",
            };
            var name = button.AccessibleName;
            button.Text = _collapsed ? icon : $"  {icon}   {name}";
            button.TextAlign = _collapsed ? ContentAlignment.MiddleCenter : ContentAlignment.MiddleLeft;
            button.BackColor = key == _activeSection ? Theme.ElectricViolet : Theme.Graphite;
            button.ForeColor = key == _activeSection ? Color.White : Theme.MutedSilver;
            button.Invalidate();
        }
    }

    private void ShowSection(string section)
    {
        _activeSection = section;
        _sectionTitle.Text = SectionNames[Array.IndexOf(SectionKeys, section)];
        UpdateNavigation();
        if (!_sections.TryGetValue(section, out var panel))
        {
            panel = section switch
            {
                "Library" => BuildLibrary(),
                "Settings" => BuildSettings(),
                "Themes" => new ThemesPanel(),
                "Logs" => new LogsPanel(_console),
                _ => new AboutPanel(),
            };
            panel.Dock = DockStyle.Fill;
            _sections.Add(section, panel);
            _content.Controls.Add(panel);
        }
        if (panel.Parent is null) _content.Controls.Add(panel);
        foreach (var entry in _sections.Values) entry.Visible = entry == panel;
        panel.BringToFront();
    }

    private void OpenNavigationMenu()
    {
        var menu = new ContextMenuStrip
        {
            BackColor = Theme.Graphite,
            ForeColor = Theme.SoftSilver,
            ShowImageMargin = false,
        };
        for (int i = 0; i < SectionKeys.Length; i++)
        {
            string key = SectionKeys[i];
            var item = new ToolStripMenuItem(SectionNames[i]) { ShortcutKeyDisplayString = $"Ctrl+{i + 1}" };
            item.Click += (_, _) => ShowSection(key);
            menu.Items.Add(item);
        }
        menu.Closed += (_, _) => BeginInvoke(menu.Dispose);
        menu.Show(_sectionTitle, new Point(0, _sectionTitle.Height));
    }

    protected override bool ProcessCmdKey(ref Message msg, Keys keyData)
    {
        if (keyData == (Keys.Control | Keys.K))
        {
            OpenNavigationMenu();
            return true;
        }
        int index = (int)(keyData & Keys.KeyCode) - (int)Keys.D1;
        if ((keyData & Keys.Modifiers) == Keys.Control && index >= 0 && index < SectionKeys.Length)
        {
            ShowSection(SectionKeys[index]);
            return true;
        }
        return base.ProcessCmdKey(ref msg, keyData);
    }

    protected override void Dispose(bool disposing)
    {
        if (disposing) _tips.Dispose();
        base.Dispose(disposing);
    }

    private LibraryPanel BuildLibrary()
    {
        var library = new LibraryPanel();
        library.ScriptOpenRequested += path =>
        {
            if (_editor.LoadScript(path)) ShowSection("Executor");
        };
        return library;
    }

    private SettingsPanel BuildSettings()
    {
        var panel = new SettingsPanel(_settings);
        panel.SettingsChanged += () => _editor.ApplySettings(_settings.Settings);
        return panel;
    }

    public void Log(string message, Color? color = null) => _console.Log(message, color);

    private void ToggleMaximize() => WindowState = WindowState == FormWindowState.Maximized
        ? FormWindowState.Normal : FormWindowState.Maximized;

    protected override void WndProc(ref Message message)
    {
        base.WndProc(ref message);
        if (message.Msg != 0x84 || message.Result != (IntPtr)1 || WindowState != FormWindowState.Normal)
            return;
        long packed = message.LParam.ToInt64();
        var point = PointToClient(new Point(unchecked((short)packed), unchecked((short)(packed >> 16))));
        int border = LogicalToDeviceUnits(6);
        bool left = point.X < border, right = point.X >= ClientSize.Width - border;
        bool top = point.Y < border, bottom = point.Y >= ClientSize.Height - border;
        message.Result = (IntPtr)(top ? (left ? 13 : right ? 14 : 12)
            : bottom ? (left ? 16 : right ? 17 : 15)
            : left ? 10 : right ? 11 : 1);
    }
}
