using System.Runtime.InteropServices;
using System.Text;

namespace VexoraApp;

/// <summary>
/// Single-pass Luau tokenizer used by the editor. Unlike a chain of regular
/// expressions this does not colour keywords or comment markers that appear
/// inside strings, and it handles long bracket strings/comments.
/// </summary>
internal static class LuauHighlighter
{
    private const int WmSetRedraw = 0x000B;
    private static readonly HashSet<string> Keywords = new(StringComparer.Ordinal)
    {
        "and", "break", "do", "else", "elseif", "end", "false", "for", "function", "goto",
        "if", "in", "local", "nil", "not", "or", "repeat", "return", "then", "true",
        "until", "while",
    };
    private static readonly HashSet<string> Builtins = new(StringComparer.Ordinal)
    {
        "assert", "bit32", "buffer", "coroutine", "error", "getgenv", "getmetatable", "ipairs",
        "math", "next", "pairs", "pcall", "print", "rawget", "rawlen", "rawset", "rawequal",
        "require", "select", "setmetatable", "string", "table", "task", "tonumber", "tostring",
        "type", "typeof", "unpack", "utf8", "warn", "xpcall",
        "CFrame", "Color3", "Instance", "Vector3", "game", "script", "workspace",
    };

    [DllImport("user32.dll", CharSet = CharSet.Auto)]
    private static extern IntPtr SendMessage(IntPtr handle, int message, IntPtr wParam, IntPtr lParam);

    public static void Apply(RichTextBox editor, bool light)
    {
        if (editor.IsDisposed || editor.TextLength == 0) return;
        string text = editor.Text;
        int selectionStart = editor.SelectionStart;
        int selectionLength = editor.SelectionLength;
        bool handle = editor.IsHandleCreated;
        if (handle) SendMessage(editor.Handle, WmSetRedraw, IntPtr.Zero, IntPtr.Zero);
        editor.SuspendLayout();
        try
        {
            var palette = new Palette(light);
            editor.SelectAll();
            editor.SelectionColor = palette.Text;

            int index = 0;
            while (index < text.Length)
            {
                char current = text[index];
                if (char.IsWhiteSpace(current))
                {
                    index++;
                    continue;
                }
                if (current == '-' && index + 1 < text.Length && text[index + 1] == '-')
                {
                    int end = index + 2;
                    if (TryLongBracket(text, end, out int level, out int bodyStart))
                    {
                        int close = FindLongBracketClose(text, bodyStart, level);
                        end = close < 0 ? text.Length : close;
                    }
                    else
                    {
                        while (end < text.Length && text[end] is not ('\r' or '\n')) end++;
                    }
                    Paint(editor, index, end - index, palette.Comment);
                    index = Math.Max(end, index + 2);
                    continue;
                }
                if (current is '"' or '\'' or '`')
                {
                    int end = ScanQuoted(text, index);
                    Paint(editor, index, end - index, palette.String);
                    index = end;
                    continue;
                }
                if (current == '[' && TryLongBracket(text, index, out int longLevel, out int longBody))
                {
                    int close = FindLongBracketClose(text, longBody, longLevel);
                    int end = close < 0 ? text.Length : close;
                    Paint(editor, index, end - index, palette.String);
                    index = Math.Max(end, index + 1);
                    continue;
                }
                if (char.IsDigit(current) || (current == '.' && index + 1 < text.Length && char.IsDigit(text[index + 1])))
                {
                    int end = ScanNumber(text, index);
                    Paint(editor, index, end - index, palette.Number);
                    index = end;
                    continue;
                }
                if (char.IsLetter(current) || current == '_')
                {
                    int end = index + 1;
                    while (end < text.Length && (char.IsLetterOrDigit(text[end]) || text[end] == '_')) end++;
                    string word = text[index..end];
                    if (Keywords.Contains(word)) Paint(editor, index, end - index, palette.Keyword);
                    else if (Builtins.Contains(word)) Paint(editor, index, end - index, palette.Builtin);
                    index = end;
                    continue;
                }
                index++;
            }
        }
        finally
        {
            editor.Select(Math.Min(selectionStart, editor.TextLength),
                Math.Min(selectionLength, Math.Max(0, editor.TextLength - Math.Min(selectionStart, editor.TextLength))));
            editor.ResumeLayout();
            if (handle)
            {
                SendMessage(editor.Handle, WmSetRedraw, (IntPtr)1, IntPtr.Zero);
                editor.Invalidate();
            }
        }
    }

