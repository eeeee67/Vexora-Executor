namespace VexoraApp;

internal sealed class WorkspaceEditor : RichTextBox
{
    private readonly List<string> _undo = new();
    private readonly List<string> _redo = new();
    private string _current = "";
    private bool _tracking;
    private bool _restoring;

    public void StartTracking()
    {
        _current = Text;
        _tracking = true;
    }

    protected override void OnTextChanged(EventArgs e)
    {
        if (_tracking && !_restoring)
        {
            string text = Text;
            if (!string.Equals(_current, text, StringComparison.Ordinal))
            {
                Push(_undo, _current);
                _current = text;
                _redo.Clear();
            }
        }
        base.OnTextChanged(e);
    }

    public void UndoText() => Restore(_undo, _redo);
    public void RedoText() => Restore(_redo, _undo);

    protected override bool ProcessCmdKey(ref Message msg, Keys keyData)
    {
        if (keyData == (Keys.Control | Keys.Z)) { UndoText(); return true; }
        if (keyData is (Keys.Control | Keys.Y) or (Keys.Control | Keys.Shift | Keys.Z))
        { RedoText(); return true; }
        if (keyData == (Keys.Shift | Keys.Tab)) { OutdentSelection(); return true; }
        if (keyData == Keys.Tab && SelectionLength > 0) { IndentSelection(); return true; }
        return base.ProcessCmdKey(ref msg, keyData);
    }

    protected override void OnKeyDown(KeyEventArgs e)
    {
        if (e.KeyCode == Keys.Enter && !e.Shift && !e.Control && !e.Alt)
        {
            int caret = SelectionStart;
            string text = Text;
            int lineStart = caret > 0 ? text.LastIndexOf('\n', caret - 1) + 1 : 0;
            string before = text[lineStart..Math.Min(caret, text.Length)];
            int indentLength = 0;
            while (indentLength < before.Length && before[indentLength] is ' ' or '\t') indentLength++;
            string indent = before[..indentLength];
            if (OpensBlock(before))
                indent += "    ";
            e.SuppressKeyPress = true;
            SelectedText = "\n" + indent;
            ScrollToCaret();
            return;
        }
        base.OnKeyDown(e);
    }

    private static bool OpensBlock(string line)
    {
        string trimmed = line.TrimEnd();
        if (trimmed.Length == 0) return false;
        if (trimmed.EndsWith('{')) return true;
        foreach (string word in new[] { "then", "do", "function", "repeat", "else" })
        {
            if (trimmed.EndsWith(word, StringComparison.Ordinal) &&
                (trimmed.Length == word.Length || !IsIdentifierPart(trimmed[trimmed.Length - word.Length - 1])))
                return true;
        }
        return false;
    }

    private static bool IsIdentifierPart(char value) => char.IsLetterOrDigit(value) || value == '_';

    private void IndentSelection()
    {
        string selection = SelectedText;
        if (selection.Length == 0) return;
        string updated = string.Join("\n", selection.Split('\n').Select(line => "    " + line));
        int start = SelectionStart;
        SelectedText = updated;
        Select(start, updated.Length);
    }

    private void OutdentSelection()
    {
        string selection = SelectedText;
        if (selection.Length == 0) return;
        string updated = string.Join("\n", selection.Split('\n').Select(line =>
            line.StartsWith('\t') ? line[1..] : line.StartsWith("    ") ? line[4..] :
            line.StartsWith("  ") ? line[2..] : line));
        int start = SelectionStart;
        SelectedText = updated;
        Select(start, updated.Length);
    }

    private static void Push(List<string> history, string text)
    {
        history.Add(text);
        const int characterBudget = 2 * 1024 * 1024;
        long length = history.Sum(item => (long)item.Length);
        while (history.Count > 64 || length > characterBudget)
        {
            length -= history[0].Length;
            history.RemoveAt(0);
        }
    }

    private void Restore(List<string> source, List<string> destination)
    {
        if (source.Count == 0) return;
        string next = source[^1];
        source.RemoveAt(source.Count - 1);
        Push(destination, _current);
        int caret = SelectionStart;
        _restoring = true;
        try
        {
            Text = next;
            _current = Text;
            Select(Math.Min(caret, TextLength), 0);
            ScrollToCaret();
        }
        finally { _restoring = false; }
    }
}
