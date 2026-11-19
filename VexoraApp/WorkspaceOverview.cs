using System.Diagnostics;

namespace VexoraApp;

internal sealed class WorkspaceOverview : Panel
{
    private readonly ExecutorPanel _editor;
    private readonly SettingsManager _settings;
    private readonly ConsolePanel _console;
    private readonly string _section;
    private readonly Action<string> _navigate;
    private readonly Label _runtime = Metric();
    private readonly Label _activity = Metric();
    private readonly ListBox _files = new();
    private readonly Label _emptyFiles = new() { Text = "Open a script or mark one as a favorite to see it here.",
        AutoSize = true, ForeColor = Theme.MutedSilver };
    private readonly System.Windows.Forms.Timer _refresh = new() { Interval = 1500 };
    private readonly CancellationTokenSource _lifetime = new();

    public WorkspaceOverview(ExecutorPanel editor, SettingsManager settings, ConsolePanel console,
        string section, Action<string> navigate)
    {
        (_editor, _settings, _console, _section, _navigate) = (editor, settings, console, section, navigate);
        BackColor = Theme.Obsidian;
        AutoScroll = true;
        var stack = new FlowLayoutPanel { Dock = DockStyle.Top, AutoSize = true, WrapContents = false,
            FlowDirection = FlowDirection.TopDown, Padding = new Padding(5) };
        var actions = new FlowLayoutPanel { AutoSize = true, WrapContents = true, MaximumSize = new Size(725, 0) };
        Button Add(string title, Action? invoke)
        {
            var button = new Button { Text = title, AutoSize = true, FlatStyle = FlatStyle.Flat,
                BackColor = Theme.SurfaceHover, ForeColor = Theme.SoftSilver, Margin = new Padding(3),
                FlatAppearance = { BorderColor = Theme.SurfaceBorder, MouseOverBackColor = Theme.Graphite } };
            if (invoke != null) button.Click += (_, _) => invoke();
            actions.Controls.Add(button);
            return button;
        }

        if (section != "Tools")
        {
            Add("New script", () => { navigate("Executor"); editor.NewScript(); });
            Add("Open script", () => { navigate("Executor"); editor.OpenFile(); });
            Add("Library", () => navigate("Library"));
            Add("Console", () => navigate("Logs"));
            Add("Settings", () => navigate("Settings"));
        }
        Add("Diagnostics", () => navigate("Diagnostics"));
        var health = Add("Check runtime health", null);
        health.Click += async (_, _) => await CheckHealth(health);
        stack.Controls.Add(actions);
        stack.Controls.Add(Heading(section == "Tools" ? "Deployment and runtime" : "Local runtime"));
        stack.Controls.Add(_runtime);
        if (section == "Dashboard") stack.Controls.Add(new RobloxMonitorPanel());
        if (section != "Tools")
        {
            stack.Controls.Add(Heading("Recent and favorite scripts"));
            _files.Size = new Size(470, 102);
            _files.BackColor = Theme.Graphite;
            _files.ForeColor = Theme.SoftSilver;
            _files.DoubleClick += (_, _) => OpenSelected();
            _files.KeyDown += (_, e) => { if (e.KeyCode == Keys.Enter) OpenSelected(); };
            stack.Controls.Add(_files);
            stack.Controls.Add(_emptyFiles);
        }
        stack.Controls.Add(Heading("Session activity"));
        stack.Controls.Add(_activity);
        Controls.Add(stack);
        SizeChanged += (_, _) => actions.MaximumSize = new Size(Math.Max(240, ClientSize.Width - 28), 0);
        _refresh.Tick += (_, _) => RefreshMetrics();
        VisibleChanged += (_, _) =>
        {
            if (Visible) { RefreshFiles(); RefreshMetrics(); _refresh.Start(); }
            else _refresh.Stop();
        };
        Disposed += (_, _) => { _refresh.Dispose(); _lifetime.Cancel(); _lifetime.Dispose(); };
        RefreshFiles();
        RefreshMetrics();
    }

    private static Label Heading(string text) => new()
    {
        Text = text, AutoSize = true, ForeColor = Theme.CyanGlow, Font = Theme.NavFontBold,
        Margin = new Padding(3, 12, 3, 4),
    };

    private static Label Metric() => new()
    {
        AutoSize = true, ForeColor = Theme.SoftSilver, BackColor = Theme.Graphite,
        Padding = new Padding(10), Font = Theme.NavFont,
    };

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
            $"{(HostConnection.CheckDeployment() is null ? "Runtime files available" : "Runtime files missing")}   ·   {_editor.ConnectionStatus}\n" +
            _editor.HostDetails;
        _activity.Text = $"Application memory: {self.WorkingSet64 / (1024 * 1024)} MiB   ·   Session: {DateTime.Now - self.StartTime:hh\\:mm\\:ss}\n" +
            (_editor.RecentOperations.Length > 0 ? _editor.RecentOperations : _editor.LastOperation);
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
