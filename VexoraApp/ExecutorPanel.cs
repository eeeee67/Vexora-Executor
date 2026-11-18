using System;
using System.Drawing;
using System.IO;
using System.Text;
using System.Text.RegularExpressions;
using System.Windows.Forms;

namespace VexoraApp;

public class ExecutorPanel : Panel
{
    private readonly ConsolePanel _console;
    private TabControl _editorTabs = null!;
    private CancellationTokenSource? _execution;
    private Button _run = null!;
    private Button _cancel = null!;
    private Button _inject = null!;
    private Label _connectionStatus = null!;
    private HostConnection? _connection;
    private CancellationTokenSource? _connecting;
    private readonly System.Windows.Forms.Timer _connectionMonitor = new() { Interval = 1000 };
    private Font? _configuredFont;
    private bool _wordWrap;
    private bool _autoSave;
    private bool _pendingDrafts;
    private bool _journalError;
    private DraftJournal? _journal;
    private readonly System.Windows.Forms.Timer _draftTimer = new() { Interval = 1200 };
    private readonly Dictionary<TabPage, string> _lastSaved = new();
    private readonly HashSet<TabPage> _dirtyTabs = new();

    public void CancelExecution() => _execution?.Cancel();

    public void ApplySettings(AppSettings settings)
    {
        var oldFont = _configuredFont;
        _configuredFont = new Font(Theme.EditorFont.FontFamily, Math.Clamp(settings.EditorFontSize, 8, 24));
        _wordWrap = settings.WordWrap;
        _autoSave = settings.AutoSave;
        foreach (TabPage tab in _editorTabs.TabPages)
        {
            if (tab.Controls[0] is RichTextBox editor)
            {
                editor.Font = _configuredFont;
                editor.WordWrap = _wordWrap;
            }
        }
        _lineNumberLabel.Font = _configuredFont;
        _lineNumberPanel.Visible = !_wordWrap;
        oldFont?.Dispose();
    }

    protected override void Dispose(bool disposing)
    {
        if (disposing && !IsDisposed)
        {
            CancelExecution();
            _connecting?.Cancel();
            _connectionMonitor.Dispose();
            if (_connection is { } connection)
                connection.DisposeAsync().AsTask().GetAwaiter().GetResult();
            _draftTimer.Stop();
            FlushDrafts();
            _draftTimer.Dispose();
            _journal?.Dispose();
            _journal = null;
        }
        base.Dispose(disposing);
        if (disposing)
            _configuredFont?.Dispose();
    }
    private Panel _lineNumberPanel = null!;
    private Label _lineNumberLabel = null!;

    public ExecutorPanel(ConsolePanel console, string? recoveryDirectory = null)
    {
        _console = console;
        BackColor = Theme.Obsidian;
        Dock = DockStyle.Fill;
        BuildUI();
        if (HostConnection.CheckDeployment() is { } dependencyError)
        {
            SetConnectionStatus("Error", Theme.ErrorRed);
            _console.LogError(dependencyError);
        }
        try
        {
            _journal = new DraftJournal(recoveryDirectory ?? Path.Combine(
                Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "Vexora"));
            var drafts = _journal.Read();
            if (drafts.Length > 0)
            {
                var starter = _editorTabs.TabPages[0];
                _editorTabs.TabPages.Remove(starter);
                starter.Dispose();
                foreach (var draft in drafts)
                {
                    CreateNewTab(draft.Name, draft.Text);
                    var tab = _editorTabs.SelectedTab!;
                    tab.Tag = draft.Path;
                    GetCurrentEditor()!.Modified = true;
                    _dirtyTabs.Add(tab);
                    tab.Text += " •";
                }
                _console.LogInfo($"Recovered {drafts.Length} editor draft(s).");
            }
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException or System.Text.Json.JsonException)
        {
            _journal?.Dispose();
            _journal = null;
            _console.LogWarning($"Editor recovery unavailable: {error.Message}");
        }
        _draftTimer.Tick += (_, _) => FlushDrafts();
        _draftTimer.Start();
        _connectionMonitor.Tick += (_, _) =>
        {
            if (_execution is null && _connection is { HasExited: true })
            {
                _ = _connection.DisposeAsync();
                _connection = null;
                SetConnectionStatus("Error", Theme.ErrorRed);
                _console.LogError("VexoraHost exited unexpectedly.");
            }
        };
        _connectionMonitor.Start();
    }

