using System.Diagnostics;
using System.Drawing.Drawing2D;

namespace VexoraApp;

internal sealed class WorkspaceOverview : Panel
{
    private readonly ExecutorPanel _editor;
    private readonly SettingsManager _settings;
    private readonly ConsolePanel _console;
    private readonly string _section;
    private readonly Action<string> _navigate;
    private readonly Label _runtime = new() { AutoSize = false, ForeColor = Theme.SoftSilver, Font = Theme.NavFont, BackColor = Color.Transparent };
    private readonly Label _activity = new() { AutoSize = false, ForeColor = Theme.SoftSilver, Font = Theme.NavFont, BackColor = Color.Transparent };
    private readonly Label _roblox = new() { AutoSize = false, ForeColor = Theme.SoftSilver, Font = Theme.NavFont, BackColor = Color.Transparent };
    private readonly Label _injection = new() { AutoSize = false, ForeColor = Theme.SoftSilver, Font = Theme.NavFont, BackColor = Color.Transparent };
    private readonly ListBox _files = new();
    private readonly Label _emptyFiles = new() { Text = "Open a script or mark one as a favorite to see it here.",
        ForeColor = Theme.MutedSilver, BackColor = Color.FromArgb(14, 16, 24), TextAlign = ContentAlignment.MiddleCenter,
        Font = Theme.NavFont, Dock = DockStyle.Fill };
    private readonly System.Windows.Forms.Timer _refresh = new() { Interval = 1500 };
    private readonly CancellationTokenSource _lifetime = new();
    private readonly FlowLayoutPanel _stack;
    private readonly FlowLayoutPanel _actions;
    private readonly Panel _cards;
    private readonly GradientPanel _hero;
    private GradientPanel? _filesCard;

    public WorkspaceOverview(ExecutorPanel editor, SettingsManager settings, ConsolePanel console,
        string section, Action<string> navigate)
    {
        (_editor, _settings, _console, _section, _navigate) = (editor, settings, console, section, navigate);
        BackColor = Theme.Obsidian;
        AutoScroll = true;
        DoubleBuffered = true;

        _stack = new FlowLayoutPanel
        {
            Dock = DockStyle.Top, AutoSize = true, AutoSizeMode = AutoSizeMode.GrowAndShrink,
            WrapContents = false, FlowDirection = FlowDirection.TopDown,
            Padding = new Padding(18, 14, 18, 20), BackColor = Theme.Obsidian,
        };

        _hero = BuildHero();
        _stack.Controls.Add(_hero);

        _actions = BuildActions();
        _stack.Controls.Add(_actions);

        _cards = new Panel
        {
            AutoSize = false, BackColor = Color.Transparent, Margin = new Padding(0, 0, 0, 6),
        };
        BuildCards();
        _stack.Controls.Add(_cards);

        if (section != "Tools")
            _stack.Controls.Add(BuildFilesCard());

        Controls.Add(_stack);

        SizeChanged += (_, _) => UpdateWidths();
        HandleCreated += (_, _) => UpdateWidths();
        _refresh.Tick += (_, _) => RefreshMetrics();
        VisibleChanged += (_, _) =>
        {
            if (Visible) { UpdateWidths(); RefreshFiles(); RefreshMetrics(); _refresh.Start(); }
            else _refresh.Stop();
        };
        Disposed += (_, _) => { _refresh.Dispose(); _lifetime.Cancel(); _lifetime.Dispose(); };
        RefreshFiles();
        RefreshMetrics();
        UpdateWidths();
    }

    private int Scale(int value) => Math.Max(1, (int)Math.Round(value * DeviceDpi / 96.0));

