using System.Drawing.Drawing2D;

namespace VexoraApp;

internal sealed class ProcessInjectionDialog : Form
{
    private readonly ConsolePanel _console;
    private readonly ComboBox _targets = new() { DropDownStyle = ComboBoxStyle.DropDownList, DropDownWidth = 780 };
    private readonly CheckBox _robloxOnly = new() { Text = "Roblox processes only", AutoSize = true, BackColor = Color.Transparent };
    private readonly TextBox _dll = new();
    private readonly ComboBox _methods = new() { DropDownStyle = ComboBoxStyle.DropDownList };
    private readonly TextBox _result = new()
    {
        Multiline = true, ReadOnly = true, ScrollBars = ScrollBars.Vertical,
        BackColor = Color.FromArgb(13, 15, 23), ForeColor = Theme.SoftSilver, Font = Theme.ConsoleFont,
        BorderStyle = BorderStyle.FixedSingle,
    };
    private readonly Label _helper = new() { AutoSize = false, Font = Theme.StatusFont, BackColor = Color.Transparent };
    private readonly Label _hint = new() { AutoSize = false, Font = Theme.StatusFont, ForeColor = Theme.MutedSilver, BackColor = Color.Transparent };
    private readonly NeonButton _inject = new() { Text = "Inject", AutoSize = false, CornerRadius = 8, Font = Theme.NavFontBold };
    private readonly NeonButton _refresh = new() { Text = "Refresh processes", AutoSize = false, CornerRadius = 8, Font = Theme.StatusFont };
    private readonly NeonButton _browse = new() { Text = "Browse…", AutoSize = false, CornerRadius = 8, Font = Theme.StatusFont };
    private readonly NeonButton _close = new() { Text = "Close", AutoSize = false, CornerRadius = 8, Font = Theme.StatusFont };
    private CancellationTokenSource? _injection;
    private IReadOnlyList<InjectionTarget> _allTargets = [];

    public ProcessInjectionDialog(ConsolePanel console)
    {
        _console = console;
        Text = "Process injection";
        StartPosition = FormStartPosition.CenterParent;
        FormBorderStyle = FormBorderStyle.FixedDialog;
        MaximizeBox = false;
        MinimizeBox = false;
        ShowInTaskbar = false;
        ClientSize = new Size(700, 552);
        BackColor = Theme.Graphite;
        ForeColor = Theme.SoftSilver;
        Font = Theme.NavFont;
        DoubleBuffered = true;

        var header = BuildHeader();
        Controls.Add(header);

        var targetLabel = Label("Target process", 18, 94);
        _targets.Location = new Point(18, 116);
        _targets.Size = new Size(586, 30);
        _targets.BackColor = Color.FromArgb(20, 22, 33);
        _targets.ForeColor = Theme.SoftSilver;
        _targets.FlatStyle = FlatStyle.Flat;
        _targets.SelectedIndexChanged += (_, _) => { UpdateActionState(); UpdateHint(); };
        _refresh.Location = new Point(612, 115);
        _refresh.Size = new Size(70, 31);
        StyleButton(_refresh, Theme.SurfaceHover);
        _refresh.Click += (_, _) => ReloadTargets();

        _robloxOnly.Location = new Point(18, 154);
        _robloxOnly.ForeColor = Theme.SoftSilver;
        _robloxOnly.Font = Theme.StatusFont;
        _robloxOnly.CheckedChanged += (_, _) => RefreshTargets();

        var dllLabel = Label("DLL path", 18, 186);
        _dll.Location = new Point(18, 208);
        _dll.Size = new Size(586, 30);
        _dll.BackColor = Color.FromArgb(20, 22, 33);
        _dll.ForeColor = Theme.SoftSilver;
        _dll.BorderStyle = BorderStyle.FixedSingle;
        _dll.Font = Theme.ConsoleFont;
        _dll.Text = Path.Combine(AppContext.BaseDirectory, "Native", "VexoraRuntime.dll");
        _dll.TextChanged += (_, _) => UpdateActionState();
        _browse.Location = new Point(612, 207);
        _browse.Size = new Size(70, 31);
        StyleButton(_browse, Theme.SurfaceHover);
        _browse.Click += (_, _) => BrowseDll();

        var methodLabel = Label("Injection method", 18, 246);
        _methods.Location = new Point(18, 268);
        _methods.Size = new Size(372, 30);
        _methods.BackColor = Color.FromArgb(20, 22, 33);
        _methods.ForeColor = Theme.SoftSilver;
        _methods.FlatStyle = FlatStyle.Flat;
        _methods.Items.AddRange([
            new MethodItem(InjectionMethod.Auto, "Auto (Roblox vtable for RPB, then thread hijack / native thread)"),
            new MethodItem(InjectionMethod.RobloxVtable, "Roblox threadless vtable (CFG bitmap + Heartbeat job)"),
            new MethodItem(InjectionMethod.ThreadHijack, "Thread hijack (no new remote thread)"),
            new MethodItem(InjectionMethod.NtCreateThreadEx, "NtCreateThreadEx"),
            new MethodItem(InjectionMethod.CreateRemoteThread, "CreateRemoteThread (classic)"),
        ]);
        _methods.SelectedIndex = 0;
        _methods.SelectedIndexChanged += (_, _) => UpdateHint();

        _helper.Location = new Point(402, 274);
        _helper.Size = new Size(280, 22);
        _helper.AutoEllipsis = true;
        _helper.Text = ProcessInjector.CheckDeployment() ?? "VexoraInjector.exe is available.";
        _helper.ForeColor = ProcessInjector.CheckDeployment() is null ? Theme.MutedSilver : Theme.WarningAmber;

        _hint.Location = new Point(18, 306);
        _hint.Size = new Size(664, 34);

        _inject.Location = new Point(18, 350);
        _inject.Size = new Size(116, 36);
        StyleButton(_inject, Theme.ElectricViolet);
        _inject.ForeColor = Color.White;
        _inject.Click += async (_, _) => await InjectSelectedAsync();
        _close.Location = new Point(612, 350);
        _close.Size = new Size(70, 36);
        StyleButton(_close, Theme.SurfaceHover);
        _close.Click += (_, _) => Close();
        CancelButton = _close;

        var resultLabel = Label("Result", 18, 398);
        _result.Location = new Point(18, 420);
        _result.Size = new Size(664, 114);
        _result.Anchor = AnchorStyles.Top | AnchorStyles.Left | AnchorStyles.Right | AnchorStyles.Bottom;

        Controls.AddRange([header, targetLabel, _targets, _refresh, _robloxOnly, dllLabel, _dll, _browse,
            methodLabel, _methods, _helper, _hint, _inject, _close, resultLabel, _result]);
        AcceptButton = _inject;
        FormClosing += (_, _) => _injection?.Cancel();
        ReloadTargets();
        UpdateActionState();
        UpdateHint();
    }

