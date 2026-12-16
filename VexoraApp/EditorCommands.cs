namespace VexoraApp;

public partial class ExecutorPanel
{
    private readonly ToolTip _commandTips = new();
    private readonly List<string> _recentPaths = new();
    private RichTextBox? _errorEditor;
    private int _errorLine;
    public string LastOperation { get; private set; } = "No runs yet";
    public event Action? OperationChanged;
    public event Action<IReadOnlyList<string>>? RecentChanged;
    public string ConnectionStatus => _connectionStatus.Text;
    public string RuntimeVersion => _connection?.RuntimeVersion ?? "Not connected";
    public string HostDetails
    {
        get
        {
            try { return _connection?.Describe() ?? "Host stopped"; }
            catch (InvalidOperationException) { return "Host stopped"; }
            catch (System.ComponentModel.Win32Exception) { return "Host metrics unavailable"; }
        }
    }

    public void RestoreRecent(IEnumerable<string> paths)
    {
        _recentPaths.Clear();
        _recentPaths.AddRange(paths.Take(10));
    }

    private void RememberDocument(string path)
    {
        _recentPaths.RemoveAll(value => string.Equals(value, path, StringComparison.OrdinalIgnoreCase));
        _recentPaths.Insert(0, path);
        if (_recentPaths.Count > 10) _recentPaths.RemoveAt(10);
        RecentChanged?.Invoke(_recentPaths.ToArray());
    }

    private void ShowRecent(Control anchor)
    {
        var menu = new ContextMenuStrip();
        foreach (string path in _recentPaths)
        {
            var item = menu.Items.Add(Path.GetFileName(path), null, (_, _) => LoadScript(path));
            item.ToolTipText = path;
            item.Enabled = File.Exists(path);
        }
        if (menu.Items.Count == 0) menu.Items.Add("No recent scripts").Enabled = false;
        menu.Closed += (_, _) => BeginInvoke(menu.Dispose);
        menu.Show(anchor, new Point(0, anchor.Height));
    }

    private async void RestartHost()
    {
        if (_execution != null || _connecting != null || _restarting) return;
        _restarting = true;
        try
        {
            if (_connection is { } previous)
            {
                _connection = null;
                SetConnectionStatus("Connecting", Theme.WarningAmber);
                await previous.DisposeAsync();
            }
            if (!IsDisposed) await ConnectHostAsync();
        }
        catch (Exception error) when (!IsDisposed)
        {
            SetConnectionStatus("Error", Theme.ErrorRed);
            _console.LogError($"Host restart failed: {error.Message}");
        }
        finally { _restarting = false; }
    }
    private bool _restarting;
    private bool _lightEditor;
    private bool _showLineNumbers = true;
    private readonly Queue<string> _operationHistory = new();
    internal string RecentOperations => string.Join("\n", _operationHistory.Reverse().Take(5));
    private Keys _runKey = Keys.F5;
    private int _executionTimeoutSeconds = 8;

    public bool NavigateToLastError()
    {
        if (_errorEditor is not { Parent: TabPage tab, IsDisposed: false } editor) return false;
        _editorTabs.SelectedTab = tab;
        return MoveToLine(editor, _errorLine);
    }

    internal static bool MoveToLine(RichTextBox editor, int line)
    {
        if (line < 1) return false;
        int start = editor.GetFirstCharIndexFromLine(line - 1);
        if (start < 0) return false;
        editor.Select(start, 0);
        editor.Focus();
        editor.ScrollToCaret();
        return true;
    }

    private void ShowGoTo()
    {
        if (GetCurrentEditor() is not { } editor) return;
        using var dialog = new InputDialog("Go to line", "Line number");
        if (dialog.ShowDialog(this) == DialogResult.OK &&
            (!int.TryParse(dialog.Result, out int line) || !MoveToLine(editor, line)))
            _console.LogWarning("Enter a line number within the current document.");
    }

    internal static bool FindNext(RichTextBox editor, string value)
    {
        if (value.Length == 0) return false;
        int start = editor.SelectionStart + editor.SelectionLength;
        int found = editor.Text.IndexOf(value, start, StringComparison.OrdinalIgnoreCase);
        if (found < 0 && start > 0) found = editor.Text.IndexOf(value, StringComparison.OrdinalIgnoreCase);
        if (found < 0) return false;
        editor.Select(found, value.Length);
        editor.ScrollToCaret();
        return true;
    }

    private void ShowFind()
    {
        if (GetCurrentEditor() is not { } editor) return;
        using var dialog = new Form { Text = "Find and replace", FormBorderStyle = FormBorderStyle.FixedDialog,
            StartPosition = FormStartPosition.CenterParent, AutoSize = true, AutoSizeMode = AutoSizeMode.GrowAndShrink,
            MaximizeBox = false, MinimizeBox = false, BackColor = Theme.Graphite, ForeColor = Theme.SoftSilver };
        var items = new FlowLayoutPanel { AutoSize = true, FlowDirection = FlowDirection.TopDown,
            WrapContents = false, Padding = new Padding(12) };
        var query = new TextBox { Width = 300, Text = editor.SelectedText };
        var replacement = new TextBox { Width = 300 };
        var status = new Label { AutoSize = true };
        var find = new Button { Text = "Find next", AutoSize = true };
        var replace = new Button { Text = "Replace selection", AutoSize = true };
        find.Click += (_, _) => status.Text = FindNext(editor, query.Text) ? "Match selected" : "No match";
        replace.Click += (_, _) =>
        {
            if (query.Text.Length == 0 || !string.Equals(editor.SelectedText, query.Text, StringComparison.OrdinalIgnoreCase))
            {
                status.Text = "Find a match first";
                return;
            }
            editor.SelectedText = replacement.Text;
            status.Text = "Replaced";
        };
        items.Controls.AddRange([new Label { Text = "Find", AutoSize = true }, query,
            new Label { Text = "Replace with", AutoSize = true }, replacement, find, replace, status]);
        dialog.Controls.Add(items);
        dialog.AcceptButton = find;
        dialog.ShowDialog(this);
        editor.Focus();
    }

    private void ShowCompletions()
    {
        if (GetCurrentEditor() is not { } editor) return;
        int end = editor.SelectionStart;
        int start = end;
        string text = editor.Text;
        while (start > 0 && (char.IsLetterOrDigit(text[start - 1]) || text[start - 1] == '_')) start--;
        string prefix = text[start..end];
        string[] symbols = ["assert", "buffer", "coroutine", "error", "ipairs", "local", "math", "pairs",
            "pcall", "print", "string", "table", "tonumber", "tostring", "type", "utf8", "warn"];
        var menu = new ContextMenuStrip();
        foreach (string symbol in symbols.Where(value => value.StartsWith(prefix, StringComparison.Ordinal)))
            menu.Items.Add(symbol, null, (_, _) => { editor.Select(start, end - start); editor.SelectedText = symbol; });
        if (menu.Items.Count == 0) { menu.Dispose(); return; }
        menu.Closed += (_, _) => BeginInvoke(menu.Dispose);
        menu.Show(editor, editor.GetPositionFromCharIndex(end));
    }
}