    private GradientPanel BuildHero()
    {
        bool tools = _section == "Tools";
        var hero = new GradientPanel
        {
            Height = Scale(168), Radius = 14, Glow = true,
            StartColor = Color.FromArgb(31, 19, 63), EndColor = Color.FromArgb(10, 31, 48),
            BorderColor = Color.FromArgb(72, 93, 142), BorderWidth = 1.2f,
            Margin = new Padding(0, 0, 0, 10), Padding = new Padding(0),
        };
        hero.Paint += (_, e) =>
        {
            var g = e.Graphics;
            g.SmoothingMode = SmoothingMode.AntiAlias;
            VexoraVisual.DrawGlow(g, new Point(hero.Width - Scale(90), Scale(20)), Scale(130), Theme.CyanGlow, 40);
            VexoraVisual.DrawGlow(g, new Point(Scale(50), hero.Height + Scale(10)), Scale(110), Theme.ElectricViolet, 48);
            using var gridPen = new Pen(Color.FromArgb(20, Theme.CyanGlow), 1f);
            for (int x = hero.Width - Scale(280); x < hero.Width; x += Scale(24))
                g.DrawLine(gridPen, x, Scale(16), x + Scale(60), hero.Height - Scale(12));
            // Decorative orbiting rings on the right.
            var ringRect = new Rectangle(hero.Width - Scale(150), hero.Height / 2 - Scale(44), Scale(88), Scale(88));
            using var ringPen = new Pen(Color.FromArgb(64, Theme.CyanGlow), 1.4f);
            g.DrawEllipse(ringPen, ringRect);
            using var innerRing = new Pen(Color.FromArgb(90, Theme.ElectricViolet), 1.4f);
            g.DrawEllipse(innerRing, Rectangle.Inflate(ringRect, -Scale(14), -Scale(14)));
            using var dot = new SolidBrush(Theme.CyanGlow);
            g.FillEllipse(dot, ringRect.Right - Scale(11), ringRect.Top + Scale(10), Scale(7), Scale(7));
        };

        var content = new FlowLayoutPanel
        {
            Dock = DockStyle.Fill, FlowDirection = FlowDirection.TopDown, WrapContents = false,
            BackColor = Color.Transparent, Padding = new Padding(Scale(22), Scale(16), Scale(170), Scale(12)),
        };
        var eyebrow = new Label
        {
            Text = tools ? "VEXORA  //  DEPLOYMENT CENTER" : "VEXORA  //  COMMAND CENTER",
            AutoSize = true, ForeColor = Theme.CyanGlow, Font = Theme.StatusFont,
            BackColor = Color.Transparent, Margin = new Padding(0, 0, 0, 4),
        };
        var title = new Label
        {
            Text = tools ? "Deploy to Roblox. Verify everything." : "Execute beyond limits.",
            AutoSize = true, ForeColor = Theme.SoftSilver, Font = Theme.LogoFont,
            BackColor = Color.Transparent, Margin = new Padding(0, 0, 0, 4),
        };
        var subtitle = new Label
        {
            Text = tools
                ? "Threadless Roblox injection, DLL tooling, runtime health and live diagnostics."
                : "Standalone Luau workspace  ·  Roblox target toolkit  ·  Live console and diagnostics.",
            AutoSize = true, ForeColor = Color.FromArgb(186, 198, 219), Font = Theme.SubtitleFont,
            BackColor = Color.Transparent, Margin = new Padding(0, 0, 0, 10),
        };
        content.Controls.Add(eyebrow);
        content.Controls.Add(title);
        content.Controls.Add(subtitle);

        var chips = new FlowLayoutPanel { AutoSize = true, WrapContents = false, BackColor = Color.Transparent, Margin = new Padding(0) };
        bool runtimeReady = HostConnection.CheckDeployment() is null;
        bool injectorReady = ProcessInjector.CheckDeployment() is null;
        chips.Controls.Add(Chip(runtimeReady ? "●  RUNTIME READY" : "●  RUNTIME MISSING", runtimeReady ? Theme.CyanGlow : Theme.ErrorRed));
        chips.Controls.Add(Chip(injectorReady ? "●  INJECTOR READY" : "●  INJECTOR MISSING", injectorReady ? Theme.SuccessGreen : Theme.ErrorRed));
        chips.Controls.Add(Chip($"◆  VERSION {typeof(WorkspaceOverview).Assembly.GetName().Version?.ToString(3)}", Theme.SoftSilver));
        content.Controls.Add(chips);
        hero.Controls.Add(content);
        return hero;
    }

    private static Label Chip(string text, Color color)
    {
        var chip = new Label
        {
            Text = text + "  ", AutoSize = true, ForeColor = color, BackColor = Color.FromArgb(34, 40, 58),
            Font = Theme.StatusFont, Padding = new Padding(7, 4, 7, 4), Margin = new Padding(0, 0, 6, 0),
        };
        return chip;
    }

