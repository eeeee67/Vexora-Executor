using System;
using System.Text.Json;

namespace JsonValidator;

/// <summary>Validates JSON input and reports a graceful error message on failure.</summary>
public static class JsonValidator
{
    /// <summary>Returns true when the input is valid JSON; otherwise false with an error message.</summary>
    public static bool IsValid(string? json, out string? error)
    {
        if (json is null || string.IsNullOrWhiteSpace(json))
        {
            error = "Input is empty or whitespace-only.";
            return false;
        }

        try
        {
            using var doc = JsonDocument.Parse(json, new JsonDocumentOptions
            {
                AllowTrailingCommas = true,
                CommentHandling = JsonCommentHandling.Skip
            });
            error = null;
            return true;
        }
        catch (JsonException ex)
        {
            error = $"Malformed JSON: {ex.Message}";
            return false;
        }
    }
}