    public void FlushDrafts()
    {
        if (!_pendingDrafts || _journal is null) return;
        var drafts = new List<EditorDraft>();
        foreach (TabPage tab in _editorTabs.TabPages)
        {
            if (!_dirtyTabs.Contains(tab) || tab.Controls[0] is not RichTextBox editor) continue;
            string? path = tab.Tag as string;
            if (_autoSave && path != null && _lastSaved.TryGetValue(tab, out string? baseline))
            {
                try
                {
                    if (File.Exists(path) && new FileInfo(path).Length <= 1024 * 1024 &&
                        string.Equals(File.ReadAllText(path), baseline, StringComparison.Ordinal))
                    {
                        SaveFile(tab, editor, path);
                        continue;
                    }
                    _console.LogWarning($"Kept draft for {tab.Text} because the file changed on disk.");
                }
                catch (Exception error) when (error is IOException or UnauthorizedAccessException)
                {
                    _console.LogWarning($"Kept draft for {tab.Text}: {error.Message}");
                }
            }
            drafts.Add(new EditorDraft(tab.Text.TrimEnd(' ', '•'), path, editor.Text));
        }
        try
        {
            _journal.Write(drafts.ToArray());
            _journalError = false;
            _pendingDrafts = false;
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException)
        {
            if (!_journalError) _console.LogError($"Unable to save editor drafts: {error.Message}");
            _journalError = true;
        }
    }

    private void BuildUI()
    {
        var toolbar = new FlowLayoutPanel
        {
            Dock = DockStyle.Bottom, Height = 52, Padding = new Padding(6, 7, 0, 0),
            BackColor = Theme.Graphite, WrapContents = false, AutoScroll = true,
        };
        Button ActionButton(string text, Action action, Color background)
        {
            var button = new Button
            {
                    Text = text, AutoSize = true, Height = 32, Font = Theme.NavFont,
                BackColor = background, ForeColor = Theme.SoftSilver,
                FlatStyle = FlatStyle.Flat, Cursor = Cursors.Hand, CausesValidation = false,
                FlatAppearance = { BorderSize = 0 },
            };
            button.Click += (_, _) => action();
            toolbar.Controls.Add(button);
            return button;
        }
        _inject = ActionButton("Inject", ConnectHost, Theme.ElectricViolet);
        _inject.AccessibleDescription = "Connect to the standalone Vexora host and load its runtime.";
        _run = ActionButton("Execute", ExecuteScript, Theme.SurfaceHover);
        _cancel = ActionButton("Stop", () => _execution?.Cancel(), Theme.Graphite);
        ActionButton("Clear", ClearEditor, Theme.SurfaceHover);
        ActionButton("Open", OpenFile, Theme.SurfaceHover);
        ActionButton("Save", () => SaveCurrentFile(), Theme.SurfaceHover);
        _connectionStatus = new Label
        {
            AutoSize = true, Font = Theme.NavFont, Margin = new Padding(14, 8, 0, 0),
        };
        toolbar.Controls.Add(_connectionStatus);
        SetConnectionStatus("Disconnected", Theme.MutedSilver);

        _editorTabs = new DarkEditorTabs
        {
            Dock = DockStyle.Fill, SizeMode = TabSizeMode.Fixed, ItemSize = new Size(144, 36),
        };
        _editorTabs.SelectedIndexChanged += (_, _) => UpdateLineNumbers();
        var tabMenu = new ContextMenuStrip();
        tabMenu.Items.Add("New tab", null, (_, _) => CreateNewTab("Untitled.luau"));
        tabMenu.Items.Add("Save as", null, (_, _) => SaveCurrentFile(saveAs: true));
        tabMenu.Items.Add("Close current tab", null, (_, _) => CloseTab(_editorTabs.SelectedIndex));
        _editorTabs.ContextMenuStrip = tabMenu;

        _lineNumberLabel = new Label
        {
            Dock = DockStyle.Fill, ForeColor = Theme.MutedSilver,
            Font = Theme.EditorFont, TextAlign = ContentAlignment.TopRight,
            Padding = new Padding(0, 39, 7, 0),
        };
        _lineNumberPanel = new Panel { Dock = DockStyle.Left, Width = 48, BackColor = Theme.Graphite };
        _lineNumberPanel.Controls.Add(_lineNumberLabel);
        var tabActions = new FlowLayoutPanel
        {
            Dock = DockStyle.Top, Height = 37, BackColor = Theme.Graphite,
            FlowDirection = FlowDirection.RightToLeft, Padding = new Padding(3),
        };
        var add = new Button
        {
            Text = "+", AccessibleName = "New tab", FlatStyle = FlatStyle.Flat,
            BackColor = Theme.SurfaceHover, ForeColor = Theme.CyanGlow, Size = new Size(32, 26),
            FlatAppearance = { BorderSize = 0 },
        };
        add.Click += (_, _) => CreateNewTab("Untitled.luau");
        tabActions.Controls.Add(add);
        Controls.Add(_editorTabs);
        Controls.Add(_lineNumberPanel);
        Controls.Add(toolbar);
        Controls.Add(tabActions);
        CreateNewTab("Untitled.luau");
    }

