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
    private Font? _configuredFont;
    private bool _wordWrap;

    public void CancelExecution() => _execution?.Cancel();

    public void ApplySettings(AppSettings settings)
    {
        var oldFont = _configuredFont;
        _configuredFont = new Font(Theme.EditorFont.FontFamily, Math.Clamp(settings.EditorFontSize, 8, 24));
        _wordWrap = settings.WordWrap;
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
        if (disposing)
            CancelExecution();
        base.Dispose(disposing);
        if (disposing)
            _configuredFont?.Dispose();
    }
    private Panel _lineNumberPanel = null!;
    private Label _lineNumberLabel = null!;

    public ExecutorPanel(ConsolePanel console)
    {
        _console = console;
        BackColor = Theme.Obsidian;
        Dock = DockStyle.Fill;
        BuildUI();
    }

    private void BuildUI()
    {
        var toolbar = new FlowLayoutPanel
        {
            Dock = DockStyle.Top, Height = 52, Padding = new Padding(10, 8, 0, 0),
            BackColor = Theme.Graphite, WrapContents = false, AutoScroll = true,
        };
        Button ActionButton(string text, Action action, Color background)
        {
            var button = new Button
            {
                Text = text, AutoSize = true, Height = 32,
                BackColor = background, ForeColor = Theme.SoftSilver,
                FlatStyle = FlatStyle.Flat, Cursor = Cursors.Hand,
                FlatAppearance = { BorderSize = 0 },
            };
            button.Click += (_, _) => action();
            toolbar.Controls.Add(button);
            return button;
        }
        _run = ActionButton("Run", ExecuteScript, Theme.ElectricViolet);
        _cancel = ActionButton("Stop", () => _execution?.Cancel(), Theme.Graphite);
        _cancel.Enabled = false;
        ActionButton("New tab", () => CreateNewTab("Untitled.luau"), Theme.SurfaceHover);
        ActionButton("Open", OpenFile, Theme.SurfaceHover);
        ActionButton("Save", () => SaveCurrentFile(), Theme.SurfaceHover);
        ActionButton("Save as", () => SaveCurrentFile(saveAs: true), Theme.SurfaceHover);

        _editorTabs = new TabControl
        {
            Dock = DockStyle.Fill, DrawMode = TabDrawMode.OwnerDrawFixed,
            SizeMode = TabSizeMode.Fixed, ItemSize = new Size(168, 34),
        };
        _editorTabs.DrawItem += EditorTabs_DrawItem;
        _editorTabs.MouseClick += EditorTabs_MouseClick;
        _editorTabs.SelectedIndexChanged += (_, _) => UpdateLineNumbers();

        _lineNumberLabel = new Label
        {
            Dock = DockStyle.Fill, ForeColor = Theme.MutedSilver,
            Font = Theme.EditorFont, TextAlign = ContentAlignment.TopRight,
            Padding = new Padding(0, 36, 7, 0),
        };
        _lineNumberPanel = new Panel { Dock = DockStyle.Left, Width = 48, BackColor = Theme.Graphite };
        _lineNumberPanel.Controls.Add(_lineNumberLabel);
        Controls.Add(_editorTabs);
        Controls.Add(_lineNumberPanel);
        Controls.Add(toolbar);
        CreateNewTab("Untitled.luau");
    }

    private void EditorTabs_DrawItem(object? sender, DrawItemEventArgs e)
    {
        if (e.Index < 0 || e.Index >= _editorTabs.TabPages.Count) return;
        var tab = _editorTabs.TabPages[e.Index];
        bool isActive = e.Index == _editorTabs.SelectedIndex;

        using var bgBrush = new SolidBrush(isActive ? Theme.SurfaceHover : Theme.Graphite);
        using var textBrush = new SolidBrush(isActive ? Theme.SoftSilver : Theme.MutedSilver);
        using var accentPen = new Pen(Theme.CyanGlow, 2);

        e.Graphics.FillRectangle(bgBrush, e.Bounds);

        if (isActive)
        {
            e.Graphics.DrawLine(accentPen,
                e.Bounds.Left, e.Bounds.Bottom - 2,
                e.Bounds.Right, e.Bounds.Bottom - 2);
        }

        TextRenderer.DrawText(
            e.Graphics,
            tab.Text,
            Theme.NavFont,
            e.Bounds,
            isActive ? Theme.SoftSilver : Theme.MutedSilver,
            TextFormatFlags.VerticalCenter | TextFormatFlags.Left | TextFormatFlags.EndEllipsis);
    }

    private void EditorTabs_MouseClick(object? sender, MouseEventArgs e)
    {
        if (e.Button == MouseButtons.Right)
        {
            for (int i = _editorTabs.TabPages.Count - 1; i >= 0; i--)
            {
                if (_editorTabs.GetTabRect(i).Contains(e.Location))
                {
                    CloseTab(i);
                    return;
                }
            }
        }
    }

    private void UpdateLineNumbers()
    {
        var editor = GetCurrentEditor();
        if (editor == null) return;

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
        editor.TextChanged += (_, _) =>
        {
            UpdateLineNumbers();
            if (editor.TextLength <= 32000) ApplySyntaxHighlighting(editor);
        };
        editor.SelectionChanged += (_, _) => UpdateLineNumbers();
        editor.VScroll += (_, _) => UpdateLineNumbers();

        var tabPage = new TabPage
        {
            Text = fileName,
            BackColor = Theme.Graphite,
        };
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
        if (tab.Controls[0] is RichTextBox { Modified: true })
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
            File.WriteAllText(path, editor.Text);
            editor.Modified = false;
            tab.Tag = path;
            tab.Text = Path.GetFileName(path);
            _console.LogSuccess($"Saved {path}");
            return true;
        }
        catch (Exception ex)
        {
            _console.LogError($"Save failed: {ex.Message}");
            return false;
        }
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
            CreateNewTab(Path.GetFileName(path), File.ReadAllText(path));
            _editorTabs.SelectedTab!.Tag = Path.GetFullPath(path);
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
        if (_execution != null || GetCurrentEditor() is not { } editor)
            return;

        using var execution = new CancellationTokenSource();
        _execution = execution;
        _run.Enabled = false;
        _cancel.Enabled = true;
        _console.LogInfo($"Running {_editorTabs.SelectedTab?.Text}");
        try
        {
            string? error = await HostService.ExecuteScriptAsync(editor.Text, message =>
            {
                if (_console.IsHandleCreated && !_console.IsDisposed)
                    _console.BeginInvoke(() => _console.Log(message));
            }, execution.Token);
            if (error is null)
                _console.LogSuccess("Execution completed.");
            else
                _console.LogError(error);
        }
        catch (OperationCanceledException)
        {
            _console.LogWarning("Execution stopped.");
        }
        catch (Exception error)
        {
            _console.LogError(error.Message);
        }
        finally
        {
            _execution = null;
            if (!IsDisposed)
            {
                _run.Enabled = true;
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


