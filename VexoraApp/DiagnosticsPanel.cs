using System.Diagnostics;
namespace VexoraApp;

internal sealed class DiagnosticsPanel : Panel
{
    private readonly ExecutorPanel _editor;
    private readonly ConsolePanel _console;
    private readonly TextBox _details;
    public DiagnosticsPanel(ExecutorPanel editor, ConsolePanel console, Action activateEditor)
    {
        _editor = editor;
        _console = console;
        BackColor = Theme.Graphite;
        Padding = new Padding(12);
        var title = new Label { Text = "Diagnostics", Dock = DockStyle.Top, Height = 36,
            ForeColor = Theme.SoftSilver, Font = Theme.TitleFont };
        _details = new TextBox { Dock = DockStyle.Fill, BackColor = Theme.Obsidian, ForeColor = Theme.SoftSilver,
            Font = Theme.NavFont, Multiline = true, ReadOnly = true, ScrollBars = ScrollBars.Vertical };
        var actions = new FlowLayoutPanel { Dock = DockStyle.Bottom, AutoSize = true, WrapContents = true };
        void Add(string label, Action action)
        {
            var button = new Button { Text = label, AutoSize = true, FlatStyle = FlatStyle.Flat,
                BackColor = Theme.SurfaceHover, ForeColor = Theme.SoftSilver };
            button.Click += (_, _) => action();
            actions.Controls.Add(button);
        }
        Add("Go to error", () =>
        {
            activateEditor();
            if (!_editor.NavigateToLastError()) _console.LogInfo("No error location is available in an open script.");
        });
        Add("Export diagnostics", Export);
        Controls.Add(_details);
        Controls.Add(actions);
        Controls.Add(title);
        VisibleChanged += (_, _) => { if (Visible) RefreshDetails(); };
    }

    public void RefreshDetails()
    {
        string native = Path.Combine(AppContext.BaseDirectory, "Native", "VexoraHost.exe");
        string version = File.Exists(native) ? FileVersionInfo.GetVersionInfo(native).FileVersion ?? "Unversioned binary" : "Missing";
        string report = $"Vexora {typeof(MainWindow).Assembly.GetName().Version}\n\n" +
            $"HOST\n{_editor.ConnectionStatus}\n{version}\n{_editor.HostDetails}\n\n" +
            $"RUNTIME\n{(HostConnection.CheckDeployment() is null ? "Files available" : "Deployment incomplete")}\n\n" +
            $"LAST OPERATION\n{_editor.LastOperation}\n\nRECENT OUTPUT\n" +
            string.Join("\n", _console.OutputText.Split('\n', StringSplitOptions.RemoveEmptyEntries).TakeLast(5));
        report = report.ReplaceLineEndings(Environment.NewLine);
        if (_details.Text != report) _details.Text = report;
    }

    private void Export()
    {
        using var dialog = new SaveFileDialog { Filter = "Text report (*.txt)|*.txt", FileName = "vexora-diagnostics.txt" };
        if (dialog.ShowDialog(this) != DialogResult.OK) return;
        try
        {
            RefreshDetails();
            File.WriteAllText(dialog.FileName, _details.Text + "\n\nOUTPUT\n" + _console.OutputText);
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException)
        {
            _console.LogError($"Diagnostic export failed: {error.Message}");
        }
    }
}