    private void SetConnectionStatus(string state, Color color)
    {
        bool connected = state == "Connected";
        _inject.Enabled = !connected && state != "Connecting";
        _run.Enabled = connected && _execution is null;
        _cancel.Enabled = connected && _execution != null;
        _connectionStatus.ForeColor = color;
        _connectionStatus.Text = "● " + state;
    }

    private async void ConnectHost()
    {
        if (_connection != null || _connecting != null) return;
        using var cancellation = new CancellationTokenSource();
        _connecting = cancellation;
        SetConnectionStatus("Connecting", Theme.WarningAmber);
        try
        {
            var connection = await HostConnection.OpenAsync(cancellation.Token);
            if (IsDisposed || cancellation.IsCancellationRequested)
            {
                await connection.DisposeAsync();
                return;
            }
            _connection = connection;
            SetConnectionStatus("Connected", Theme.CyanGlow);
            _console.LogSuccess("Standalone Vexora host connected. Runtime DLL loaded.");
        }
        catch (Exception error) when (!IsDisposed)
        {
            SetConnectionStatus("Error", Theme.ErrorRed);
            _console.LogError($"Host connection failed: {error.Message}");
        }
        catch (OperationCanceledException) { }
        finally { _connecting = null; }
    }

    protected override bool ProcessCmdKey(ref Message msg, Keys keyData)
    {
        switch (keyData)
        {
            case Keys.Control | Keys.T: CreateNewTab("Untitled.luau"); return true;
            case Keys.Control | Keys.W: CloseTab(_editorTabs.SelectedIndex); return true;
            case Keys.Control | Keys.O: OpenFile(); return true;
            case Keys.Control | Keys.S: SaveCurrentFile(); return true;
            case Keys.Control | Keys.Shift | Keys.S: SaveCurrentFile(saveAs: true); return true;
            case Keys.F5: ExecuteScript(); return true;
            default: return base.ProcessCmdKey(ref msg, keyData);
        }
    }

    private void UpdateLineNumbers()
    {
        var editor = GetCurrentEditor();
        if (editor == null) return;
        _lineNumberLabel.Padding = new Padding(0, _editorTabs.DisplayRectangle.Top, 7, 0);

        int charIndex = editor.GetCharIndexFromPosition(new Point(0, 0));
        int lineNum = editor.GetLineFromCharIndex(charIndex) + 1;
        int totalLines = editor.Lines.Length;

        var sb = new StringBuilder();
        for (int i = lineNum; i < lineNum + 25 && i <= totalLines; i++)
        {
            sb.AppendLine(i.ToString());
        }
        _lineNumberLabel.Text = sb.ToString().TrimEnd();
    }

