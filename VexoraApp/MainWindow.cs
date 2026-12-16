using System.Drawing.Drawing2D;
using System.Runtime.InteropServices;

namespace VexoraApp;

public class MainWindow : Form
{
    private static readonly string[] SectionKeys = ["Dashboard", "Executor", "Library", "Workspace", "Logs", "Diagnostics", "Tools", "Settings", "About", "Themes"];
    private static readonly string[] SectionNames = ["Dashboard", "Script editor", "Script library", "Workspace", "Console", "Diagnostics", "Development tools", "Settings", "About", "Themes"];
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
        MinimumSize = new Size(780, 440);
        BackColor = Theme.Obsidian;
        StartPosition = FormStartPosition.CenterScreen;
        FormBorderStyle = FormBorderStyle.None;
        DoubleBuffered = true;

        _settings.Load();
        Theme.ApplyPreset(_settings.Settings.Theme, recolor: false);
        Size = new Size((int)Math.Clamp(_settings.Settings.WindowWidth, 900, 2560),
            (int)Math.Clamp(_settings.Settings.WindowHeight, 600, 1440));

        _console = new ConsolePanel { Dock = DockStyle.Bottom, Height = Math.Clamp(_settings.Settings.OutputHeight, 90, 260) };
        _editor = new ExecutorPanel(_console, recoveryDirectory);
        _editor.ApplySettings(_settings.Settings);
        _editor.RestoreRecent(_settings.Settings.RecentDocuments ?? []);
        _editor.RecentChanged += paths => _settings.Settings.RecentDocuments = paths.ToList();
        _console.ApplyPreferences(_settings.Settings);
        _sections.Add("Executor", _editor);
        _content.Controls.Add(_editor);
        var workspace = new Panel { Dock = DockStyle.Fill, Padding = new Padding(12) };
        var sectionHeader = new Panel { Dock = DockStyle.Top, Height = 52, BackColor = Theme.Obsidian };
        sectionHeader.Paint += (_, e) =>
        {
            using var backdrop = new LinearGradientBrush(sectionHeader.ClientRectangle,
                Color.FromArgb(19, 21, 31), Theme.Obsidian, LinearGradientMode.Horizontal);
            e.Graphics.FillRectangle(backdrop, sectionHeader.ClientRectangle);
            using var accent = new LinearGradientBrush(new Rectangle(0, sectionHeader.Height - 2, Math.Max(1, sectionHeader.Width), 2),
                Theme.CyanGlow, Theme.ElectricViolet, LinearGradientMode.Horizontal);
            e.Graphics.FillRectangle(accent, 0, sectionHeader.Height - 2, sectionHeader.Width, 2);
        };
        var jump = new NeonButton
        {
            Text = "Jump to…", AccessibleName = "Jump to a section", Dock = DockStyle.Right, Width = 108,
            Height = 32, Font = Theme.NavFont, BackColor = Theme.SurfaceHover, ForeColor = Theme.SoftSilver,
            CornerRadius = 8, Margin = new Padding(0),
        };
        jump.Click += (_, _) => OpenNavigationMenu();
        _tips.SetToolTip(jump, "Jump to a section (Ctrl+K)");
        sectionHeader.Controls.Add(_sectionTitle);
        sectionHeader.Controls.Add(jump);
        var diagnostics = new DiagnosticsPanel(_editor, _console, () => ShowSection("Executor"))
            { Dock = DockStyle.Right, Width = 292, Visible = false };
        var toggleDiagnostics = new NeonButton
        {
            Text = "Diagnostics", AccessibleName = "Show or hide diagnostics", Dock = DockStyle.Right, Width = 112,
            Height = 32, Font = Theme.NavFont, BackColor = Theme.SurfaceHover, ForeColor = Theme.SoftSilver,
            CornerRadius = 8, Margin = new Padding(0),
        };
        toggleDiagnostics.Click += (_, _) => diagnostics.Visible = !diagnostics.Visible;
        _tips.SetToolTip(toggleDiagnostics, "Inspect the runtime, host and last operation");
        sectionHeader.Controls.Add(toggleDiagnostics);
        var splitter = new Splitter { Dock = DockStyle.Bottom, Height = 5, MinSize = 70, MinExtra = 210,
            BackColor = Theme.SurfaceBorder };
        var status = new Label { Dock = DockStyle.Bottom, Height = 25, Font = Theme.StatusFont,
            ForeColor = Theme.MutedSilver, BackColor = Theme.Graphite, TextAlign = ContentAlignment.MiddleLeft,
            Padding = new Padding(8, 0, 0, 0), AutoEllipsis = true };
        var refresh = new System.Windows.Forms.Timer { Interval = 750 };
        void RefreshWorkspaceStatus()
        {
            status.Text = $"{_editor.ConnectionStatus}   ·   {_editor.ActiveDocument}   ·   {_editor.LastOperation}";
            if (diagnostics.Visible) diagnostics.RefreshDetails();
        }
        refresh.Tick += (_, _) => RefreshWorkspaceStatus();
        _editor.OperationChanged += RefreshWorkspaceStatus;
        RefreshWorkspaceStatus();
        refresh.Start();
        Disposed += (_, _) => refresh.Dispose();
        workspace.Controls.Add(_content);
        workspace.Controls.Add(diagnostics);
        workspace.Controls.Add(splitter);
        workspace.Controls.Add(_console);
        workspace.Controls.Add(status);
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
        var version = new Label { Text = $"v{typeof(MainWindow).Assembly.GetName().Version?.ToString(3)}  /  Standalone Luau",
            Left = 168, Top = 15, AutoSize = true, ForeColor = Theme.MutedSilver, Font = Theme.StatusFont };
        brand.Width = 111;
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
            using var backdrop = new LinearGradientBrush(header.ClientRectangle,
                Color.FromArgb(17, 19, 28), Theme.Obsidian, LinearGradientMode.Vertical);
            e.Graphics.FillRectangle(backdrop, header.ClientRectangle);
            VexoraVisual.DrawGlow(e.Graphics, new Point(54, header.Height / 2), 90, Theme.ElectricViolet, 26);
            VexoraVisual.DrawGlow(e.Graphics, new Point(180, header.Height / 2), 80, Theme.CyanGlow, 18);
            using var accent = new LinearGradientBrush(new Rectangle(0, header.Height - 2, Math.Max(1, header.Width), 2),
                Theme.CyanGlow, Theme.ElectricViolet, LinearGradientMode.Horizontal);
            e.Graphics.FillRectangle(accent, 0, header.Height - 2, header.Width, 2);
        };
        var close = ChromeButton("✕", "Close window", Close);
        close.FlatAppearance.MouseOverBackColor = Color.FromArgb(151, 34, 57);
        _maximize = ChromeButton("□", "Maximize or restore", ToggleMaximize);
        var minimize = ChromeButton("—", "Minimize", () => WindowState = FormWindowState.Minimized);
        var settingsShortcut = ChromeButton("⚙", "Open settings", () => ShowSection("Settings"));
        _tips.SetToolTip(settingsShortcut, "Open settings");
        header.Controls.AddRange([mark, brand, version, settingsShortcut, minimize, _maximize, close]);
        Controls.Add(header);
        Resize += (_, _) => _maximize.Text = WindowState == FormWindowState.Maximized ? "❐" : "□";
        FormClosing += (_, _) =>
        {
            _editor.FlushDrafts();
            _editor.CancelExecution();
            _settings.Settings.OutputHeight = _console.Height * 96 / DeviceDpi;
            var bounds = WindowState == FormWindowState.Normal ? Bounds : RestoreBounds;
            if (bounds.Width > 0 && bounds.Height > 0)
            {
                _settings.Settings.WindowWidth = bounds.Width * 96.0 / DeviceDpi;
                _settings.Settings.WindowHeight = bounds.Height * 96.0 / DeviceDpi;
            }
            _settings.Save();
        };
        ShowSection("Dashboard");
        Theme.ThemeChanged += HandleThemeChanged;
        ResumeLayout(true);
        _console.LogInfo("Standalone Luau workspace ready.");
    }

    private void HandleThemeChanged()
    {
        if (_settings.Settings.Theme == Theme.CurrentKey) return;
        _settings.Settings.Theme = Theme.CurrentKey;
        _settings.Save();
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
        _sidebar.Paint += (_, e) =>
        {
            using var backdrop = new LinearGradientBrush(_sidebar.ClientRectangle,
                Color.FromArgb(22, 25, 34), Color.FromArgb(12, 13, 20), LinearGradientMode.Vertical);
            e.Graphics.FillRectangle(backdrop, _sidebar.ClientRectangle);
            VexoraVisual.DrawGlow(e.Graphics, new Point(_sidebar.Width / 2, _sidebar.Height - 10), 130, Theme.ElectricViolet, 22);
            using var edge = new Pen(Color.FromArgb(70, Theme.CyanGlow));
            e.Graphics.DrawLine(edge, _sidebar.Width - 1, 0, _sidebar.Width - 1, _sidebar.Height);
        };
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
            var button = new SidebarButton
            {
                Tag = key, AccessibleName = SectionNames[i],
                Dock = DockStyle.Top, Height = 34, Font = Theme.NavFont, AutoEllipsis = true,
                Cursor = Cursors.Hand, Margin = new Padding(0, 2, 0, 2),
                FlatAppearance = { BorderSize = 0, MouseOverBackColor = Theme.SurfaceHover },
            };
            _tips.SetToolTip(button, i < 9 ? $"{SectionNames[i]} (Ctrl+{i + 1})" : SectionNames[i]);
            button.Click += (_, _) => ShowSection(key);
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
                "Themes" => "◈", "Logs" => "☷", "Dashboard" => "⌂", "Workspace" => "▱",
                "Diagnostics" => "◇", "Tools" => "⌘", _ => "ⓘ",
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
                "Dashboard" or "Workspace" or "Tools" => new WorkspaceOverview(_editor, _settings, _console, section, ShowSection),
                "Diagnostics" => new DiagnosticsPanel(_editor, _console, () => ShowSection("Executor")),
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
            var item = new ToolStripMenuItem(SectionNames[i]) { ShortcutKeyDisplayString = i < 9 ? $"Ctrl+{i + 1}" : "" };
            item.Click += (_, _) => ShowSection(key);
            menu.Items.Add(item);
        }
        menu.Closed += (_, _) => BeginInvoke(menu.Dispose);
        menu.Show(_sectionTitle, new Point(0, _sectionTitle.Height));
    }

    protected override bool ProcessCmdKey(ref Message msg, Keys keyData)
    {
        if (keyData == Keys.F1) { ShowSection("About"); return true; }
        if (keyData == (Keys.Control | Keys.N)) { ShowSection("Executor"); _editor.NewScript(); return true; }
        if (keyData == (Keys.Control | Keys.O)) { ShowSection("Executor"); _editor.OpenFile(); return true; }
        if (keyData == (Keys.Control | Keys.K))
        {
            OpenNavigationMenu();
            return true;
        }
        int index = (int)(keyData & Keys.KeyCode) - (int)Keys.D1;
        if ((keyData & Keys.Modifiers) == Keys.Control && index >= 0 && index < 9)
        {
            ShowSection(SectionKeys[index]);
            return true;
        }
        return base.ProcessCmdKey(ref msg, keyData);
    }

    protected override void Dispose(bool disposing)
    {
        if (disposing)
        {
            Theme.ThemeChanged -= HandleThemeChanged;
            _tips.Dispose();
        }
        base.Dispose(disposing);
    }

    private LibraryPanel BuildLibrary()
    {
        var library = new LibraryPanel(_settings);
        library.ScriptOpenRequested += path =>
        {
            if (_editor.LoadScript(path)) ShowSection("Executor");
        };
        return library;
    }

    private SettingsPanel BuildSettings()
    {
        var panel = new SettingsPanel(_settings);
        panel.SettingsChanged += () =>
        {
            _editor.ApplySettings(_settings.Settings);
            _console.ApplyPreferences(_settings.Settings);
        };
        panel.LayoutReset += () =>
        {
            WindowState = FormWindowState.Normal;
            Size = new Size(LogicalToDeviceUnits(1200), LogicalToDeviceUnits(800));
            _console.Height = LogicalToDeviceUnits(142);
        };
        panel.LibraryLocationChanged += () =>
        {
            if (_sections.TryGetValue("Library", out var library))
                ((LibraryPanel)library).RefreshLibrary();
        };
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
