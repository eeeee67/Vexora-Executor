using System;
using System.Collections.Generic;
using System.Text.RegularExpressions;

namespace VexoraApp;

public class LuauValidationError
{
    public int Line { get; set; }
    public int Column { get; set; }
    public string Message { get; set; } = string.Empty;
    public string Severity { get; set; } = "Error"; // Error, Warning
}

public class LuauValidator
{
    // Block-opening keywords and their matching closing keywords
    private static readonly Dictionary<string, string> _blockPairs = new(StringComparer.OrdinalIgnoreCase)
    {
        {"if", "end"},
        {"elseif", "end"},      // handled specially
        {"else", "end"},        // handled specially
        {"for", "end"},
        {"while", "end"},
        {"function", "end"},
        {"repeat", "until"},
        {"do", "end"},
    };

    private static readonly HashSet<string> _blockOpeners = new(StringComparer.OrdinalIgnoreCase)
    {
        "if", "for", "while", "function", "repeat", "do",
    };

    private static readonly HashSet<string> _blockClosers = new(StringComparer.OrdinalIgnoreCase)
    {
        "end", "until",
    };

    public List<LuauValidationError> Validate(string source)
    {
        var errors = new List<LuauValidationError>();
        if (string.IsNullOrWhiteSpace(source))
            return errors;

        string[] lines = source.Split('\n');
        var stack = new Stack<(string keyword, int line)>();

        for (int i = 0; i < lines.Length; i++)
        {
            string line = lines[i];
            int lineNum = i + 1;

            // Strip comments
            int commentIdx = line.IndexOf("--");
            string code = commentIdx >= 0 ? line.Substring(0, commentIdx) : line;

            // Skip strings (crude)
            code = RemoveStrings(code);

            // Find all word tokens
            foreach (Match m in Regex.Matches(code, @"\b([a-zA-Z_][a-zA-Z0-9_]*)\b"))
            {
                string word = m.Groups[1].Value.ToLowerInvariant();

                if (_blockOpeners.Contains(word))
                {
                    // Special handling: 'elseif' and 'else' don't open new blocks
                    if (word == "elseif" || word == "else")
                        continue;

                    stack.Push((word, lineNum));
                }
                else if (_blockClosers.Contains(word))
                {
                    if (word == "until")
                    {
                        // 'until' matches 'repeat'
                        if (stack.Count > 0 && stack.Peek().keyword == "repeat")
                            stack.Pop();
                        else
                            errors.Add(new LuauValidationError
                            {
                                Line = lineNum,
                                Column = m.Index + 1,
                                Message = "'until' without matching 'repeat'",
                                Severity = "Error",
                            });
                    }
                    else if (word == "end")
                    {
                        if (stack.Count > 0)
                        {
                            var (openKeyword, openLine) = stack.Pop();
                            // Verify matching
                            string expectedCloser = _blockPairs[openKeyword];
                            if (expectedCloser != "end")
                            {
                                errors.Add(new LuauValidationError
                                {
                                    Line = lineNum,
                                    Column = m.Index + 1,
                                    Message = $"Expected '{expectedCloser}' to close '{openKeyword}' opened at line {openLine}",
                                    Severity = "Error",
                                });
                            }
                        }
                        else
                        {
                            errors.Add(new LuauValidationError
                            {
                                Line = lineNum,
                                Column = m.Index + 1,
                                Message = "'end' without matching opening block",
                                Severity = "Error",
                            });
                        }
                    }
                }
            }
        }

        // Report unclosed blocks
        while (stack.Count > 0)
        {
            var (keyword, line) = stack.Pop();
            errors.Add(new LuauValidationError
            {
                Line = line,
                Column = 1,
                Message = $"Unclosed '{keyword}' block",
                Severity = "Error",
            });
        }

        return errors;
    }

    private static string RemoveStrings(string code)
    {
        var result = new System.Text.StringBuilder();
        bool inString = false;
        char stringChar = '\0';

        for (int i = 0; i < code.Length; i++)
        {
            char c = code[i];

            if (inString)
            {
                result.Append(c);
                if (c == stringChar && (i == 0 || code[i - 1] != '\\'))
                    inString = false;
            }
            else
            {
                if (c == '"' || c == '\'')
                {
                    inString = true;
                    stringChar = c;
                    result.Append(c);
                }
                else if (c == '[' && i + 1 < code.Length && code[i + 1] == '[')
                {
                    // Long string [[...]]
                    result.Append("  ");
                    i++;
                    int endIdx = code.IndexOf("]]", i + 1);
                    if (endIdx >= 0)
                        i = endIdx + 1;
                }
                else
                {
                    result.Append(c);
                }
            }
        }

        return result.ToString();
    }
}
