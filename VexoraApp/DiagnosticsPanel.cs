using System.Diagnostics;
using System.Runtime.InteropServices;

namespace VexoraApp;

internal sealed class DiagnosticsPanel : Panel
{
    private readonly ExecutorPanel _editor;
    private readonly ConsolePanel _console;
    private readonly TextBox _details;
    private readonly Label _generated;

    public DiagnosticsPanel(ExecutorPanel editor, ConsolePanel console, Action activateEditor)
    {
        _editor = editor;
        _console = console;
        BackColor = Theme.Graphite;
        Padding = new Padding(12);
        var title = new Label
        {
            Text = "Diagnostics", Dock = DockStyle.Top, Height = 36,
            ForeColor = Theme.SoftSilver, Font = Theme.TitleFont,
        };
        _generated = new Label
        {
            Dock = DockStyle.Top, Height = 20, ForeColor = Theme.MutedSilver,
            Font = Theme.StatusFont, TextAlign = ContentAlignment.MiddleLeft,
        };
        _details = new TextBox
        {
            Dock = DockStyle.Fill, BackColor = Theme.Obsidian, ForeColor = Theme.SoftSilver,
            Font = Theme.ConsoleFont, Multiline = true, ReadOnly = true, ScrollBars = ScrollBars.Vertical,
            WordWrap = false,
        };
        var actions = new FlowLayoutPanel { Dock = DockStyle.Bottom, AutoSize = true, WrapContents = true };
        void Add(string label, Action action)
        {
            var button = new Button
            {
                Text = label, AutoSize = true, FlatStyle = FlatStyle.Flat,
                BackColor = Theme.SurfaceHover, ForeColor = Theme.SoftSilver,
                FlatAppearance = { BorderSize = 0 },
            };
            button.Click += (_, _) => action();
            actions.Controls.Add(button);
        }
        Add("Go to error", () =>
        {
            activateEditor();
            if (!_editor.NavigateToLastError()) _console.LogInfo("No error location is available in an open script.");
        });
        Add("Refresh", RefreshDetails);
        Add("Copy report", CopyReport);
        Add("Export diagnostics", Export);
        Add("Inject DLL…", () => ProcessInjectionDialog.ShowDialog(FindForm(), _console));
        Controls.Add(_details);
        Controls.Add(actions);
        Controls.Add(_generated);
        Controls.Add(title);
        VisibleChanged += (_, _) => { if (Visible) RefreshDetails(); };
    }

    private string BuildReport()
    {
        string exe = Path.Combine(AppContext.BaseDirectory, "Native", "VexoraHost.exe");
        string hostVersion = File.Exists(exe)
            ? FileVersionInfo.GetVersionInfo(exe).FileVersion ?? "Unversioned binary"
            : "Missing";
        string injectorVersion = File.Exists(ProcessInjector.HelperPath)
            ? FileVersionInfo.GetVersionInfo(ProcessInjector.HelperPath).FileVersion ?? "Unversioned binary"
            : "Missing";
        using var self = Process.GetCurrentProcess();
        string deployment = HostConnection.CheckDeployment() ?? "Host, runtime DLL and license are available.";
        string injector = ProcessInjector.CheckDeployment() ?? "VexoraInjector.exe is available.";
        string recentOutput = string.Join("\n",
            _console.OutputText.Split('\n', StringSplitOptions.RemoveEmptyEntries).TakeLast(6));

        return ($"Vexora {typeof(MainWindow).Assembly.GetName().Version}\n" +
            $"Generated {DateTime.Now:yyyy-MM-dd HH:mm:ss}\n\n" +
            $"HOST\n{_editor.ConnectionStatus}\nHost binary {hostVersion}\n{_editor.HostDetails}\n\n" +
            $"RUNTIME\n{deployment}\nRuntime API version {_editor.RuntimeVersion}\n\n" +
            $"PROCESS INJECTION\n{injector}\nInjector helper {injectorVersion}\n{ProcessInjector.LastReport}\n\n" +
            $"DEVICE\n{Environment.OSVersion.VersionString} · {RuntimeInformation.ProcessArchitecture} · " +
            $"{Environment.ProcessorCount} logical processors\n" +
            $"Working set {self.WorkingSet64 / (1024 * 1024)} MiB · " +
            $"Private memory {self.PrivateMemorySize64 / (1024 * 1024)} MiB · " +
            $"Started {self.StartTime:yyyy-MM-dd HH:mm:ss}\n" +
            $"CLR {RuntimeInformation.FrameworkDescription}\n\n" +
            $"LAST OPERATION\n{_editor.LastOperation}\n\n" +
            $"RECENT OPERATIONS\n{_editor.RecentOperations}\n\n" +
            $"RECENT OUTPUT\n{recentOutput}")
            .ReplaceLineEndings(Environment.NewLine);
    }

    public void RefreshDetails()
    {
        string report = BuildReport();
        if (_details.Text != report)
        {
            int selection = _details.SelectionStart;
            _details.Text = report;
            _details.Select(Math.Min(selection, _details.TextLength), 0);
        }
        _generated.Text = $"Refreshed {DateTime.Now:HH:mm:ss}";
    }

    private void CopyReport()
    {
        RefreshDetails();
        try
        {
            Clipboard.SetText(_details.Text);
            _console.LogInfo("Diagnostics report copied to the clipboard.");
        }
        catch (ExternalException)
        {
            _console.LogError("Clipboard is currently unavailable.");
        }
    }

    private void Export()
    {
        using var dialog = new SaveFileDialog
        {
            Filter = "Text report (*.txt)|*.txt", FileName = "vexora-diagnostics.txt",
            Title = "Export diagnostics",
        };
        if (dialog.ShowDialog(this) != DialogResult.OK) return;
        try
        {
            RefreshDetails();
            File.WriteAllText(dialog.FileName, BuildReport() + "\n\nOUTPUT\n" + _console.OutputText);
            _console.LogSuccess($"Diagnostics exported to {dialog.FileName}");
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException)
        {
            _console.LogError($"Diagnostic export failed: {error.Message}");
        }
    }
}
