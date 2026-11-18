using System;
using System.Collections.Generic;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.IO;
using System.Runtime.InteropServices;
using System.Windows.Forms;

namespace VexoraApp;

public class MainWindow : Form
{
    // ---------- Win32 APIs for custom window chrome ----------
    [DllImport("user32.dll")]
    private static extern int SendMessage(IntPtr hWnd, int Msg, IntPtr wParam, IntPtr lParam);

    [DllImport("user32.dll")]
    private static extern bool ReleaseCapture();

    private const int WM_NCLBUTTONDOWN = 0xA1;
    private const int HT_CAPTION = 0x2;

    // ---------- UI state ----------
    private bool _isSidebarCollapsed = false;
    private int _sidebarExpandedWidth = 220;
    private int _sidebarCollapsedWidth = 60;
    private string _activeSection = "Executor";

    // ---------- Title bar ----------
    private Panel _titleBar = null!;
    private Label _appTitleLabel = null!;
    private Button _btnMinimize = null!;
    private Button _btnMaximize = null!;
    private Button _btnClose = null!;
    private bool _isMaximized = false;

    // ---------- Header ----------
    private Panel _headerPanel = null!;
    private PictureBox _logoPicture = null!;
    private Label _brandLabel = null!;
    private Label _taglineLabel = null!;

    // ---------- Navigation sidebar ----------
    private Panel _sidebar = null!;
    private Button _btnToggleSidebar = null!;
    private readonly Dictionary<string, Button> _navButtons = new();

    // ---------- Content area ----------
    private Panel _contentArea = null!;
    private readonly Dictionary<string, Panel> _sectionPanels = new();

    // ---------- Section panels ----------
    private ExecutorPanel? _executorPanel;
    private LibraryPanel? _libraryPanel;
    private SettingsPanel? _settingsPanel;
    private ThemesPanel? _themesPanel;
    private LogsPanel? _logsPanel;
    private AboutPanel? _aboutPanel;

    // ---------- Console panel (bottom) ----------
    private ConsolePanel? _consolePanel;

    // ---------- Settings ----------
    private readonly SettingsManager _settings = new();

    public MainWindow()
    {
        Text = "Vexora";
        Size = new Size(1400, 900);
        MinimumSize = new Size(1100, 700);
        BackColor = Theme.Obsidian;
        StartPosition = FormStartPosition.CenterScreen;
        FormBorderStyle = FormBorderStyle.None;
        DoubleBuffered = true;

        BuildTitleBar();
        BuildHeader();
        BuildNavigationSidebar();
        BuildContentArea();
        BuildConsolePanel();

        _titleBar.MouseDown += TitleBar_MouseDown;
        _appTitleLabel.MouseDown += TitleBar_MouseDown;

        _settings.Load();
        ApplySettings();

        ShowSection("Executor");
        UpdateMaximizeButton();

        Controls.SetChildIndex(_titleBar, 4);
        Controls.SetChildIndex(_headerPanel, 3);
        Controls.SetChildIndex(_consolePanel!, 2);
        Controls.SetChildIndex(_sidebar, 1);
        Controls.SetChildIndex(_contentArea, 0);
        FormClosing += (_, _) =>
        {
            _executorPanel?.CancelExecution();
            var bounds = WindowState == FormWindowState.Normal ? Bounds : RestoreBounds;
            _settings.Settings.WindowWidth = bounds.Width;
            _settings.Settings.WindowHeight = bounds.Height;
            _settings.Save();
        };
    }