    private static int ScanQuoted(string text, int start)
    {
        char quote = text[start];
        int index = start + 1;
        while (index < text.Length)
        {
            char current = text[index];
            if (current == '\\')
            {
                index += Math.Min(2, text.Length - index);
                continue;
            }
            if (current == quote) return index + 1;
            if (current is '\r' or '\n' && quote != '`') return index;
            index++;
        }
        return text.Length;
    }

    private static int ScanNumber(string text, int start)
    {
        int index = start;
        if (text[index] == '0' && index + 1 < text.Length && text[index + 1] is 'x' or 'X')
        {
            index += 2;
            while (index < text.Length && (Uri.IsHexDigit(text[index]) || text[index] == '_')) index++;
            if (index < text.Length && text[index] == '.')
            {
                index++;
                while (index < text.Length && Uri.IsHexDigit(text[index])) index++;
            }
            if (index < text.Length && text[index] is 'p' or 'P')
            {
                index++;
                if (index < text.Length && text[index] is '+' or '-') index++;
                while (index < text.Length && char.IsDigit(text[index])) index++;
            }
            return index;
        }
        while (index < text.Length && (char.IsDigit(text[index]) || text[index] == '_')) index++;
        if (index < text.Length && text[index] == '.')
        {
            index++;
            while (index < text.Length && char.IsDigit(text[index])) index++;
        }
        if (index < text.Length && text[index] is 'e' or 'E')
        {
            int exponent = index + 1;
            if (exponent < text.Length && text[exponent] is '+' or '-') exponent++;
            if (exponent < text.Length && char.IsDigit(text[exponent]))
            {
                index = exponent;
                while (index < text.Length && char.IsDigit(text[index])) index++;
            }
        }
        return index;
    }

    private static bool TryLongBracket(string text, int start, out int level, out int bodyStart)
    {
        level = 0;
        bodyStart = start;
        if (start >= text.Length || text[start] != '[') return false;
        int index = start + 1;
        while (index < text.Length && text[index] == '=')
        {
            level++;
            index++;
        }
        if (index < text.Length && text[index] == '[')
        {
            bodyStart = index + 1;
            return true;
        }
        return false;
    }

    private static int FindLongBracketClose(string text, int bodyStart, int level)
    {
        int index = bodyStart;
        while (index < text.Length)
        {
            if (text[index] == ']')
            {
                int cursor = index + 1;
                int equalCount = 0;
                while (cursor < text.Length && text[cursor] == '=')
                {
                    equalCount++;
                    cursor++;
                }
                if (equalCount == level && cursor < text.Length && text[cursor] == ']')
                    return cursor + 1;
            }
            index++;
        }
        return -1;
    }

    private static void Paint(RichTextBox editor, int start, int length, Color color)
    {
        if (length <= 0) return;
        editor.Select(start, length);
        editor.SelectionColor = color;
    }

    private readonly record struct Palette(
        Color Text, Color Keyword, Color Builtin, Color String, Color Comment, Color Number)
    {
        public Palette(bool light) : this(
            light ? Color.FromArgb(30, 32, 42) : Theme.SoftSilver,
            light ? Color.FromArgb(107, 33, 168) : Theme.ElectricViolet,
            light ? Color.Teal : Theme.CyanAccent,
            light ? Color.DarkGreen : Color.FromArgb(180, 220, 120),
            light ? Color.FromArgb(106, 115, 130) : Color.FromArgb(120, 130, 150),
            light ? Color.SaddleBrown : Color.FromArgb(255, 160, 100))
        {
        }
    }
}
