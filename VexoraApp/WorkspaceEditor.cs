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
        return base.ProcessCmdKey(ref msg, keyData);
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