    protected override void WndProc(ref Message message)
    {
        base.WndProc(ref message);
        if (message.Msg != 0x84 || message.Result != (IntPtr)1 || WindowState != FormWindowState.Normal)
            return;

        long packed = message.LParam.ToInt64();
        var point = PointToClient(new Point(unchecked((short)packed), unchecked((short)(packed >> 16))));
        const int border = 7;
        bool left = point.X < border;
        bool right = point.X >= ClientSize.Width - border;
        bool top = point.Y < border;
        bool bottom = point.Y >= ClientSize.Height - border;
        message.Result = (IntPtr)(top ? (left ? 13 : right ? 14 : 12)
            : bottom ? (left ? 16 : right ? 17 : 15)
            : left ? 10 : right ? 11 : 1);
    }
    // ========================================================================
    // TITLE BAR
    // ========================================================================
    private void BuildTitleBar()
    {
        _titleBar = new Panel
        {
            Dock = DockStyle.Top,
            Height = 36,
            BackColor = Theme.Obsidian,
        };

        _appTitleLabel = new Label
        {
            Text = "VEXORA",
            Font = Theme.TitleFont,
            ForeColor = Theme.ElectricViolet,
            AutoSize = false,
            Size = new Size(200, 28),
            Location = new Point(12, 4),
            TextAlign = ContentAlignment.MiddleLeft,
            Cursor = Cursors.SizeAll,
        };

        int btnWidth = 44;
        int right = ClientSize.Width - btnWidth;

        _btnClose = CreateWindowButton("✕", right, Color.FromArgb(192, 30, 30));
        _btnMaximize = CreateWindowButton("□", right - btnWidth, Theme.Graphite);
        _btnMinimize = CreateWindowButton("—", right - btnWidth * 2, Theme.Graphite);

        _btnMinimize.Click += (_, _) => WindowState = FormWindowState.Minimized;
        _btnMaximize.Click += (_, _) => ToggleMaximize();
        _btnClose.Click += (_, _) => Close();

        _titleBar.Controls.Add(_appTitleLabel);
        _titleBar.Controls.Add(_btnMinimize);
        _titleBar.Controls.Add(_btnMaximize);
        _titleBar.Controls.Add(_btnClose);

        Resize += (_, _) =>
        {
            int r = ClientSize.Width - btnWidth;
            _btnClose.Location = new Point(r, 0);
            _btnMaximize.Location = new Point(r - btnWidth, 0);
            _btnMinimize.Location = new Point(r - btnWidth * 2, 0);
        };

        Controls.Add(_titleBar);
    }

    private Button CreateWindowButton(string text, int x, Color backColor)
    {
        return new Button
        {
            Text = text,
            Location = new Point(x, 0),
            Size = new Size(44, 36),
            FlatStyle = FlatStyle.Flat,
            ForeColor = Theme.SoftSilver,
            BackColor = backColor,
            FlatAppearance = { BorderSize = 0 },
            Font = new Font("Segoe UI", 10F, FontStyle.Regular),
            TextAlign = ContentAlignment.MiddleCenter,
            Cursor = Cursors.Hand,
        };
    }

    private void TitleBar_MouseDown(object? sender, MouseEventArgs e)
    {
        if (e.Button == MouseButtons.Left)
        {
            ReleaseCapture();
            SendMessage(Handle, WM_NCLBUTTONDOWN, (IntPtr)HT_CAPTION, IntPtr.Zero);
        }
    }

    private void ToggleMaximize()
    {
        _isMaximized = !_isMaximized;
        WindowState = _isMaximized ? FormWindowState.Maximized : FormWindowState.Normal;
        UpdateMaximizeButton();
    }

    private void UpdateMaximizeButton()
    {
        _btnMaximize.Text = _isMaximized ? "❐" : "□";
    }

    // ========================================================================
    // HEADER
    // ========================================================================
    private void BuildHeader()
    {
        _headerPanel = new Panel
        {
            Dock = DockStyle.Top,
            Height = 70,
            BackColor = Theme.Graphite,
        };

        _logoPicture = new PictureBox
        {
            Size = new Size(48, 48),
            Location = new Point(16, 11),
            BackColor = Color.Transparent,
            SizeMode = PictureBoxSizeMode.Zoom,
        };
        _logoPicture.Paint += LogoPicture_Paint;

        _brandLabel = new Label
        {
            Text = "VEXORA",
            Font = Theme.LogoFont,
            ForeColor = Theme.ElectricViolet,
            AutoSize = false,
            Size = new Size(160, 32),
            Location = new Point(72, 8),
            TextAlign = ContentAlignment.MiddleLeft,
        };

        _taglineLabel = new Label
        {
            Text = "Precision. Velocity. Control.",
            Font = Theme.SubtitleFont,
            ForeColor = Theme.MutedSilver,
            AutoSize = false,
            Size = new Size(240, 18),
            Location = new Point(74, 44),
        };

        _headerPanel.Controls.Add(_logoPicture);
        _headerPanel.Controls.Add(_brandLabel);
        _headerPanel.Controls.Add(_taglineLabel);

        Controls.Add(_headerPanel);
    }

