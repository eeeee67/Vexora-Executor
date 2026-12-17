using JsonValidator;
using Xunit;

namespace JsonValidator.Tests;

public class JsonValidatorTests
{
    [Fact]
    public void ValidObjectIsAccepted()
    {
        Assert.True(JsonValidator.IsValid("{\"name\": \"Vexora\", \"version\": 2}", out string? error));
        Assert.Null(error);
    }

    [Fact]
    public void ValidArrayIsAccepted()
    {
        Assert.True(JsonValidator.IsValid("[1, 2, \"three\", true]", out string? error));
        Assert.Null(error);
    }

    [Fact]
    public void NestedWhitespaceAndCommentsAreAccepted()
    {
        var json = "{\n  // comment\n  \"nested\": { \"a\": 1, \"b\": [2, 3] }\n}";
        Assert.True(JsonValidator.IsValid(json, out string? error));
        Assert.Null(error);
    }

    [Fact]
    public void MalformedSyntaxReportsError()
    {
        Assert.False(JsonValidator.IsValid("not json at all", out string? error));
        Assert.NotNull(error);
        Assert.Contains("Malformed JSON", error!);
    }

    [Fact]
    public void EmptyInputReportsError()
    {
        Assert.False(JsonValidator.IsValid("   ", out string? error));
        Assert.NotNull(error);
    }
}