    private FlowLayoutPanel BuildActions()
    {
        var actions = new FlowLayoutPanel
        {
            AutoSize = true, AutoSizeMode = AutoSizeMode.GrowAndShrink, WrapContents = true,
            BackColor = Color.Transparent, Margin = new Padding(0, 0, 0, 6),
        };
        Button Add(string title, Action? invoke, bool primary = false)
        {
            var button = new NeonButton
            {
                Text = title, AutoSize = true, Height = Scale(34), Font = Theme.NavFont,
                BackColor = primary ? Theme.ElectricViolet : Theme.SurfaceHover,
                ForeColor = primary ? Color.White : Theme.SoftSilver,
                OutlineColor = primary ? Color.FromArgb(176, 140, 255) : Theme.SurfaceBorder,
                Margin = new Padding(0, 0, Scale(8), Scale(8)), Padding = new Padding(Scale(8), 0, Scale(8), 0),
            };
            if (invoke != null) button.Click += (_, _) => invoke();
            actions.Controls.Add(button);
            return button;
        }

        if (_section != "Tools")
        {
            Add("New script", () => { _navigate("Executor"); _editor.NewScript(); }, primary: true);
            Add("Open script", () => { _navigate("Executor"); _editor.OpenFile(); });
            Add("Library", () => _navigate("Library"));
            Add("Console", () => _navigate("Logs"));
            Add("Settings", () => _navigate("Settings"));
        }
        if (_section == "Tools")
            Add("Inject DLL into process…", () => ProcessInjectionDialog.ShowDialog(FindForm(), _console), primary: true);
        else
            Add("Inject into Roblox…", () => ProcessInjectionDialog.ShowDialog(FindForm(), _console));
        Add("Diagnostics", () => _navigate("Diagnostics"));
        var health = Add("Check runtime health", null);
        health.Click += async (_, _) => await CheckHealth(health);
        return actions;
    }

    private void BuildCards()
    {
        var runtimeCard = CreateCard("RUNTIME", "LOCAL", Theme.CyanGlow, _runtime);
        var activityCard = CreateCard("SESSION", "LIVE", Theme.SuccessGreen, _activity);
        var robloxCard = CreateCard("ROBLOX TARGET", "HYPERION", Theme.ElectricViolet, _roblox);
        var injectionCard = CreateCard("LAST INJECTION", "HELPER", Theme.WarningAmber, _injection);
        _cards.Controls.AddRange([runtimeCard, activityCard, robloxCard, injectionCard]);
    }

    private MetricCard CreateCard(string title, string badge, Color accent, Label body)
    {
        var card = new MetricCard(title, badge, accent)
        {
            Height = Scale(166), Margin = new Padding(0, 0, Scale(10), Scale(10)),
            Padding = new Padding(Scale(16), Scale(38), Scale(16), Scale(12)),
        };
        body.Dock = DockStyle.Fill;
        body.Margin = new Padding(0);
        card.AddBody(body);
        return card;
    }

    private GradientPanel BuildFilesCard()
    {
        var card = new GradientPanel
        {
            Height = Scale(188), Radius = 11, StartColor = Color.FromArgb(25, 28, 39),
            EndColor = Color.FromArgb(15, 17, 25), BorderColor = Color.FromArgb(44, 51, 68),
            Padding = new Padding(Scale(16), Scale(38), Scale(16), Scale(14)),
            Margin = new Padding(0, 0, 0, 10),
        };
        card.Paint += (_, e) =>
        {
            using var titleFont = new Font(Theme.StatusFont, FontStyle.Bold);
            TextRenderer.DrawText(e.Graphics, "RECENT & FAVORITE SCRIPTS", titleFont,
                new Rectangle(Scale(16), Scale(12), card.Width - Scale(32), Scale(18)),
                Theme.CyanGlow, TextFormatFlags.Left | TextFormatFlags.VerticalCenter | TextFormatFlags.NoPrefix);
        };
        _files.Dock = DockStyle.Fill;
        _files.BorderStyle = BorderStyle.None;
        _files.BackColor = Color.FromArgb(14, 16, 24);
        _files.ForeColor = Theme.SoftSilver;
        _files.Font = Theme.NavFont;
        _files.IntegralHeight = false;
        _files.DoubleClick += (_, _) => OpenSelected();
        _files.KeyDown += (_, e) => { if (e.KeyCode == Keys.Enter) OpenSelected(); };
        var host = new Panel { Dock = DockStyle.Fill, BackColor = Color.FromArgb(14, 16, 24) };
        host.Controls.Add(_files);
        host.Controls.Add(_emptyFiles);
        card.Controls.Add(host);
        _filesCard = card;
        return card;
    }