    private void LogoPicture_Paint(object? sender, PaintEventArgs e)
    {
        Theme.DrawVLogo(e.Graphics, _logoPicture.ClientRectangle, Theme.ElectricViolet, Theme.CyanGlow, 4F);
    }

    // ========================================================================
    // NAVIGATION SIDEBAR
    // ========================================================================
    private void BuildNavigationSidebar()
    {
        _sidebar = new Panel
        {
            Dock = DockStyle.Left,
            Width = _sidebarExpandedWidth,
            BackColor = Theme.Graphite,
        };

        _btnToggleSidebar = new Button
        {
            Text = "◀",
            Dock = DockStyle.Top,
            Height = 40,
            FlatStyle = FlatStyle.Flat,
            ForeColor = Theme.SoftSilver,
            BackColor = Theme.Graphite,
            FlatAppearance = { BorderSize = 0 },
            Font = new Font("Segoe UI", 10F, FontStyle.Regular),
            TextAlign = ContentAlignment.MiddleCenter,
            Cursor = Cursors.Hand,
        };
        _btnToggleSidebar.Click += (_, _) => ToggleSidebar();

        var sidebarBrand = new Panel
        {
            Dock = DockStyle.Top,
            Height = 70,
            BackColor = Theme.Obsidian,
        };
        var sidebarLogo = new PictureBox
        {
            Size = new Size(32, 32),
            Location = new Point(14, 19),
            BackColor = Color.Transparent,
            SizeMode = PictureBoxSizeMode.Zoom,
        };
        sidebarLogo.Paint += (_, e) => Theme.DrawVLogo(e.Graphics, sidebarLogo.ClientRectangle, Theme.ElectricViolet, Theme.CyanGlow, 3F);
        var sidebarBrandText = new Label
        {
            Text = "VEXORA",
            Font = new Font("Segoe UI", 11F, FontStyle.Bold),
            ForeColor = Theme.ElectricViolet,
            AutoSize = false,
            Size = new Size(120, 24),
            Location = new Point(54, 14),
            TextAlign = ContentAlignment.MiddleLeft,
        };
        sidebarBrand.Controls.Add(sidebarLogo);
        sidebarBrand.Controls.Add(sidebarBrandText);

        var navContainer = new Panel
        {
            Dock = DockStyle.Fill,
            BackColor = Theme.Graphite,
            AutoScroll = true,
        };

        var navItems = new[]
        {
            ("Executor",   "▶",  "Executor / Script Editor"),
            ("Library",    "📚", "Script Library"),
            ("Settings",   "⚙",  "Settings"),
            ("Themes",     "🎨", "Themes"),
            ("Logs",       "📋", "Logs"),
            ("About",      "ℹ",  "About"),
        };


        foreach (var (key, icon, tooltip) in navItems)
        {
            var btn = new Button
            {
                Text = $"  {icon}  {key}",
                Height = 52,
                FlatStyle = FlatStyle.Flat,
                ForeColor = Theme.MutedSilver,
                BackColor = Theme.Graphite,
                FlatAppearance = { BorderSize = 0 },
                Font = Theme.NavFont,
                TextAlign = ContentAlignment.MiddleLeft,
                Cursor = Cursors.Hand,
                Dock = DockStyle.Top,
                Tag = key,
            };
            btn.MouseEnter += (_, _) =>
            {
                if (btn.Tag?.ToString() != _activeSection)
                {
                    btn.BackColor = Theme.SurfaceHover;
                    btn.ForeColor = Theme.SoftSilver;
                }
            };
            btn.MouseLeave += (_, _) =>
            {
                if (btn.Tag?.ToString() != _activeSection)
                {
                    btn.BackColor = Theme.Graphite;
                    btn.ForeColor = Theme.MutedSilver;
                }
            };
            btn.Click += (_, _) => ShowSection(key);

            navContainer.Controls.Add(btn);
            btn.BringToFront();
            _navButtons[key] = btn;

        }

        _sidebar.Controls.Add(navContainer);
        _sidebar.Controls.Add(sidebarBrand);
        _sidebar.Controls.Add(_btnToggleSidebar);

        Controls.Add(_sidebar);
    }