    private void ApplySyntaxHighlighting(RichTextBox editor)
    {
        int selStart = editor.SelectionStart;
        int selLength = editor.SelectionLength;

        editor.SelectAll();
        editor.SelectionColor = Theme.SoftSilver;

        string text = editor.Text;

        // Keywords - Electric Violet
        HighlightPattern(editor, text, @"\b(and|break|do|else|elseif|end|false|for|function|goto|if|in|local|nil|not|or|repeat|return|then|true|until|while)\b", Theme.ElectricViolet);

        // Builtins - Cyan
        HighlightPattern(editor, text, @"\b(print|warn|error|typeof|tostring|tonumber|pairs|ipairs|pcall|require|Vector3|CFrame|Color3|task|game|workspace|script)\b", Theme.CyanAccent);

        // Strings - greenish
        HighlightPattern(editor, text, @"""[^""]*""", Color.FromArgb(180, 220, 120));
        HighlightPattern(editor, text, @"'[^']*'", Color.FromArgb(180, 220, 120));

        // Comments - muted
        HighlightPattern(editor, text, @"--\[\[.*?\]\]", Color.FromArgb(120, 130, 150), RegexOptions.Singleline);
        HighlightPattern(editor, text, @"--.*$", Color.FromArgb(120, 130, 150), RegexOptions.Multiline);

        // Numbers - amber
        HighlightPattern(editor, text, @"\b\d+(\.\d+)?\b", Color.FromArgb(255, 160, 100));

        editor.DeselectAll();
        editor.SelectionStart = selStart;
        editor.SelectionLength = selLength;
    }

    private static void HighlightPattern(RichTextBox editor, string text, string pattern, Color color, RegexOptions options = RegexOptions.None)
    {
        foreach (Match match in Regex.Matches(text, pattern, options))
        {
            editor.Select(match.Index, match.Length);
            editor.SelectionColor = color;
        }
    }

    private RichTextBox? GetCurrentEditor()
    {
        if (_editorTabs.SelectedTab == null || _editorTabs.SelectedTab.Controls.Count == 0)
            return null;
        return _editorTabs.SelectedTab.Controls[0] as RichTextBox;
    }

    public void CreateNewTab(string fileName, string? content = null)
    {
        var editor = new RichTextBox
        {
            Dock = DockStyle.Fill,
            BackColor = Theme.Obsidian,
            ForeColor = Theme.SoftSilver,
            Font = _configuredFont ?? Theme.EditorFont,
            BorderStyle = BorderStyle.None,
            AcceptsTab = true,
            WordWrap = _wordWrap,
            HideSelection = false,
            Text = content ?? "-- Standalone Luau\nlocal name: string = \"Vexora\"\nprint(`Hello, {name}!`)\n",
        };
        var tabPage = new TabPage
        {
            Text = fileName,
            BackColor = Theme.Graphite,
        };
        editor.TextChanged += (_, _) =>
        {
            _dirtyTabs.Add(tabPage);
            _pendingDrafts = true;
            UpdateLineNumbers();
            if (editor.TextLength <= 32000) ApplySyntaxHighlighting(editor);
        };
        editor.SelectionChanged += (_, _) => UpdateLineNumbers();
        editor.VScroll += (_, _) => UpdateLineNumbers();

        editor.Dock = DockStyle.Fill;
        tabPage.Controls.Add(editor);
        _editorTabs.TabPages.Add(tabPage);
        _editorTabs.SelectedTab = tabPage;
        editor.Modified = false;
        if (editor.TextLength <= 32000) ApplySyntaxHighlighting(editor);
        editor.Modified = false;
    }

    private void CloseTab(int index)
    {
        if (index < 0 || index >= _editorTabs.TabPages.Count)
            return;

        var tab = _editorTabs.TabPages[index];
        if (_dirtyTabs.Contains(tab))
        {
            var result = MessageBox.Show(
                $"Save changes to {tab.Text}?",
                "Vexora",
                MessageBoxButtons.YesNoCancel,
                MessageBoxIcon.Question);
            if (result == DialogResult.Cancel)
                return;
            if (result == DialogResult.Yes)
            {
                _editorTabs.SelectedTab = tab;
                if (!SaveCurrentFile()) return;
            }
        }

        _editorTabs.TabPages.RemoveAt(index);
        _lastSaved.Remove(tab);
        _dirtyTabs.Remove(tab);
        _pendingDrafts = true;
        FlushDrafts();
        tab.Dispose();
        if (_editorTabs.TabPages.Count == 0)
        {
            CreateNewTab("Untitled.lua");
        }
    }

