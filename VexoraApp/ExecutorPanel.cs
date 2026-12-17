using System;
using System.Drawing;
using System.IO;
using System.Text;
using System.Text.RegularExpressions;
using System.Windows.Forms;

namespace VexoraApp;

public partial class ExecutorPanel : Panel
{
    private readonly ConsolePanel _console;
    private TabControl _editorTabs = null!;
    private CancellationTokenSource? _execution;
    private Button _run = null!;
    private Button _cancel = null!;
    private Button _inject = null!;
    private Label _connectionStatus = null!;
    private IRuntimeConnection? _connection;
    public static Func<CancellationToken, Task<IRuntimeConnection>>? ConnectionOverride;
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
        _configuredFont = new Font(settings.EditorFontFamily ?? "Consolas", Math.Clamp(settings.EditorFontSize, 8, 24));
        _lightEditor = settings.LightEditor;
        _runKey = settings.RunWithF6 ? Keys.F6 : Keys.F5;
        _executionTimeoutSeconds = Math.Clamp(settings.ExecutionTimeoutSeconds, 4, 8);
        _run.AccessibleName = $"Run script ({_runKey})";
        _commandTips.SetToolTip(_run, _run.AccessibleName);
        _inject.BackColor = settings.CyanActions ? Color.FromArgb(0, 108, 131) : Theme.ElectricViolet;
        _wordWrap = settings.WordWrap;
        _showLineNumbers = settings.ShowLineNumbers;
        _draftTimer.Interval = Math.Clamp(settings.DraftIntervalSeconds, 1, 30) * 1000;
        _autoSave = settings.AutoSave;
        foreach (TabPage tab in _editorTabs.TabPages)
        {
            if (tab.Controls[0] is RichTextBox editor)
            {
                editor.Font = _configuredFont;
                editor.WordWrap = _wordWrap;
                editor.BackColor = _lightEditor ? Color.WhiteSmoke : Theme.Obsidian;
                if (editor.TextLength <= 32000) ApplySyntaxHighlighting(editor);
            }
        }
        _lineNumberLabel.Font = _configuredFont;
        _lineNumberPanel.Visible = _showLineNumbers && !_wordWrap;
        _lineNumberPanel.BackColor = _lightEditor ? Color.Gainsboro : Theme.Graphite;
        _lineNumberLabel.ForeColor = _lightEditor ? Color.DarkSlateGray : Theme.MutedSilver;
        oldFont?.Dispose();
    }

    protected override void Dispose(bool disposing)
    {
        if (disposing && !IsDisposed)
        {
            CancelExecution();
            _connecting?.Cancel();
            _connectionMonitor.Dispose();
            _commandTips.Dispose();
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
                    if (!tab.Text.EndsWith(" •", StringComparison.Ordinal)) tab.Text += " •";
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
                var exited = _connection;
                _connection = null;
                _ = exited.DisposeAsync();
                SetConnectionStatus("Error", Theme.ErrorRed);
                _console.LogError("Runtime target exited unexpectedly.");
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
            Dock = DockStyle.Top, Height = 52, Padding = new Padding(8, 7, 4, 7),
            BackColor = Theme.Graphite, WrapContents = false, AutoScroll = false,
        };
        toolbar.Layout += (_, _) => FitFlowPanelHeight(toolbar);
        toolbar.Paint += (_, e) =>
        {
            using var backdrop = new System.Drawing.Drawing2D.LinearGradientBrush(toolbar.ClientRectangle,
                Color.FromArgb(28, 31, 42), Color.FromArgb(18, 20, 29), System.Drawing.Drawing2D.LinearGradientMode.Horizontal);
            e.Graphics.FillRectangle(backdrop, toolbar.ClientRectangle);
            using var border = new Pen(Color.FromArgb(50, Theme.CyanGlow));
            e.Graphics.DrawLine(border, 0, toolbar.Height - 1, toolbar.Width, toolbar.Height - 1);
        };
        Button ActionButton(string text, Action action, Color background)
        {
            var button = new WorkspaceActionButton
            {
                Text = text, AutoSize = true, Height = 32, Font = Theme.NavFont,
                BackColor = background, ForeColor = Theme.SoftSilver,
                FlatStyle = FlatStyle.Flat, Cursor = Cursors.Hand, CausesValidation = false,
                FlatAppearance = { BorderSize = 0 },
                Margin = new Padding(2, 0, 4, 0),
            };
            button.Click += (_, _) => action();
            toolbar.Controls.Add(button);
            return button;
        }
        _inject = ActionButton("Inject", ConnectHost, Theme.ElectricViolet);
        _inject.AccessibleDescription = "Inject VexoraRuntime.dll into RobloxPlayerBeta.exe and attach to its execution pipe.";
        _run = ActionButton("Execute", ExecuteScript, Theme.SurfaceHover);
        _run.AccessibleName = "Run script (F5)";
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
            Dock = DockStyle.Fill, SizeMode = TabSizeMode.Fixed, ItemSize = new Size(172, 36),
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
        _lineNumberPanel.Paint += (_, e) =>
        {
            using var gutter = new System.Drawing.Drawing2D.LinearGradientBrush(_lineNumberPanel.ClientRectangle,
                Color.FromArgb(24, 27, 37), Color.FromArgb(16, 18, 26), System.Drawing.Drawing2D.LinearGradientMode.Horizontal);
            e.Graphics.FillRectangle(gutter, _lineNumberPanel.ClientRectangle);
            using var line = new Pen(Color.FromArgb(40, Theme.CyanGlow));
            e.Graphics.DrawLine(line, _lineNumberPanel.Width - 1, 0, _lineNumberPanel.Width - 1, _lineNumberPanel.Height);
        };
        _lineNumberPanel.Controls.Add(_lineNumberLabel);
        var tabActions = new FlowLayoutPanel
        {
            Dock = DockStyle.Top, Height = 43, BackColor = Theme.Graphite,
            FlowDirection = FlowDirection.LeftToRight, Padding = new Padding(8, 4, 4, 4),
            WrapContents = false,
        };
        tabActions.Layout += (_, _) => FitFlowPanelHeight(tabActions);
        tabActions.Paint += (_, e) =>
        {
            if (tabActions.Width <= 0 || tabActions.Height <= 0)
                return;
            using var backdrop = new System.Drawing.Drawing2D.LinearGradientBrush(tabActions.ClientRectangle,
                Color.FromArgb(25, 28, 38), Color.FromArgb(17, 19, 27), System.Drawing.Drawing2D.LinearGradientMode.Horizontal);
            e.Graphics.FillRectangle(backdrop, tabActions.ClientRectangle);
            using var border = new Pen(Theme.SurfaceBorder);
            e.Graphics.DrawLine(border, 0, tabActions.Height - 1, tabActions.Width, tabActions.Height - 1);
        };
        var compactActions = new List<Button>();
        void DocumentAction(string label, string tip, Action action)
        {
            var command = new NeonButton { Text = label, AutoSize = true, Height = 28,
                BackColor = Theme.SurfaceHover, ForeColor = Theme.SoftSilver, CornerRadius = 6,
                Margin = new Padding(2), AccessibleDescription = tip };
            command.Click += (_, _) => action();
            _commandTips.SetToolTip(command, tip);
            tabActions.Controls.Add(command);
            compactActions.Add(command);
        }
        DocumentAction("+ New", "New script (Ctrl+T)", () => CreateNewTab("Untitled.luau", ""));
        DocumentAction("Commands", "Document and editing commands (Ctrl+Shift+P)", () => ShowEditorMenu(tabActions));
        DocumentAction("Save As", "Save a copy (Ctrl+Shift+S)", () => SaveCurrentFile(saveAs: true));
        DocumentAction("Find", "Find and replace (Ctrl+F)", ShowFind);
        DocumentAction("Undo", "Undo the last edit (Ctrl+Z)", () => (GetCurrentEditor() as WorkspaceEditor)?.UndoText());
        DocumentAction("Redo", "Redo the last edit (Ctrl+Y)", () => (GetCurrentEditor() as WorkspaceEditor)?.RedoText());
        DocumentAction("Go to line", "Navigate to a line (Ctrl+G)", ShowGoTo);
        DocumentAction("Validate", "Compile without executing (Ctrl+F5)", () => RunScript(validate: true));
        DocumentAction("Restart Host", "Restart Vexora’s local Luau host", RestartHost);
        DocumentAction("Recent", "Open a recent script", () => ShowRecent(tabActions));
        tabActions.SizeChanged += (_, _) =>
        {
            int available = tabActions.ClientSize.Width - tabActions.Padding.Horizontal;
            foreach (var command in compactActions)
            {
                int required = Math.Max(command.Width, command.GetPreferredSize(Size.Empty).Width) + command.Margin.Horizontal;
                command.Visible = available >= required;
                available -= required;
            }
        };
        Controls.Add(_editorTabs);
        Controls.Add(_lineNumberPanel);
        Controls.Add(tabActions);
        Controls.Add(toolbar);
        CreateNewTab("Untitled.luau");
    }

    private static void FitFlowPanelHeight(FlowLayoutPanel panel)
    {
        if (panel.IsDisposed) return;
        int bottom = panel.Padding.Top;
        foreach (Control child in panel.Controls)
            if (child.Visible) bottom = Math.Max(bottom, child.Bottom + child.Margin.Bottom);
        int wanted = Math.Max(panel.Padding.Vertical, bottom + panel.Padding.Bottom);
        if (panel.Height != wanted) panel.Height = wanted;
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

    private async void ConnectHost() => await ConnectHostAsync();

    private async Task ConnectHostAsync()
    {
        if (_connection != null || _connecting != null) return;
        using var cancellation = new CancellationTokenSource();
        _connecting = cancellation;
        SetConnectionStatus("Connecting", Theme.WarningAmber);
        try
        {
            IRuntimeConnection connection;
            if (ConnectionOverride != null)
            {
                connection = await ConnectionOverride(cancellation.Token);
            }
            else
            {
                connection = await ConnectRobloxAsync(cancellation.Token);
            }
            if (IsDisposed || cancellation.IsCancellationRequested)
            {
                await connection.DisposeAsync();
                return;
            }
            _connection = connection;
            SetConnectionStatus("Connected", Theme.CyanGlow);
            _console.LogSuccess("Runtime DLL loaded.");
            _console.LogInfo($"Runtime {connection.RuntimeVersion} connected to {connection.Describe().Split('\n')[0]}.");
        }
        catch (OperationCanceledException) { }
        catch (Exception error) when (!IsDisposed)
        {
            SetConnectionStatus("Error", Theme.ErrorRed);
            _console.LogError($"Injection connection failed: {error.Message}");
        }
        finally { _connecting = null; }
    }

    private async Task<IRuntimeConnection> ConnectRobloxAsync(CancellationToken token)
    {
        if (ProcessInjector.CheckDeployment() is { } helperError)
            throw new FileNotFoundException(helperError);
        string runtimeDll = Path.Combine(AppContext.BaseDirectory, "Native", "VexoraRuntime.dll");
        if (!File.Exists(runtimeDll))
            throw new FileNotFoundException($"Missing Vexora deployment file: {runtimeDll}");
        var target = ProcessInjector.ListTargets().FirstOrDefault(candidate => candidate.IsRobloxPlayer);
        if (target is null)
            throw new InvalidOperationException("RobloxPlayerBeta.exe is not running. Launch Roblox, then select Inject.");

        // If the runtime is already injected (for example from the diagnostics
        // dialog), attach without injecting a second copy.
        try
        {
            var existing = await RobloxRuntimeConnection.OpenAsync(target.Pid, token, 350);
            _console.LogInfo($"Attached to the existing Vexora runtime in RobloxPlayerBeta.exe (PID {target.Pid}, v{existing.RuntimeVersion}).");
            return existing;
        }
        catch (TimeoutException) { }

        _console.LogInfo($"Injecting VexoraRuntime.dll into RobloxPlayerBeta.exe (PID {target.Pid})…");
        var outcome = await ProcessInjector.InjectAsync(target.Pid, runtimeDll, InjectionMethod.RobloxVtable,
            token, 8000);
        if (!outcome.Success)
            throw new InvalidOperationException(outcome.Message);
        _console.LogSuccess(outcome.Message);

        RobloxRuntimeConnection connection;
        try
        {
            connection = await RobloxRuntimeConnection.OpenAsync(target.Pid, token, 5000);
        }
        catch (Exception error) when (error is not OperationCanceledException)
        {
            throw new IOException($"Injection succeeded but the Roblox execution pipe did not respond: {error.Message}", error);
        }
        _console.LogSuccess($"Roblox runtime {connection.RuntimeVersion} connected. Scripts execute on Roblox's game thread.");
        return connection;
    }

    protected override bool ProcessCmdKey(ref Message msg, Keys keyData)
    {
        if (keyData == _runKey) { ExecuteScript(); return true; }
        switch (keyData)
        {
            case Keys.Control | Keys.N:
            case Keys.Control | Keys.T: NewScript(); return true;
            case Keys.Control | Keys.P: QuickOpen(); return true;
            case Keys.Control | Keys.Shift | Keys.P: ShowEditorMenu(this); return true;
            case Keys.Control | Keys.Tab: SwitchDocument(1); return true;
            case Keys.Control | Keys.Shift | Keys.Tab: SwitchDocument(-1); return true;
            case Keys.Shift | Keys.F5: CancelExecution(); return true;
            case Keys.Control | Keys.W: CloseTab(_editorTabs.SelectedIndex); return true;
            case Keys.Control | Keys.O: OpenFile(); return true;
            case Keys.Control | Keys.S: SaveCurrentFile(); return true;
            case Keys.Control | Keys.Shift | Keys.S: SaveCurrentFile(saveAs: true); return true;
            case Keys.Control | Keys.F:
            case Keys.Control | Keys.H: ShowFind(); return true;
            case Keys.Control | Keys.G: ShowGoTo(); return true;
            case Keys.Control | Keys.Space: ShowCompletions(); return true;
            case Keys.Control | Keys.F5: RunScript(validate: true); return true;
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
        int visibleLines = Math.Max(1, editor.ClientSize.Height / Math.Max(1, editor.Font.Height) + 2);
        for (int i = lineNum; i < lineNum + visibleLines && i <= totalLines; i++)
        {
            sb.AppendLine(i.ToString());
        }
        _lineNumberLabel.Text = sb.ToString().TrimEnd();
    }

    private void ApplySyntaxHighlighting(RichTextBox editor) => LuauHighlighter.Apply(editor, _lightEditor);

    private RichTextBox? GetCurrentEditor()
    {
        if (_editorTabs.SelectedTab == null || _editorTabs.SelectedTab.Controls.Count == 0)
            return null;
        return _editorTabs.SelectedTab.Controls[0] as RichTextBox;
    }

    public void CreateNewTab(string fileName, string? content = null)
    {
        var editor = new WorkspaceEditor
        {
            Dock = DockStyle.Fill,
            BackColor = _lightEditor ? Color.WhiteSmoke : Theme.Obsidian,
            ForeColor = _lightEditor ? Color.FromArgb(30, 32, 42) : Theme.SoftSilver,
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
        string lastDocumentText = editor.Text;
        editor.TextChanged += (_, _) =>
        {
            string text = editor.Text;
            if (string.Equals(text, lastDocumentText, StringComparison.Ordinal)) return;
            lastDocumentText = text;
            _dirtyTabs.Add(tabPage);
            if (!tabPage.Text.EndsWith(" •", StringComparison.Ordinal)) tabPage.Text += " •";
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
        editor.StartTracking();
    }

    private bool CloseTab(int index, bool keepEmptyTab = true)
    {
        if (index < 0 || index >= _editorTabs.TabPages.Count)
            return false;

        var tab = _editorTabs.TabPages[index];
        if (_dirtyTabs.Contains(tab))
        {
            var result = MessageBox.Show(
                $"Save changes to {tab.Text}?",
                "Vexora",
                MessageBoxButtons.YesNoCancel,
                MessageBoxIcon.Question);
            if (result == DialogResult.Cancel)
                return false;
            if (result == DialogResult.Yes)
            {
                _editorTabs.SelectedTab = tab;
                if (!SaveCurrentFile()) return false;
            }
        }

        RememberClosed(tab);
        _editorTabs.TabPages.RemoveAt(index);
        _lastSaved.Remove(tab);
        _dirtyTabs.Remove(tab);
        _pendingDrafts = true;
        FlushDrafts();
        tab.Dispose();
        if (keepEmptyTab && _editorTabs.TabPages.Count == 0)
        {
            CreateNewTab("Untitled.lua");
        }
        return true;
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
        RememberDocument(path);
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
            RememberDocument(path);
            _console.LogInfo($"Opened {path}");
            return true;
        }
        catch (Exception ex)
        {
            _console.LogError($"Open failed: {ex.Message}");
            return false;
        }
    }

    public void ExecuteScript() => RunScript(validate: false);

    private async void RunScript(bool validate)
    {
        if (GetCurrentEditor() is not { } document || string.IsNullOrWhiteSpace(document.Text))
        {
            _console.LogWarning("Open or write a script first.");
            return;
        }
        if (_execution is null && _connection is null && _connecting is null)
            await ConnectHostAsync();
        if (_connection is not { } connection || _execution != null || GetCurrentEditor() is not { } editor)
            return;

        var timer = System.Diagnostics.Stopwatch.StartNew();
        using var execution = new CancellationTokenSource();
        _execution = execution;
        _run.Enabled = false;
        _cancel.Enabled = true;
        _console.LogInfo($"{(validate ? "Validating" : "Running")} {_editorTabs.SelectedTab?.Text}");
        try
        {
            string? error = await connection.ExecuteAsync(editor.Text, message =>
            {
                if (_console.IsHandleCreated && !_console.IsDisposed)
                    _console.BeginInvoke(() => _console.Log(message));
            }, execution.Token, validate, _executionTimeoutSeconds);
            if (error is null)
                _console.LogSuccess(validate ? "Validation passed." : "Execution completed.");
            else
            {
                _console.LogError(error);
                var location = Regex.Match(error, @"(?:Script|\[string ""Script""\]):(\d+)");
                if (location.Success && int.TryParse(location.Groups[1].Value, out int line))
                {
                    _errorEditor = editor;
                    _errorLine = line;
                }
            }
            LastOperation = $"{(validate ? "Validation" : "Execution")} {(error is null ? "passed" : "failed")} · {timer.ElapsedMilliseconds} ms";
        }
        catch (Exception) when (execution.IsCancellationRequested)
        {
            _connection = null;
            try { await connection.DisposeAsync(); }
            catch (Exception disposeError) when (disposeError is IOException or ObjectDisposedException) { }
            LastOperation = $"Stopped · {timer.ElapsedMilliseconds} ms";
            if (!IsDisposed)
            {
                SetConnectionStatus("Disconnected", Theme.MutedSilver);
                _console.LogWarning("Execution stopped. Select Inject to reconnect.");
            }
        }
        catch (Exception error)
        {
            LastOperation = $"Runtime error · {timer.ElapsedMilliseconds} ms";
            if (connection.HasExited)
            {
                _connection = null;
                try { await connection.DisposeAsync(); }
                catch (Exception disposeError) when (disposeError is IOException or ObjectDisposedException) { }
                if (!IsDisposed) SetConnectionStatus("Error", Theme.ErrorRed);
            }
            if (!IsDisposed) _console.LogError(error.Message);
        }
        finally
        {
            _execution = null;
            _operationHistory.Enqueue(LastOperation);
            if (_operationHistory.Count > 20) _operationHistory.Dequeue();
            OperationChanged?.Invoke();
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
