using System;
using System.Collections.Generic;
using System.ComponentModel;
using System.Drawing;
using System.Windows.Forms;
using System.Text.RegularExpressions;

namespace VexoraApp;

public class ScriptEditor : Panel
{
    // Luau keywords for syntax highlighting
    private static readonly HashSet<string> _luauKeywords = new(StringComparer.OrdinalIgnoreCase)
    {
        "and", "break", "do", "else", "elseif", "end", "false", "for", "function",
        "goto", "if", "in", "local", "nil", "not", "or", "repeat", "return",
        "then", "true", "until", "while",
    };

    private static readonly HashSet<string> _luauBuiltins = new(StringComparer.OrdinalIgnoreCase)
    {
        "print", "warn", "error", "type", "typeof", "tostring", "tonumber",
        "pairs", "ipairs", "next", "select", "pcall", "xpcall", "require",
        "setmetatable", "getmetatable", "rawset", "rawget", "rawequal",
        "collectgarbage", "clone", "math", "string", "table", "coroutine",
        "debug", "task", "Vector3", "CFrame", "UDim2", "Color3", "BrickColor",
    };

    private readonly RichTextBox _textBox;
    private readonly Panel _lineNumberPanel;
    private readonly System.Windows.Forms.Timer _highlightTimer;
    private bool _isHighlighting = false;
    private string _filePath = string.Empty;
    private bool _isModified = false;
    private readonly LuauValidator _validator;

    public new event Action<string>? TextChanged;
    public event Action<bool>? ModifiedChanged;
    public event Action<List<LuauValidationError>>? ValidationResults;