    public bool SaveCurrentFile(bool saveAs = false)
    {
        var editor = GetCurrentEditor();
        var tab = _editorTabs.SelectedTab;
        if (editor == null || tab == null) return false;

        var path = tab.Tag as string;
        if (path == null || saveAs)
        {
            using var dlg = new SaveFileDialog
            {
                Filter = "Luau files (*.luau)|*.luau|Lua files (*.lua)|*.lua|All files (*.*)|*.*",
                Title = "Save Script",
                FileName = tab.Text,
                DefaultExt = "luau",
            };
            if (dlg.ShowDialog() != DialogResult.OK)
                return false;
            path = dlg.FileName;
        }

        try
        {
            SaveFile(tab, editor, path);
            _pendingDrafts = true;
            FlushDrafts();
            _console.LogSuccess($"Saved {path}");
            return true;
        }
        catch (Exception ex)
        {
            _console.LogError($"Save failed: {ex.Message}");
            return false;
        }
    }

    private void SaveFile(TabPage tab, RichTextBox editor, string path)
    {
        DraftJournal.ReplaceFile(path, Encoding.UTF8.GetBytes(editor.Text));
        _lastSaved[tab] = editor.Text;
        _dirtyTabs.Remove(tab);
        tab.Tag = path;
        tab.Text = Path.GetFileName(path);
        editor.Modified = false;
    }

    public void OpenFile()
    {
        using var dlg = new OpenFileDialog
        {
            Filter = "Lua/Luau files (*.lua;*.luau)|*.lua;*.luau|All files (*.*)|*.*",
            Title = "Open Script",
        };
        if (dlg.ShowDialog() == DialogResult.OK)
            LoadScript(dlg.FileName);
    }

    public bool LoadScript(string path)
    {
        try
        {
            if (new FileInfo(path).Length > 1024 * 1024)
                throw new IOException("Script exceeds the 1 MiB limit.");
            string text = File.ReadAllText(path);
            CreateNewTab(Path.GetFileName(path), text);
            _editorTabs.SelectedTab!.Tag = Path.GetFullPath(path);
            _lastSaved[_editorTabs.SelectedTab] = text;
            _console.LogInfo($"Opened {path}");
            return true;
        }
        catch (Exception ex)
        {
            _console.LogError($"Open failed: {ex.Message}");
            return false;
        }
    }

    public async void ExecuteScript()
    {
        if (_connection is not { } connection || _execution != null || GetCurrentEditor() is not { } editor)
            return;

        using var execution = new CancellationTokenSource();
        _execution = execution;
        _run.Enabled = false;
        _cancel.Enabled = true;
        _console.LogInfo($"Running {_editorTabs.SelectedTab?.Text}");
        try
        {
            string? error = await connection.ExecuteAsync(editor.Text, message =>
            {
                if (_console.IsHandleCreated && !_console.IsDisposed)
                    _console.BeginInvoke(() => _console.Log(message));
            }, execution.Token);
            if (error is null)
                _console.LogSuccess("Execution completed.");
            else
                _console.LogError(error);
        }
        catch (Exception) when (execution.IsCancellationRequested)
        {
            _connection = null;
            if (!IsDisposed)
            {
                SetConnectionStatus("Disconnected", Theme.MutedSilver);
                _console.LogWarning("Execution stopped. Select Inject to restart the host.");
            }
        }
        catch (Exception error)
        {
            if (connection.HasExited)
            {
                _connection = null;
                if (!IsDisposed) SetConnectionStatus("Error", Theme.ErrorRed);
            }
            if (!IsDisposed) _console.LogError(error.Message);
        }
        finally
        {
            _execution = null;
            if (!IsDisposed)
            {
                _run.Enabled = _connection != null;
                _cancel.Enabled = false;
            }
        }
    }
    public void ClearEditor()
    {
        var editor = GetCurrentEditor();
        if (editor != null)
        {
            editor.Clear();
            _console.LogInfo("[Executor] Editor cleared.");
        }
    }
}