    private void UpdateWidths()
    {
        if (IsDisposed || _hero is null || _actions is null || _cards is null) return;
        int scroll = VerticalScroll.Visible ? SystemInformation.VerticalScrollBarWidth : 0;
        int padLeft = Scale(18), padRight = Scale(18);
        _stack.Padding = new Padding(padLeft, Scale(14), padRight, Scale(20));
        int available = Math.Max(Scale(360), ClientSize.Width - padLeft - padRight - scroll - Scale(8));
        _stack.Width = Math.Max(Scale(360), ClientSize.Width - scroll);
        _hero.Width = available;
        _hero.Height = Scale(168);
        _actions.MaximumSize = new Size(available, 0);
        int gap = Scale(10);
        int cardWidth = Math.Max(Scale(240), (available - gap) / 2);
        int cardHeight = Scale(166);
        int index = 0;
        foreach (Control card in _cards.Controls)
        {
            int column = index % 2;
            int row = index / 2;
            card.Bounds = new Rectangle(column * (cardWidth + gap), row * (cardHeight + gap), cardWidth, cardHeight);
            card.Padding = new Padding(Scale(16), Scale(38), Scale(16), Scale(12));
            index++;
        }
        int rows = (_cards.Controls.Count + 1) / 2;
        _cards.Width = available;
        _cards.Height = Math.Max(1, rows * cardHeight + Math.Max(0, rows - 1) * gap);
        if (_filesCard != null)
        {
            _filesCard.Width = available;
            _filesCard.Height = Scale(188);
            _filesCard.Padding = new Padding(Scale(16), Scale(38), Scale(16), Scale(14));
        }
    }

    private void RefreshFiles()
    {
        if (_section == "Tools") return;
        _files.Items.Clear();
        foreach (string path in (_settings.Settings.RecentDocuments ?? []).Concat(_settings.Settings.LibraryFavorites ?? [])
                     .Distinct(StringComparer.OrdinalIgnoreCase).Take(12))
            _files.Items.Add(path);
        _files.Visible = _files.Items.Count > 0;
        _emptyFiles.Visible = _files.Items.Count == 0;
    }

    private void OpenSelected()
    {
        if (_files.SelectedItem is string path && _editor.LoadScript(path)) _navigate("Executor");
    }

    private void RefreshMetrics()
    {
        using var self = Process.GetCurrentProcess();
        string hostPath = Path.Combine(AppContext.BaseDirectory, "Native", "VexoraHost.exe");
        string hostVersion = File.Exists(hostPath) ? FileVersionInfo.GetVersionInfo(hostPath).FileVersion ?? "Unavailable" : "Missing";
        _runtime.Text = $"Vexora {typeof(WorkspaceOverview).Assembly.GetName().Version?.ToString(3)}   ·   Native host {hostVersion}\n" +
            $"{(HostConnection.CheckDeployment() is null ? "Runtime files available" : "Runtime files missing")}   ·   {_editor.ConnectionStatus}   ·   " +
            $"{(ProcessInjector.CheckDeployment() is null ? "Injector available" : "Injector missing")}\n" +
            _editor.HostDetails;
        _activity.Text = $"Application memory: {self.WorkingSet64 / (1024 * 1024)} MiB   ·   Session: {DateTime.Now - self.StartTime:hh\\:mm\\:ss}\n" +
            (_editor.RecentOperations.Length > 0 ? _editor.RecentOperations : _editor.LastOperation);
        int robloxCount = 0;
        int robloxPid = 0;
        try
        {
            var processes = Process.GetProcessesByName("RobloxPlayerBeta");
            robloxCount = processes.Length;
            if (robloxCount > 0) robloxPid = processes[0].Id;
            foreach (var process in processes) process.Dispose();
        }
        catch (InvalidOperationException) { }
        catch (System.ComponentModel.Win32Exception) { }
        _roblox.Text = robloxCount > 0
            ? $"RobloxPlayerBeta detected: {robloxCount} process{(robloxCount == 1 ? "" : "es")} · PID {robloxPid}\n" +
              "Threadless vtable inject is available from Inject into Roblox…"
            : "No RobloxPlayerBeta process found.\nLaunch Roblox, then inject with the threadless vtable path.";
        _injection.Text = ProcessInjector.LastReport;
    }

    private async Task CheckHealth(Button button)
    {
        button.Enabled = false;
        CancellationToken token = _lifetime.Token;
        try
        {
            string output = "";
            string? error = await HostService.ExecuteScriptAsync("print(6 * 7)", message => output = message, token);
            if (IsDisposed) return;
            if (error == null && output == "42") _console.LogSuccess("Runtime health check passed (42).");
            else _console.LogError(error ?? "Unexpected runtime health output.");
        }
        catch (OperationCanceledException) when (token.IsCancellationRequested) { }
        catch (Exception error) { if (!IsDisposed) _console.LogError($"Runtime health check failed: {error.Message}"); }
        finally { if (!IsDisposed) button.Enabled = true; }
    }
}