    [Browsable(false)]
    [DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public string FilePath
    {
        get => _filePath;
        set
        {
            _filePath = value;
            UpdateTabTitle();
        }
    }

    public string FileName
    {
        get
        {
            if (string.IsNullOrEmpty(_filePath))
                return "Untitled";
            return System.IO.Path.GetFileName(_filePath);
        }
    }

    [Browsable(false)]
    [DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public bool IsModified
    {
        get => _isModified;
        internal set
        {
            if (_isModified != value)
            {
                _isModified = value;
                UpdateTabTitle();
                ModifiedChanged?.Invoke(value);
            }
        }
    }

    [Browsable(false)]
    [DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public new string Text
    {
        get => _textBox.Text;
        set => _textBox.Text = value;
    }

    public ScriptEditor()
    {
        BackColor = Theme.Obsidian;
        Dock = DockStyle.Fill;

        // Line number panel
        _lineNumberPanel = new Panel
        {
            BackColor = Theme.Graphite,
            Width = 45,
            Dock = DockStyle.Left,
            Padding = new Padding(0, 0, 5, 0),
        };
        var lineNumberLabel = new Label
        {
            Text = "1",
            ForeColor = Theme.MutedSilver,
            Font = Theme.EditorFont,
            BackColor = Theme.Graphite,
            AutoSize = false,
            Size = new Size(35, 20),
            Location = new Point(5, 2),
            TextAlign = ContentAlignment.TopRight,
        };
        _lineNumberPanel.Controls.Add(lineNumberLabel);

        // Text editor
        _textBox = new RichTextBox
        {
            Dock = DockStyle.Fill,
            BackColor = Theme.Obsidian,
            ForeColor = Theme.SoftSilver,
            Font = Theme.EditorFont,
            BorderStyle = BorderStyle.None,
            AcceptsTab = true,
            WordWrap = false,
            HideSelection = false,
        };
        _textBox.TextChanged += TextBox_TextChanged;
        _textBox.SelectionChanged += TextBox_SelectionChanged;
        _textBox.VScroll += TextBox_VScroll;

        Controls.Add(_textBox);
        Controls.Add(_lineNumberPanel);

        // Highlight timer (debounced)
        _highlightTimer = new System.Windows.Forms.Timer { Interval = 300 };
        _highlightTimer.Tick += (_, _) =>
        {
            _highlightTimer.Stop();
            ApplySyntaxHighlighting();
            UpdateLineNumbers();
            RunValidation();
        };

        _validator = new LuauValidator();
    }

    private void RunValidation()
    {
        var errors = _validator.Validate(_textBox.Text);
        ValidationResults?.Invoke(errors);
    }

    private void TextBox_TextChanged(object sender, EventArgs e)
    {
        IsModified = true;
        TextChanged?.Invoke(_textBox.Text);
        _highlightTimer.Stop();
        _highlightTimer.Start();
    }

    private void TextBox_SelectionChanged(object sender, EventArgs e)
    {
        UpdateLineNumbers();
    }

    private void TextBox_VScroll(object sender, EventArgs e)
    {
        _lineNumberPanel.Invalidate();
        UpdateLineNumbers();
    }

    private void ApplySyntaxHighlighting()
    {
        if (_isHighlighting)
            return;

        _isHighlighting = true;
        try
        {
            int selStart = _textBox.SelectionStart;
            int selLength = _textBox.SelectionLength;

            _textBox.SelectAll();
            _textBox.SelectionColor = Theme.SoftSilver;

            string text = _textBox.Text;

            // Highlight keywords
            HighlightPattern(text, @"\b(and|break|do|else|elseif|end|false|for|function|goto|if|in|local|nil|not|or|repeat|return|then|true|until|while)\b", Theme.ElectricViolet);

            // Highlight builtins
            HighlightPattern(text, @"\b(print|warn|error|typeof|tostring|tonumber|pairs|ipairs|pcall|require|Vector3|CFrame|Color3)\b", Theme.CyanAccent);

            // Highlight strings
            HighlightPattern(text, @"""[^""]*""", Color.FromArgb(180, 220, 120));
            HighlightPattern(text, @"'[^']*'", Color.FromArgb(180, 220, 120));

            // Highlight comments
            HighlightPattern(text, @"--\[\[.*?\]\]", Color.FromArgb(120, 130, 150), RegexOptions.Singleline);
            HighlightPattern(text, @"--.*$", Color.FromArgb(120, 130, 150), RegexOptions.Multiline);

            // Highlight numbers
            HighlightPattern(text, @"\b\d+(\.\d+)?\b", Color.FromArgb(255, 160, 100));

            _textBox.DeselectAll();
            _textBox.SelectionStart = selStart;
            _textBox.SelectionLength = selLength;
        }
        finally
        {
            _isHighlighting = false;
        }
    }

    private void HighlightPattern(string text, string pattern, Color color, RegexOptions options = RegexOptions.None)
    {
        foreach (Match match in Regex.Matches(text, pattern, options))
        {
            _textBox.Select(match.Index, match.Length);
            _textBox.SelectionColor = color;
        }
    }

    private void UpdateLineNumbers()
    {
        int firstVisible = _textBox.GetCharIndexFromPosition(new Point(0, 0));
        int lineNum = _textBox.GetLineFromCharIndex(firstVisible) + 1;

        var label = _lineNumberPanel.Controls[0] as Label;
        if (label != null)
        {
            int totalLines = _textBox.Lines.Length;
            string lineText = $"{lineNum} / {totalLines}";
            label.Text = lineText;
            label.Location = new Point(5, 2);
            label.Size = new Size(35, 20);
        }
    }

    private void UpdateTabTitle()
    {
        string title = FileName;
        if (IsModified)
            title = "*" + title;
        // The tab title is set by the container (MainWindow)
        // This is a placeholder for the container to read
    }

    public void SetText(string text)
    {
        _textBox.Text = text;
        IsModified = false;
        ApplySyntaxHighlighting();
        UpdateLineNumbers();
    }

    public void SelectAll()
    {
        _textBox.SelectAll();
    }

    public void FocusEditor()
    {
        _textBox.Focus();
    }
}