    private Label Label(string text, int x, int y) => new()
    {
        Text = text, AutoSize = true, Location = new Point(x, y),
        ForeColor = Theme.MutedSilver, Font = Theme.StatusFont, BackColor = Color.Transparent,
    };

    private GradientPanel BuildHeader()
    {
        var header = new GradientPanel
        {
            Location = new Point(0, 0), Size = new Size(700, 78), Radius = 0,
            StartColor = Color.FromArgb(33, 20, 66), EndColor = Color.FromArgb(11, 38, 58),
            Mode = LinearGradientMode.Horizontal,
        };
        header.Paint += (_, e) =>
        {
            e.Graphics.SmoothingMode = SmoothingMode.AntiAlias;
            VexoraVisual.DrawGlow(e.Graphics, new Point(header.Width - 70, 10), 100, Theme.CyanGlow, 42);
            VexoraVisual.DrawGlow(e.Graphics, new Point(40, header.Height), 90, Theme.ElectricViolet, 46);
            // Small diamond mark suggesting a Roblox tile.
            using var diamond = new SolidBrush(Color.FromArgb(210, Theme.ElectricViolet));
            var points = new[]
            {
                new Point(header.Width - 70, 18), new Point(header.Width - 48, 36),
                new Point(header.Width - 70, 54), new Point(header.Width - 92, 36),
            };
            e.Graphics.FillPolygon(diamond, points);
            using var diamondInner = new SolidBrush(Theme.CyanGlow);
            var inner = new[]
            {
                new Point(header.Width - 70, 27), new Point(header.Width - 58, 36),
                new Point(header.Width - 70, 45), new Point(header.Width - 82, 36),
            };
            e.Graphics.FillPolygon(diamondInner, inner);
            using var border = new Pen(Color.FromArgb(90, Theme.CyanGlow));
            e.Graphics.DrawLine(border, 0, header.Height - 1, header.Width, header.Height - 1);
        };
        var title = new Label
        {
            Text = "ROBLOX  /  PROCESS INJECTION", AutoSize = true, Location = new Point(18, 14),
            Font = new Font("Segoe UI", 12F, FontStyle.Bold), ForeColor = Theme.SoftSilver, BackColor = Color.Transparent,
        };
        var subtitle = new Label
        {
            Text = "Threadless vtable + CFG bitmap path for RobloxPlayerBeta  ·  generic x64 DLL fallback",
            AutoSize = true, Location = new Point(20, 44),
            Font = Theme.StatusFont, ForeColor = Color.FromArgb(186, 198, 219), BackColor = Color.Transparent,
        };
        header.Controls.Add(title);
        header.Controls.Add(subtitle);
        return header;
    }

    public static void ShowDialog(IWin32Window? owner, ConsolePanel console)
    {
        using var dialog = new ProcessInjectionDialog(console);
        if (owner != null) dialog.ShowDialog(owner);
        else dialog.ShowDialog();
    }

    private static void StyleButton(Button button, Color background)
    {
        button.FlatStyle = FlatStyle.Flat;
        button.FlatAppearance.BorderSize = 0;
        button.BackColor = background;
        button.ForeColor = Theme.SoftSilver;
        button.Cursor = Cursors.Hand;
    }

