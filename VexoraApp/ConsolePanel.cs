namespace VexoraApp;

public class ConsolePanel : Panel
{
    private readonly record struct Entry(string Message, string Level, Color Color, DateTime Time);

    private readonly Queue<Entry> _entries = new();
    private readonly RichTextBox _output = new()
    {
        Dock = DockStyle.Fill, BorderStyle = BorderStyle.None, ReadOnly = true, HideSelection = false,
        BackColor = Theme.Obsidian, ForeColor = Theme.SoftSilver, Font = Theme.ConsoleFont,
    };
    private readonly TextBox _search = new() { PlaceholderText = "Filter output", AccessibleName = "Filter output" };
    private readonly ComboBox _severity = new() { DropDownStyle = ComboBoxStyle.DropDownList, Width = 90, AccessibleName = "Output severity" };
    private readonly CheckBox _follow = new() { Text = "Follow", Checked = true, AutoSize = true, ForeColor = Theme.SoftSilver };
    private readonly Label _counter = new() { AutoSize = true, ForeColor = Theme.MutedSilver, Font = Theme.StatusFont,
        Margin = new Padding(6, 6, 4, 0), Text = "0 messages" };
    private readonly ContextMenuStrip _outputMenu = new();
    private int _characters;
    private int _messageCount = 2000;
    [System.ComponentModel.DefaultValue(true)]
    internal bool ShowTimestamps { get; set; } = true;
    public string OutputText => _output.Text;
    internal event Action? OutputChanged;

    internal void ApplyPreferences(AppSettings settings)
    {
        bool changed = ShowTimestamps != settings.OutputTimestamps;
        ShowTimestamps = settings.OutputTimestamps;
        _follow.Checked = settings.FollowOutput;
        _messageCount = Math.Clamp(settings.RetainedOutputMessages, 100, 2000);
        if (changed || TrimOutput())
            RenderOutput();
        else
            UpdateCounter();
    }

    public ConsolePanel()
    {
        BackColor = Theme.Obsidian;
        DoubleBuffered = true;
        var toolbar = new GradientPanel
        {
            Dock = DockStyle.Top, Height = 34, Radius = 0, StartColor = Color.FromArgb(28, 31, 42),
            EndColor = Color.FromArgb(17, 19, 27), Mode = System.Drawing.Drawing2D.LinearGradientMode.Horizontal,
            Padding = new Padding(6, 3, 5, 0),
        };
        toolbar.Paint += (_, e) =>
        {
            using var border = new Pen(Color.FromArgb(48, Theme.CyanGlow));
            e.Graphics.DrawLine(border, 0, toolbar.Height - 1, toolbar.Width, toolbar.Height - 1);
        };
        var group = new FlowLayoutPanel { Dock = DockStyle.Right, AutoSize = true, WrapContents = false, BackColor = Color.Transparent };
        void ButtonFor(string text, Action action)
        {
            var button = new NeonButton { Text = text, AutoSize = true, Height = 25, Margin = new Padding(3, 0, 0, 0),
                BackColor = Theme.SurfaceHover, ForeColor = Theme.SoftSilver, Font = Theme.StatusFont, CornerRadius = 5 };
            button.Click += (_, _) => action();
            group.Controls.Add(button);
        }
        _severity.Items.AddRange(["All levels", "Error", "Warning", "Success", "Info", "Script"]);
        _severity.SelectedIndex = 0;
        _severity.SelectedIndexChanged += (_, _) => RenderOutput();
        _search.TextChanged += (_, _) => RenderOutput();
        _follow.CheckedChanged += (_, _) => FollowOutput();
        group.Controls.Add(_counter);
        group.Controls.Add(_severity);
        group.Controls.Add(_follow);
        var wrap = new CheckBox { Text = "Wrap", Checked = true, AutoSize = true, ForeColor = Theme.SoftSilver, Margin = new Padding(4, 4, 0, 0) };
        wrap.CheckedChanged += (_, _) => _output.WordWrap = wrap.Checked;
        group.Controls.Add(wrap);
        ButtonFor("Clear", ClearOutput);
        ButtonFor("Copy selected", () => Copy(_output.SelectedText));
        ButtonFor("Copy all", () => Copy(RetainedText()));
        ButtonFor("Export log", ExportLog);
        _search.Dock = DockStyle.Fill;
        _search.BackColor = Color.FromArgb(15, 17, 26);
        _search.ForeColor = Theme.SoftSilver;
        _severity.FlatStyle = FlatStyle.Flat;
        _severity.BackColor = Color.FromArgb(24, 27, 37);
        _severity.ForeColor = Theme.SoftSilver;
        _follow.BackColor = Color.Transparent;
        toolbar.Controls.Add(_search);
        toolbar.Controls.Add(group);
        Controls.Add(_output);
        Controls.Add(toolbar);

        _outputMenu.Items.Add("Copy selected", null, (_, _) => Copy(_output.SelectedText));
        _outputMenu.Items.Add("Copy all", null, (_, _) => Copy(RetainedText()));
        _outputMenu.Items.Add(new ToolStripSeparator());
        _outputMenu.Items.Add("Clear output", null, (_, _) => ClearOutput());
        _outputMenu.Items.Add("Export log…", null, (_, _) => ExportLog());
        _output.ContextMenuStrip = _outputMenu;
    }