    private void ToggleSidebar()
    {
        _isSidebarCollapsed = !_isSidebarCollapsed;
        _sidebar.Width = _isSidebarCollapsed ? _sidebarCollapsedWidth : _sidebarExpandedWidth;
        _btnToggleSidebar.Text = _isSidebarCollapsed ? "▶" : "◀";

        foreach (var (key, btn) in _navButtons)
        {
            btn.Text = _isSidebarCollapsed
                ? GetIcon(key)
                : $"  {GetIcon(key)}  {key}";
        }
    }

    private static string GetIcon(string key) => key switch
    {
        "Executor" => "▶",
        "Library" => "📚",
        "Settings" => "⚙",
        "Themes" => "🎨",
        "Logs" => "📋",
        "About" => "ℹ",
        _ => "•",
    };

    private void SetActiveNav(string section)
    {
        _activeSection = section;
        foreach (var (key, btn) in _navButtons)
        {
            bool isActive = key == section;
            btn.BackColor = isActive ? Theme.ElectricViolet : Theme.Graphite;
            btn.ForeColor = isActive ? Theme.Obsidian : Theme.MutedSilver;
            btn.Text = _isSidebarCollapsed
                ? GetIcon(key)
                : $"  {GetIcon(key)}  {key}";
        }
    }

    // ========================================================================
    // CONTENT AREA
    // ========================================================================
    private void BuildContentArea()
    {
        _contentArea = new Panel
        {
            Dock = DockStyle.Fill,
            BackColor = Theme.Obsidian,
        };
        Controls.Add(_contentArea);
    }

    private void ShowSection(string section)
    {
        SetActiveNav(section);
        _contentArea.Controls.Clear();

        Panel panel = section switch
        {
            "Executor" => _executorPanel ??= BuildExecutor(),
            "Library" => _libraryPanel ??= BuildLibrary(),
            "Settings" => _settingsPanel ??= BuildSettings(),
            "Themes" => _themesPanel ??= new ThemesPanel(),
            "Logs" => _logsPanel ??= new LogsPanel(_consolePanel!),
            "About" => _aboutPanel ??= new AboutPanel(),
            _ => _executorPanel ??= BuildExecutor(),
        };

        panel.Dock = DockStyle.Fill;
        _contentArea.Controls.Add(panel);
        panel.BringToFront();
    }

    private LibraryPanel BuildLibrary()
    {
        var library = new LibraryPanel();
        library.ScriptOpenRequested += path =>
        {
            if (_executorPanel!.LoadScript(path))
                ShowSection("Executor");
        };
        return library;
    }

    private ExecutorPanel BuildExecutor()
    {
        var executor = new ExecutorPanel(_consolePanel!);
        executor.ApplySettings(_settings.Settings);
        return executor;
    }

    private SettingsPanel BuildSettings()
    {
        var settings = new SettingsPanel(_settings);
        settings.SettingsChanged += () => _executorPanel?.ApplySettings(_settings.Settings);
        return settings;
    }

    // ========================================================================
    // CONSOLE PANEL
    // ========================================================================
    private void BuildConsolePanel()
    {
        _consolePanel = new ConsolePanel
        {
            Dock = DockStyle.Bottom,
            Height = 120,
            BackColor = Theme.Obsidian,
        };
        Controls.Add(_consolePanel);

        _consolePanel.Log("[Vexora] v1.0.0 initialized.");
        _consolePanel.Log("[Vexora] Ready.");
    }

    public void Log(string message, Color? color = null)
    {
        _consolePanel?.Log(message, color);
    }

    // ========================================================================
    // SETTINGS
    // ========================================================================
    private void ApplySettings()
    {
        Size = new Size((int)_settings.Settings.WindowWidth, (int)_settings.Settings.WindowHeight);
    }
}