    private void BrowseDll()
    {
        using var dialog = new OpenFileDialog
        {
            Title = "Choose a DLL to inject",
            Filter = "DLL files (*.dll)|*.dll|All files (*.*)|*.*",
            CheckFileExists = true,
        };
        string current = _dll.Text.Trim();
        if (File.Exists(current)) dialog.InitialDirectory = Path.GetDirectoryName(current);
        else if (Directory.Exists(Path.GetDirectoryName(current))) dialog.InitialDirectory = Path.GetDirectoryName(current);
        if (dialog.ShowDialog(this) == DialogResult.OK) _dll.Text = dialog.FileName;
    }

    private void ReloadTargets()
    {
        _allTargets = ProcessInjector.ListTargets();
        RefreshTargets();
    }

    private void RefreshTargets()
    {
        int? previousPid = (_targets.SelectedItem as InjectionTarget)?.Pid;
        var visible = _allTargets.Where(target => !_robloxOnly.Checked || target.IsRobloxPlayer || target.Pid == Environment.ProcessId)
            .ToArray();
        _targets.BeginUpdate();
        try
        {
            _targets.Items.Clear();
            foreach (var target in visible) _targets.Items.Add(target);
            int selected = Array.FindIndex(visible, target => target.Pid == previousPid);
            if (selected < 0)
                selected = Array.FindIndex(visible, target => target.IsRobloxPlayer);
            if (selected >= 0) _targets.SelectedIndex = selected;
            else if (_targets.Items.Count > 0) _targets.SelectedIndex = 0;
            else SetResult(_robloxOnly.Checked
                ? "No RobloxPlayerBeta.exe process is running. Launch Roblox, then clear “Roblox processes only” to show every process."
                : "No target processes were found.");
        }
        finally { _targets.EndUpdate(); }
        UpdateActionState();
        UpdateHint();
    }

    private void UpdateHint()
    {
        if (IsDisposed) return;
        bool roblox = (_targets.SelectedItem as InjectionTarget)?.IsRobloxPlayer == true;
        var method = _methods.SelectedItem is MethodItem item ? item.Method : InjectionMethod.Auto;
        string text = method switch
        {
            InjectionMethod.RobloxVtable when !roblox => "Roblox vtable requires RobloxPlayerBeta.exe (not RobloxCrashHandler) loaded in the selected process.",
            InjectionMethod.RobloxVtable => "Threadless path: scans RobloxPlayerBeta for the CFG bitmap and Heartbeat job vtable, then swaps a read-only shadow vtable.",
            InjectionMethod.ThreadHijack => "Thread hijack: pauses one existing target thread, calls LoadLibraryW on a private RX shellcode page, then resumes it.",
            InjectionMethod.NtCreateThreadEx => "NtCreateThreadEx: creates a native remote thread (use the hidden-thread option from the CLI if needed).",
            InjectionMethod.CreateRemoteThread => "CreateRemoteThread: classic Win32 LoadLibraryW injection; simplest, but the most visible to anti-cheat.",
            _ when roblox => "Roblox target selected — Auto uses the threadless vtable path first (CFG bitmap + Heartbeat job), then falls back to generic injection.",
            _ => "Auto uses thread hijack first, then falls back to a native remote thread if hijack setup fails.",
        };
        _hint.Text = text;
    }

    private void UpdateActionState()
    {
        bool ready = _targets.SelectedItem is InjectionTarget && !string.IsNullOrWhiteSpace(_dll.Text)
            && _injection is null && ProcessInjector.CheckDeployment() is null;
        _inject.Enabled = ready;
        _inject.BackColor = ready ? Theme.ElectricViolet : Theme.SurfaceHover;
        _inject.Invalidate();
    }

    private void SetResult(string text)
    {
        if (!IsDisposed) _result.Text = text.ReplaceLineEndings(Environment.NewLine);
    }

    private async Task InjectSelectedAsync()
    {
        if (_targets.SelectedItem is not InjectionTarget target || _injection != null) return;
        var method = _methods.SelectedItem is MethodItem item ? item.Method : InjectionMethod.Auto;
        using var cancellation = new CancellationTokenSource();
        _injection = cancellation;
        UpdateActionState();
        SetResult($"Injecting {Path.GetFileName(_dll.Text)} into {target.Name} (PID {target.Pid})…");
        try
        {
            var outcome = await ProcessInjector.InjectAsync(target.Pid, _dll.Text, method, cancellation.Token);
            if (IsDisposed) return;
            SetResult(outcome.Message + (string.IsNullOrWhiteSpace(outcome.Diagnostic) ? "" : "\n\n" + outcome.Diagnostic));
            if (outcome.Success) _console.LogSuccess(outcome.Message);
            else _console.LogError(outcome.Message);
        }
        catch (OperationCanceledException)
        {
            if (!IsDisposed) SetResult("Injection cancelled.");
        }
        catch (Exception error)
        {
            if (!IsDisposed) SetResult($"Injection failed: {error.Message}");
            _console.LogError($"Injection failed: {error.Message}");
        }
        finally
        {
            _injection = null;
            if (!IsDisposed) UpdateActionState();
        }
    }

    private sealed record MethodItem(InjectionMethod Method, string Label)
    {
        public override string ToString() => Label;
    }
}