    protected override void Dispose(bool disposing)
    {
        if (disposing) _outputMenu.Dispose();
        base.Dispose(disposing);
    }

    protected override bool ProcessCmdKey(ref Message msg, Keys keyData)
    {
        if (keyData == (Keys.Control | Keys.F) && _search.CanFocus)
        {
            _search.Focus();
            _search.SelectAll();
            return true;
        }
        return base.ProcessCmdKey(ref msg, keyData);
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
            if (!IsDisposed && IsHandleCreated)
                _output.BeginInvoke(() => Log(message, color));
            return;
        }
        if (IsDisposed) return;

        var level = color == Theme.ErrorRed ? "Error" : color == Theme.WarningAmber ? "Warning"
            : color == Theme.SuccessGreen ? "Success" : color == Theme.CyanAccent ? "Info" : "Script";
        const int messageLimit = 65536;
        string body = message.Length > messageLimit ? message[..messageLimit] + " [truncated]" : message;
        var item = new Entry(body, level, color ?? Theme.SoftSilver, DateTime.Now);
        _entries.Enqueue(item);
        _characters += Format(item).Length;
        if (TrimOutput()) RenderOutput();
        else if (Matches(item))
        {
            Append(item);
            FollowOutput();
            UpdateCounter();
            OutputChanged?.Invoke();
        }
        else UpdateCounter();
    }

    private string Format(Entry entry) =>
        ShowTimestamps ? $"[{entry.Time:HH:mm:ss}] {entry.Message}\n" : entry.Message + "\n";

    private bool TrimOutput()
    {
        if (_entries.Count <= _messageCount && _characters <= 512 * 1024) return false;
        while (_entries.Count > 0 && (_entries.Count > _messageCount * 9 / 10 || _characters > 460 * 1024))
            _characters = Math.Max(0, _characters - Format(_entries.Dequeue()).Length);
        return true;
    }

    private bool Matches(Entry entry) =>
        (_severity.SelectedIndex == 0 || (string?)_severity.SelectedItem == entry.Level) &&
        entry.Message.Contains(_search.Text, StringComparison.OrdinalIgnoreCase);

    private void RenderOutput()
    {
        _output.Clear();
        _characters = 0;
        foreach (var entry in _entries)
        {
            _characters += Format(entry).Length;
            if (Matches(entry)) Append(entry);
        }
        FollowOutput();
        UpdateCounter();
        OutputChanged?.Invoke();
    }

    private void Append(Entry item)
    {
        int start = _output.SelectionStart, length = _output.SelectionLength;
        _output.Select(_output.TextLength, 0);
        _output.SelectionColor = item.Color;
        _output.AppendText(Format(item));
        if (!_follow.Checked) _output.Select(start, length);
    }

    private void UpdateCounter() =>
        _counter.Text = _entries.Count == 1 ? "1 message" : $"{_entries.Count} messages";

    private void FollowOutput()
    {
        if (!_follow.Checked) return;
        _output.Select(_output.TextLength, 0);
        _output.ScrollToCaret();
    }

    private string RetainedText() => string.Concat(_entries.Select(Format));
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
