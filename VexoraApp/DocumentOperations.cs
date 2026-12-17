namespace VexoraApp;

public partial class ExecutorPanel
{
    private readonly List<(string Name, string? Path, string Text)> _closedTabs = new();
    public string ActiveDocument => _editorTabs.SelectedTab?.Text ?? "No document";
    public void NewScript() => CreateNewTab("Untitled.luau", "");

    public bool SaveAll()
    {
        var selected = _editorTabs.SelectedTab;
        foreach (TabPage tab in _editorTabs.TabPages.Cast<TabPage>().Where(_dirtyTabs.Contains).ToArray())
        {
            _editorTabs.SelectedTab = tab;
            if (!SaveCurrentFile()) return false;
        }
        if (selected != null) _editorTabs.SelectedTab = selected;
        return true;
    }

    private void RememberClosed(TabPage tab)
    {
        if (_dirtyTabs.Contains(tab) && tab.Tag is not string) return;
        if (tab.Controls[0] is not RichTextBox editor) return;
        _closedTabs.Add((tab.Text, tab.Tag as string, tab.Tag is null ? editor.Text : ""));
        if (_closedTabs.Count > 10) _closedTabs.RemoveAt(0);
    }

    public bool ReopenClosed()
    {
        if (_closedTabs.Count == 0) return false;
        var item = _closedTabs[^1];
        if (item.Path != null && !LoadScript(item.Path)) return false;
        if (item.Path is null) CreateNewTab(item.Name, item.Text);
        _closedTabs.RemoveAt(_closedTabs.Count - 1);
        return true;
    }

    private void CloseAll()
    {
        while (_editorTabs.TabCount > 0 && CloseTab(_editorTabs.TabCount - 1, keepEmptyTab: false)) { }
        if (_editorTabs.TabCount == 0) NewScript();
    }

    private void SwitchDocument(int direction)
    {
        if (_editorTabs.TabCount < 2) return;
        _editorTabs.SelectedIndex = (_editorTabs.SelectedIndex + direction + _editorTabs.TabCount) % _editorTabs.TabCount;
        GetCurrentEditor()?.Focus();
    }

    private void QuickOpen()
    {
        if (_recentPaths.Count > 0) ShowRecent(this);
        else OpenFile();
    }

    private void ShowEditorMenu(Control anchor)
    {
        var menu = new ContextMenuStrip();
        void Add(string name, Action action) => menu.Items.Add(name, null, (_, _) => action());
        Add("Save As", () => SaveCurrentFile(saveAs: true));
        Add("Find and replace", ShowFind);
        Add("Undo", () => (GetCurrentEditor() as WorkspaceEditor)?.UndoText());
        Add("Redo", () => (GetCurrentEditor() as WorkspaceEditor)?.RedoText());
        Add("Go to line", ShowGoTo);
        Add("Validate", () => RunScript(validate: true));
        Add("Restart Host", RestartHost);
        Add("Process injection…", () => ProcessInjectionDialog.ShowDialog(FindForm(), _console));
        Add("Recent scripts", () => BeginInvoke(() => ShowRecent(anchor)));
        Add("Save all modified documents", () => SaveAll());
        Add("Close document", () => CloseTab(_editorTabs.SelectedIndex));
        Add("Close all documents", CloseAll);
        Add("Reopen closed document", () => ReopenClosed());
        Add("Cut", () => GetCurrentEditor()?.Cut());
        Add("Copy", () => GetCurrentEditor()?.Copy());
        Add("Paste", () => GetCurrentEditor()?.Paste());
        Add("Select all", () => GetCurrentEditor()?.SelectAll());
        Add("Find in open documents", FindAcrossDocuments);
        Add("Duplicate line", () => EditSelectedLines(lines => lines.Concat(lines).ToArray()));
        Add("Delete line", () => EditSelectedLines(_ => []));
        Add("Toggle line comments", () => EditSelectedLines(ToggleComments));
        Add("Indent", () => EditSelectedLines(lines => lines.Select(line => "    " + line).ToArray()));
        Add("Outdent", () => EditSelectedLines(lines => lines.Select(line =>
            line.StartsWith('\t') ? line[1..] : line[Math.Min(4, line.TakeWhile(c => c == ' ').Count())..]).ToArray()));
        Add("Toggle word wrap for this session", () =>
        {
            _wordWrap = !_wordWrap;
            foreach (TabPage tab in _editorTabs.TabPages)
                if (tab.Controls[0] is RichTextBox editor) editor.WordWrap = _wordWrap;
            _lineNumberPanel.Visible = _showLineNumbers && !_wordWrap;
        });
        Add("Toggle line numbers for this session", () =>
        {
            _showLineNumbers = !_showLineNumbers;
            _lineNumberPanel.Visible = _showLineNumbers && !_wordWrap;
        });
        menu.Closed += (_, _) => BeginInvoke(menu.Dispose);
        menu.Show(anchor, new Point(8, anchor == this ? 42 : anchor.Height));
    }

    private void FindAcrossDocuments()
    {
        using var input = new InputDialog("Find in open documents", "Find text");
        if (input.ShowDialog(this) != DialogResult.OK || input.Result.Length == 0) return;
        foreach (TabPage tab in _editorTabs.TabPages)
        {
            if (tab.Controls[0] is not RichTextBox editor) continue;
            int match = editor.Text.IndexOf(input.Result, StringComparison.OrdinalIgnoreCase);
            if (match < 0) continue;
            _editorTabs.SelectedTab = tab;
            editor.Select(match, input.Result.Length);
            editor.ScrollToCaret();
            editor.Focus();
            return;
        }
        _console.LogInfo("No match in open documents.");
    }

    private static string[] ToggleComments(string[] lines)
    {
        bool remove = lines.All(line => line.TrimStart().StartsWith("--", StringComparison.Ordinal));
        return lines.Select(line =>
        {
            int index = line.Length - line.TrimStart().Length;
            return remove ? line.Remove(index, line.AsSpan(index).StartsWith("-- ") ? 3 : 2)
                : line.Insert(index, "-- ");
        }).ToArray();
    }

    private void EditSelectedLines(Func<string[], string[]> edit)
    {
        if (GetCurrentEditor() is not { } editor) return;
        string content = editor.Text;
        int start = editor.SelectionStart;
        while (start > 0 && content[start - 1] != '\n') start--;
        int end = editor.SelectionStart + Math.Max(0, editor.SelectionLength - 1);
        while (end < content.Length && content[end] != '\n') end++;
        string[] updated = edit(content[start..end].Split('\n'));
        int length = end - start;
        if (updated.Length == 0 && end < content.Length) length++;
        string replacement = string.Join("\n", updated);
        editor.Select(start, length);
        editor.SelectedText = replacement;
        editor.Select(start, replacement.Length);
        editor.Focus();
    }
}
