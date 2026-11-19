namespace VexoraApp;

public class ConsolePanel : Panel
{
    private readonly Queue<(string Text, string Level, Color Color)> _entries = new();
    private readonly RichTextBox _output = new()
    {
        Dock = DockStyle.Fill, BorderStyle = BorderStyle.None, ReadOnly = true, HideSelection = false,
        BackColor = Theme.Obsidian, ForeColor = Theme.SoftSilver, Font = Theme.ConsoleFont,
    };
    private readonly TextBox _search = new() { PlaceholderText = "Filter output", AccessibleName = "Filter output" };
    private readonly ComboBox _severity = new() { DropDownStyle = ComboBoxStyle.DropDownList, Width = 90, AccessibleName = "Output severity" };
    private readonly CheckBox _follow = new() { Text = "Follow", Checked = true, AutoSize = true, ForeColor = Theme.SoftSilver };
    private int _characters;
    private int _messageCount = 2000;
    [System.ComponentModel.DefaultValue(true)]
    internal bool ShowTimestamps { get; set; } = true;
    public string OutputText => _output.Text;
    internal event Action? OutputChanged;

    internal void ApplyPreferences(AppSettings settings)
    {
        ShowTimestamps = settings.OutputTimestamps;
        _follow.Checked = settings.FollowOutput;
        _messageCount = Math.Clamp(settings.RetainedOutputMessages, 100, 2000);
        if (TrimOutput()) RenderOutput();
    }

    public ConsolePanel()
    {
        BackColor = Theme.Obsidian;
        var toolbar = new Panel { Dock = DockStyle.Top, Height = 34, BackColor = Theme.Graphite, Padding = new Padding(5, 3, 4, 0) };
        var group = new FlowLayoutPanel { Dock = DockStyle.Right, AutoSize = true, WrapContents = false };
        void ButtonFor(string text, Action action)
        {
            var button = new Button { Text = text, AutoSize = true, Size = new Size(56, 25), Margin = new Padding(3, 0, 0, 0),
                FlatStyle = FlatStyle.Flat, FlatAppearance = { BorderSize = 0 }, BackColor = Theme.SurfaceHover,
                ForeColor = Theme.SoftSilver, Font = Theme.StatusFont };
            button.Click += (_, _) => action();
            group.Controls.Add(button);
        }
        _severity.Items.AddRange(["All levels", "Error", "Warning", "Success", "Info", "Script"]);
        _severity.SelectedIndex = 0;
        _severity.SelectedIndexChanged += (_, _) => RenderOutput();
        _search.TextChanged += (_, _) => RenderOutput();
        _follow.CheckedChanged += (_, _) => FollowOutput();
        group.Controls.Add(_severity);
        group.Controls.Add(_follow);
        ButtonFor("Clear", ClearOutput);
        ButtonFor("Copy selected", () => Copy(_output.SelectedText));
        ButtonFor("Copy all", () => Copy(RetainedText()));
        ButtonFor("Export log", ExportLog);
        _search.Dock = DockStyle.Fill;
        _search.BackColor = Theme.SurfaceHover;
        _search.ForeColor = Theme.SoftSilver;
        toolbar.Controls.Add(_search);
        toolbar.Controls.Add(group);
        Controls.Add(_output);
        Controls.Add(toolbar);
    }

    internal void ClearOutput()
    {
        _entries.Clear();
        _characters = 0;
        RenderOutput();
    }

    public void Log(string message, Color? color = null)
    {
        if (_output.InvokeRequired)
        {
            _output.BeginInvoke(() => Log(message, color));
            return;
        }

        var level = color == Theme.ErrorRed ? "Error" : color == Theme.WarningAmber ? "Warning"
            : color == Theme.SuccessGreen ? "Success" : color == Theme.CyanAccent ? "Info" : "Script";
        const int messageLimit = 65536;
        string body = message.Length > messageLimit ? message[..messageLimit] + " [truncated]" : message;
        string line = ShowTimestamps ? $"[{DateTime.Now:HH:mm:ss}] {body}\n" : body + "\n";
        var item = (line, level, color ?? Theme.SoftSilver);
        _entries.Enqueue(item);
        _characters += line.Length;
        if (TrimOutput()) RenderOutput();
        else if (Matches(item))
        {
            Append(item);
            FollowOutput();
            OutputChanged?.Invoke();
        }
    }

    private bool TrimOutput()
    {
        if (_entries.Count <= _messageCount && _characters <= 512 * 1024) return false;
        while (_entries.Count > _messageCount * 9 / 10 || _characters > 460 * 1024)
            _characters -= _entries.Dequeue().Text.Length;
        return true;
    }

    private bool Matches((string Text, string Level, Color Color) entry) =>
        (_severity.SelectedIndex == 0 || (string?)_severity.SelectedItem == entry.Level) &&
        entry.Text.Contains(_search.Text, StringComparison.OrdinalIgnoreCase);

    private void RenderOutput()
    {
        _output.Clear();
        foreach (var entry in _entries)
            if (Matches(entry)) Append(entry);
        FollowOutput();
        OutputChanged?.Invoke();
    }

    private void Append((string Text, string Level, Color Color) item)
    {
        int start = _output.SelectionStart, length = _output.SelectionLength;
        _output.Select(_output.TextLength, 0);
        _output.SelectionColor = item.Color;
        _output.AppendText(item.Text);
        if (!_follow.Checked) _output.Select(start, length);
    }

    private void FollowOutput()
    {
        if (!_follow.Checked) return;
        _output.Select(_output.TextLength, 0);
        _output.ScrollToCaret();
    }

    private string RetainedText() => string.Concat(_entries.Select(entry => entry.Text));
    public void LogError(string message) => Log(message, Theme.ErrorRed);
    public void LogSuccess(string message) => Log(message, Theme.SuccessGreen);
    public void LogWarning(string message) => Log(message, Theme.WarningAmber);
    public void LogInfo(string message) => Log(message, Theme.CyanAccent);

    private void Copy(string text)
    {
        try { if (text.Length > 0) Clipboard.SetText(text); }
        catch (System.Runtime.InteropServices.ExternalException) { LogError("Clipboard is currently unavailable."); }
    }

    private void ExportLog()
    {
        using var dialog = new SaveFileDialog { Filter = "Text files (*.txt)|*.txt",
            FileName = "vexora-output.txt", Title = "Export retained output" };
        if (dialog.ShowDialog(this) != DialogResult.OK) return;
        try
        {
            File.WriteAllText(dialog.FileName, RetainedText());
            LogSuccess("Output exported.");
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException)
        {
            LogError($"Output export failed: {error.Message}");
        }
    }
}
